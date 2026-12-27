import React, { useEffect, useMemo, useRef, useState } from 'react';
import PassageInspector from '../components/PassageInspector';
import ReportAnalytics from '../components/ReportAnalytics';
import { formatSourceTypeLabel, getSourceColor } from '../components/HighlightPalette';
import { getExportReportUrl } from '../services/api';

function formatReportDate(isoString) {
  if (!isoString) return '';
  const d = new Date(isoString);
  if (Number.isNaN(d.getTime())) return isoString;
  return d.toLocaleString(undefined, {
    year: 'numeric',
    month: 'short',
    day: 'numeric',
    hour: '2-digit',
    minute: '2-digit',
  });
}

export default function ReportPage({ report, onNavigate }) {
  const [activeTab, setActiveTab] = useState('detailed'); // 'detailed' | 'analytics'
  const [matchTypeFilter, setMatchTypeFilter] = useState('all'); // 'all' | 'exact' | 'potential_modified'
  const [sourceFilter, setSourceFilter] = useState('all'); // 'all' | doc_id
  const [selectedPassageIds, setSelectedPassageIds] = useState([]);
  const [activePassageId, setActivePassageId] = useState(null);
  const [pendingJump, setPendingJump] = useState(null);
  const markRefs = useRef({});
  const segOffsetRefs = useRef([]);

  useEffect(() => {
    setActiveTab('detailed');
    setMatchTypeFilter('all');
    setSourceFilter('all');
    setSelectedPassageIds([]);
    setActivePassageId(null);
    setPendingJump(null);
  }, [report?.report_id]);

  useEffect(() => {
    if (activeTab === 'detailed' && pendingJump) {
      const { passageId, charStart } = pendingJump;
      setPendingJump(null);
      setTimeout(() => {
        if (passageId && markRefs.current[passageId]) {
          if (typeof markRefs.current[passageId].scrollIntoView === 'function') {
            markRefs.current[passageId].scrollIntoView({ behavior: 'smooth', block: 'center' });
          }
          return;
        }
        if (charStart != null && segOffsetRefs.current.length > 0) {
          const match =
            segOffsetRefs.current.find((item) => item.end > charStart) ||
            segOffsetRefs.current[segOffsetRefs.current.length - 1];
          if (match?.el && typeof match.el.scrollIntoView === 'function') {
            match.el.scrollIntoView({ behavior: 'smooth', block: 'center' });
          }
        }
      }, 30);
    }
  }, [activeTab, pendingJump]);

  const passageById = useMemo(() => {
    const map = {};
    for (const p of report?.passages || []) {
      map[p.passage_id] = p;
    }
    return map;
  }, [report]);

  const filteredPassages = useMemo(() => {
    return (report?.passages || []).filter((p) => {
      if (matchTypeFilter !== 'all' && p.match_type !== matchTypeFilter) return false;
      if (sourceFilter !== 'all' && p.doc_id !== sourceFilter) return false;
      return true;
    });
  }, [report, matchTypeFilter, sourceFilter]);

  const visiblePassageIdSet = useMemo(
    () => new Set(filteredPassages.map((p) => p.passage_id)),
    [filteredPassages]
  );

  const pageBlocks = useMemo(() => {
    if (!report) return [];
    const spans = report.page_spans?.length
      ? report.page_spans
      : [{ page: 1, char_start: 0, char_end: (report.submitted_text || '').length }];
    const segments = report.highlight_segments || [];

    return spans.map((ps) => {
      const pageSegs = [];
      for (const seg of segments) {
        const s = Math.max(seg.start, ps.char_start);
        const e = Math.min(seg.end, ps.char_end);
        if (e <= s) continue;
        const textSlice = report.submitted_text.slice(s, e);
        const matchingIds = (seg.passage_ids || []).filter((id) => visiblePassageIdSet.has(id));
        const primary = matchingIds.length ? passageById[matchingIds[0]] : null;
        pageSegs.push({
          key: `${ps.page}-${s}-${e}`,
          start: s,
          end: e,
          text: textSlice,
          matchingIds,
          primary,
        });
      }
      return { page: ps.page, segments: pageSegs };
    });
  }, [report, visiblePassageIdSet, passageById]);

  const inspectedPassages = useMemo(() => {
    if (selectedPassageIds.length > 0) {
      return selectedPassageIds.map((id) => passageById[id]).filter(Boolean);
    }
    return [];
  }, [selectedPassageIds, passageById]);

  const activeFilterIndex = useMemo(() => {
    if (!activePassageId) return -1;
    return filteredPassages.findIndex((p) => p.passage_id === activePassageId);
  }, [filteredPassages, activePassageId]);

  if (!report) {
    return (
      <div className="page-narrow">
        <div className="panel">
          <h1 className="page-title" style={{ marginBottom: 8 }}>
            No report selected
          </h1>
          <p style={{ color: 'var(--text-secondary)', marginTop: 0 }}>
            Check a document or open a saved report from History to review highlighted passages and
            matching sources.
          </p>
          <div style={{ display: 'flex', gap: 10 }}>
            <button
              type="button"
              className="btn btn-primary"
              onClick={() => onNavigate?.('dashboard')}
            >
              New analysis
            </button>
            <button
              type="button"
              className="btn btn-secondary"
              onClick={() => onNavigate?.('history')}
            >
              Open history
            </button>
          </div>
        </div>
      </div>
    );
  }

  const { summary, exclusions, algorithm_metrics: metrics, ranked_sources: sources } = report;
  const activeSourceObj =
    sourceFilter !== 'all' ? sources.find((s) => s.doc_id === sourceFilter) : null;

  function scrollToPassage(passageId) {
    const el = markRefs.current[passageId];
    if (el && typeof el.scrollIntoView === 'function') {
      el.scrollIntoView({ behavior: 'smooth', block: 'center' });
    }
  }

  function handleSegmentClick(matchingIds) {
    if (!matchingIds.length) return;
    setSelectedPassageIds(matchingIds);
    setActivePassageId(matchingIds[0]);
  }

  function handleSourceSelect(docId) {
    const nextFilter = sourceFilter === docId ? 'all' : docId;
    setSourceFilter(nextFilter);
    if (nextFilter === 'all') {
      setSelectedPassageIds([]);
      setActivePassageId(null);
      return;
    }
    const firstMatch = (report.passages || []).find(
      (p) =>
        p.doc_id === docId &&
        (matchTypeFilter === 'all' || p.match_type === matchTypeFilter)
    );
    if (firstMatch) {
      setSelectedPassageIds([firstMatch.passage_id]);
      setActivePassageId(firstMatch.passage_id);
      setTimeout(() => scrollToPassage(firstMatch.passage_id), 0);
    }
  }

  function handleStepPassage(delta) {
    if (!filteredPassages.length) return;
    let nextIdx;
    if (activeFilterIndex === -1) {
      nextIdx = delta > 0 ? 0 : filteredPassages.length - 1;
    } else {
      nextIdx = (activeFilterIndex + delta + filteredPassages.length) % filteredPassages.length;
    }
    const target = filteredPassages[nextIdx];
    setSelectedPassageIds([target.passage_id]);
    setActivePassageId(target.passage_id);
    scrollToPassage(target.passage_id);
  }

  function handleClearSelection() {
    setSelectedPassageIds([]);
    setActivePassageId(null);
  }

  function handleJumpFromAnalytics({ passageId, charStart }) {
    setMatchTypeFilter('all');
    setSourceFilter('all');
    if (passageId) {
      setSelectedPassageIds([passageId]);
      setActivePassageId(passageId);
    }
    setPendingJump({ passageId: passageId || null, charStart: charStart ?? null });
    setActiveTab('detailed');
  }

  const hasMultiplePages = pageBlocks.length > 1;
  markRefs.current = {};
  segOffsetRefs.current = [];
  const coverage = report.coverage || null;
  const isOnlineReport =
    report.analysis_mode === 'online_assisted' || coverage?.analysis_mode === 'online_assisted';

  return (
    <div>
      {/* Report Top Header */}
      <div className="report-topbar">
        <div>
          <h1 className="page-title">{report.submission_title}</h1>
          <div className="report-meta">
            {report.submission_format.toUpperCase()} · {report.page_count}{' '}
            {report.page_count === 1 ? 'page' : 'pages'} ·{' '}
            {isOnlineReport ? 'Online-assisted analysis' : 'Local repository analysis'} ·{' '}
            {formatReportDate(report.created_at)}
          </div>
        </div>
        <div className="no-print" style={{ display: 'flex', gap: 8, flexWrap: 'wrap' }}>
          <a
            href={getExportReportUrl(report.report_id)}
            download={`scholartrace_report_${report.report_id}.json`}
            className="btn btn-secondary btn-sm"
          >
            Export JSON
          </a>
          <button
            type="button"
            className="btn btn-secondary btn-sm"
            onClick={() => window.print()}
          >
            Print
          </button>
        </div>
      </div>

      {/* Report Tabs: Detailed report | Analytics */}
      <div className="tab-bar no-print" role="tablist" aria-label="Report views">
        <button
          type="button"
          role="tab"
          aria-selected={activeTab === 'detailed'}
          className={`tab-btn ${activeTab === 'detailed' ? 'active' : ''}`}
          onClick={() => setActiveTab('detailed')}
        >
          Detailed report
        </button>
        <button
          type="button"
          role="tab"
          aria-selected={activeTab === 'analytics'}
          className={`tab-btn ${activeTab === 'analytics' ? 'active' : ''}`}
          onClick={() => setActiveTab('analytics')}
        >
          Analytics
        </button>
      </div>

      {/* Coverage & Transparency Banner for Online-Assisted Reports */}
      {isOnlineReport && coverage && (
        <section className="coverage-panel" aria-label="Online search coverage and transparency" data-testid="coverage-panel">
          <div className="coverage-header">
            <strong>Online-assisted coverage</strong>
            <span>
              Providers searched:{' '}
              {(coverage.providers_searched || []).length > 0
                ? coverage.providers_searched.join(', ')
                : 'None'}
            </span>
          </div>
          <div className="coverage-metrics">
            <span>
              Candidates discovered: <strong>{coverage.candidates_discovered ?? 0}</strong>
            </span>
            <span>
              Unique candidates: <strong>{coverage.unique_candidates ?? 0}</strong>
            </span>
            <span>
              Papers retrieved: <strong>{coverage.papers_retrieved ?? 0}</strong>
            </span>
            <span>
              Papers indexed: <strong>{coverage.papers_indexed ?? 0}</strong>
            </span>
            {coverage.indexed_papers_at_start != null && (
              <span>Local papers at start: <strong>{coverage.indexed_papers_at_start}</strong></span>
            )}
            {coverage.papers_newly_indexed != null && (
              <span>Newly indexed: <strong>{coverage.papers_newly_indexed}</strong></span>
            )}
            <span>
              Total papers compared: <strong>{coverage.papers_compared ?? metrics.total_indexed_docs}</strong>
            </span>
            <span>
              Inaccessible / failed: <strong>{coverage.papers_inaccessible_or_failed ?? 0}</strong>
            </span>
            <span>
              Provider search status:{' '}
              <strong>{coverage.provider_search_incomplete ? 'Incomplete (partial)' : 'Complete'}</strong>
            </span>
          </div>
          {(coverage.papers_compared ?? metrics.total_indexed_docs ?? 0) < 10 && (
            <div className="coverage-warning">
              Very small comparison corpus. Check that your existing database is loaded; a low score against few papers is not evidence of originality.
            </div>
          )}
          {(coverage.provider_warnings || []).length > 0 && (
            <div className="coverage-warning">
              Coverage notes: {coverage.provider_warnings.join(' · ')}
            </div>
          )}
          <p className="coverage-note">
            {coverage.transparency_note ||
              'Similarity results apply strictly to the documents actually retrieved and compared. A paper appearing in an external catalog does not mean its full text was analyzed.'}
          </p>
        </section>
      )}

      {/* Active Exclusions Notice */}
      {(exclusions.exclude_bibliography || exclusions.exclude_quotes) && (
        <div className="notice">
          <strong>Active exclusions:</strong>{' '}
          {exclusions.exclude_bibliography &&
            `Bibliography excluded (${exclusions.excluded_bibliography_tokens} words). `}
          {exclusions.exclude_quotes &&
            `Quoted text excluded (${exclusions.excluded_quote_tokens} words). `}
          {summary.denominator_note}
        </div>
      )}

      {activeTab === 'analytics' ? (
        <ReportAnalytics report={report} onJumpToPassage={handleJumpFromAnalytics} />
      ) : (
      /* 70 / 30 Document Review Layout */
      <div className="report-workspace">
        {/* Left Section (~70%): Document Reader */}
        <div>
          <div className="report-doc-toolbar no-print">
            <div style={{ display: 'flex', alignItems: 'center', gap: 10, flexWrap: 'wrap' }}>
              <div className="filter-group" role="group" aria-label="Filter passage matches">
                <button
                  type="button"
                  className={`filter-btn ${matchTypeFilter === 'all' ? 'active' : ''}`}
                  onClick={() => setMatchTypeFilter('all')}
                >
                  All ({report.passages.length})
                </button>
                <button
                  type="button"
                  className={`filter-btn ${matchTypeFilter === 'exact' ? 'active' : ''}`}
                  onClick={() => setMatchTypeFilter('exact')}
                >
                  Exact ({summary.exact_passage_count})
                </button>
                <button
                  type="button"
                  className={`filter-btn ${matchTypeFilter === 'potential_modified' ? 'active' : ''}`}
                  onClick={() => setMatchTypeFilter('potential_modified')}
                >
                  Modified ({summary.modified_passage_count})
                </button>
              </div>

              {activeSourceObj && (
                <span style={{ fontSize: '0.82rem', color: 'var(--text-secondary)' }}>
                  Source [{activeSourceObj.rank}] ·{' '}
                  <button
                    type="button"
                    className="link-btn"
                    style={{ fontSize: '0.82rem' }}
                    onClick={() => setSourceFilter('all')}
                  >
                    Clear filter
                  </button>
                </span>
              )}
            </div>

            {filteredPassages.length > 0 && (
              <div className="passage-nav">
                <span>
                  {activeFilterIndex >= 0
                    ? `Passage ${activeFilterIndex + 1} of ${filteredPassages.length}`
                    : `${filteredPassages.length} matching ${
                        filteredPassages.length === 1 ? 'passage' : 'passages'
                      }`}
                </span>
                <button
                  type="button"
                  className="btn btn-secondary btn-sm"
                  onClick={() => handleStepPassage(-1)}
                  aria-label="Previous matching passage"
                >
                  Prev
                </button>
                <button
                  type="button"
                  className="btn btn-secondary btn-sm"
                  onClick={() => handleStepPassage(1)}
                  aria-label="Next matching passage"
                >
                  Next
                </button>
              </div>
            )}
          </div>

          <article
            className="document-canvas"
            data-testid="highlighted-document"
            aria-label="Submitted document text"
          >
            {pageBlocks.map((pb) => (
              <div key={pb.page}>
                {hasMultiplePages && <div className="page-divider">Page {pb.page}</div>}
                {pb.segments.map((seg) => {
                  if (!seg.primary) {
                    return (
                      <span
                        key={seg.key}
                        ref={(el) => {
                          if (el) segOffsetRefs.current.push({ start: seg.start, end: seg.end, el });
                        }}
                      >
                        {seg.text}
                      </span>
                    );
                  }
                  const color = getSourceColor(seg.primary.color_index);
                  const isSelected = seg.matchingIds.includes(activePassageId);
                  const isModified = seg.primary.match_type === 'potential_modified';
                  const distinctRanks = Array.from(
                    new Set(
                      seg.matchingIds
                        .map((id) => passageById[id]?.source_rank)
                        .filter((r) => r != null)
                    )
                  ).sort((a, b) => a - b);

                  return (
                    <mark
                      key={seg.key}
                      ref={(el) => {
                        if (el) {
                          for (const id of seg.matchingIds) {
                            if (!markRefs.current[id]) {
                              markRefs.current[id] = el;
                            }
                          }
                        }
                      }}
                      role="button"
                      tabIndex={0}
                      data-testid={`highlight-segment-${seg.primary.passage_id}`}
                      className={`highlight-mark ${isSelected ? 'selected' : ''} ${
                        isModified ? 'modified' : ''
                      }`}
                      style={{
                        backgroundColor: color.bg,
                      }}
                      title={`${seg.primary.paper_title} (${
                        isModified ? 'Modified passage' : 'Exact match'
                      }) — Click to inspect`}
                      onClick={() => handleSegmentClick(seg.matchingIds)}
                      onKeyDown={(e) => {
                        if (e.key === 'Enter' || e.key === ' ') {
                          e.preventDefault();
                          handleSegmentClick(seg.matchingIds);
                        }
                      }}
                    >
                      {seg.text}
                      <sup
                        className="source-ref-num"
                        style={{
                          backgroundColor: color.bg,
                          border: `1px solid ${color.border}`,
                          color: color.text,
                        }}
                      >
                        {distinctRanks.join(', ')}
                      </sup>
                    </mark>
                  );
                })}
              </div>
            ))}
          </article>

          {report.highlighting_note && (
            <p className="doc-footnote">{report.highlighting_note}</p>
          )}
        </div>

        {/* Right Section (~30%): Summary, Inspector, Ranked Sources */}
        <aside className="report-sidebar" aria-label="Similarity summary and sources">
          {/* Compact Summary Block */}
          <div className="summary-box">
            <div className="summary-score-row">
              <span className="summary-score-label">Overall similarity</span>
              <span
                className="summary-score-value"
                data-testid="overall-similarity-value"
              >
                {summary.overall_similarity_percent.toFixed(2)}%
              </span>
            </div>

            <dl className="summary-metrics">
              <dt>Matching words</dt>
              <dd>{summary.unique_total_matched_tokens.toLocaleString()}</dd>

              <dt>Total eligible words</dt>
              <dd>{summary.eligible_query_tokens.toLocaleString()}</dd>

              <dt>Matching sources</dt>
              <dd>{summary.matching_sources_count}</dd>

              <dt>Exact / modified</dt>
              <dd>
                {summary.exact_similarity_percent.toFixed(1)}% / +
                {summary.additional_approx_similarity_percent.toFixed(1)}%
              </dd>
            </dl>
          </div>

          {/* Passage Comparison Inspector */}
          <PassageInspector
            matchingPassages={inspectedPassages}
            activePassageId={activePassageId}
            onSelectPassage={setActivePassageId}
            onClearSelection={handleClearSelection}
          />

          {/* Ranked Matching Sources */}
          <div className="sources-panel">
            <div className="sources-panel-header">
              <h2 className="section-heading" style={{ fontSize: '0.9rem' }}>
                Matching sources ({sources.length})
              </h2>
              {sourceFilter !== 'all' && (
                <button
                  type="button"
                  className="link-btn"
                  style={{ fontSize: '0.78rem' }}
                  onClick={() => setSourceFilter('all')}
                >
                  Show all
                </button>
              )}
            </div>

            {sources.length === 0 ? (
              <div style={{ padding: '14px 16px', fontSize: '0.85rem', color: 'var(--text-secondary)' }}>
                No matching passages of at least {metrics.min_passage_length} words were found in
                the indexed repository.
              </div>
            ) : (
              <div>
                {sources.map((src) => {
                  const color = getSourceColor(src.color_index);
                  const isActive = sourceFilter === src.doc_id;
                  return (
                    <div
                      key={src.doc_id}
                      className={`source-item ${isActive ? 'active' : ''}`}
                      role="button"
                      tabIndex={0}
                      onClick={() => handleSourceSelect(src.doc_id)}
                      onKeyDown={(e) => {
                        if (e.key === 'Enter' || e.key === ' ') {
                          e.preventDefault();
                          handleSourceSelect(src.doc_id);
                        }
                      }}
                    >
                      <div className="source-item-top">
                        <div style={{ display: 'flex', gap: 8, alignItems: 'flex-start', minWidth: 0 }}>
                          <span
                            className="source-rank-swatch"
                            style={{
                              background: color.bg,
                              borderColor: color.border,
                              color: color.text,
                            }}
                          >
                            {src.rank}
                          </span>
                          <div style={{ minWidth: 0 }}>
                            <div className="source-item-title">{src.title}</div>
                            <div className="source-item-meta">
                              {(src.authors || []).slice(0, 2).join(', ')}
                              {(src.authors || []).length > 2 ? ' et al.' : ''}
                              {src.year ? ` (${src.year})` : ''}
                            </div>
                          </div>
                        </div>

                        <div>
                          <div className="source-item-pct">
                            {src.total_similarity_percent.toFixed(1)}%
                          </div>
                          <div className="source-item-words">
                            {src.total_matched_tokens} words
                          </div>
                        </div>
                      </div>

                      <div className="source-item-footer">
                        <span>
                          {formatSourceTypeLabel(src.source_type)} · {src.exact_passage_count} exact
                          {src.modified_passage_count > 0
                            ? `, ${src.modified_passage_count} modified`
                            : ''}
                        </span>
                        {src.source_url && (
                          <a
                            href={src.source_url}
                            target="_blank"
                            rel="noopener noreferrer"
                            onClick={(e) => e.stopPropagation()}
                          >
                            Source
                          </a>
                        )}
                      </div>
                    </div>
                  );
                })}
              </div>
            )}
          </div>

          {/* Academic Integrity Disclaimer */}
          <div className="report-disclaimer">
            Similarity is calculated against the documents actually compared and does not by itself
            establish plagiarism. Overlapping passages may reflect cited definitions, quotations, or
            standard academic phrasing.
          </div>
        </aside>
      </div>
      )}
    </div>
  );
}
