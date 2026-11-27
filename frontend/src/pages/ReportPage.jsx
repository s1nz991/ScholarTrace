import React, { useMemo, useState } from 'react';
import {
  AlertTriangle,
  Download,
  ExternalLink,
  Filter,
  Info,
  Printer,
  ShieldAlert,
} from 'lucide-react';
import PassageInspector from '../components/PassageInspector';
import {
  formatSourceTypeLabel,
  getSourceColor,
  getSourceTypeBadgeClass,
} from '../components/HighlightPalette';
import { getExportReportUrl } from '../services/api';

export default function ReportPage({ report, onNavigate }) {
  const [matchTypeFilter, setMatchTypeFilter] = useState('all'); // 'all' | 'exact' | 'potential_modified'
  const [sourceFilter, setSourceFilter] = useState('all'); // 'all' | doc_id
  const [selectedPassageIds, setSelectedPassageIds] = useState([]);
  const [activePassageId, setActivePassageId] = useState(null);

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

  // Build page-grouped segments from backend highlight_segments so page numbers are visible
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

  if (!report) {
    return (
      <div className="card">
        <h2 className="card-title">No Similarity Report Loaded</h2>
        <p style={{ color: 'var(--ink-secondary)' }}>
          Analyze a document from the Dashboard or open a recent report to view color-coded
          highlights and side-by-side source comparisons.
        </p>
        <button
          type="button"
          className="btn btn-primary"
          onClick={() => onNavigate?.('dashboard')}
        >
          Go to Dashboard
        </button>
      </div>
    );
  }

  const { summary, exclusions, algorithm_metrics: metrics, ranked_sources: sources } = report;

  function handleSegmentClick(matchingIds) {
    if (!matchingIds.length) return;
    setSelectedPassageIds(matchingIds);
    setActivePassageId(matchingIds[0]);
  }

  function handleSourceCardClick(docId) {
    const nextFilter = sourceFilter === docId ? 'all' : docId;
    setSourceFilter(nextFilter);
    const firstMatch = (report.passages || []).find(
      (p) =>
        p.doc_id === docId &&
        (matchTypeFilter === 'all' || p.match_type === matchTypeFilter)
    );
    if (firstMatch) {
      setSelectedPassageIds([firstMatch.passage_id]);
      setActivePassageId(firstMatch.passage_id);
    }
  }

  const overallColor =
    summary.overall_similarity_percent >= 40
      ? 'var(--accent-rose)'
      : summary.overall_similarity_percent >= 15
      ? 'var(--accent-amber)'
      : 'var(--accent-emerald)';

  return (
    <div>
      {/* Header + Actions */}
      <div className="page-header">
        <div>
          <h1 className="page-title">{report.submission_title}</h1>
          <p className="page-subtitle">
            Report ID: <span className="mono">{report.report_id}</span> ·{' '}
            {report.submission_format.toUpperCase()} ({report.page_count} page
            {report.page_count === 1 ? '' : 's'}) · Generated{' '}
            {new Date(report.created_at).toLocaleString()}
          </p>
        </div>
        <div className="no-print" style={{ display: 'flex', gap: 10, flexWrap: 'wrap' }}>
          <a
            href={getExportReportUrl(report.report_id)}
            download={`scholartrace_report_${report.report_id}.json`}
            className="btn btn-secondary"
          >
            <Download size={16} /> Export JSON
          </a>
          <button type="button" className="btn btn-primary" onClick={() => window.print()}>
            <Printer size={16} /> Print Report
          </button>
        </div>
      </div>

      {/* Academic Integrity Disclaimer */}
      <div className="alert alert-warning">
        <ShieldAlert size={18} style={{ flexShrink: 0, marginTop: 2 }} />
        <div>
          <strong>Interpretation Notice:</strong> {report.disclaimer}
        </div>
      </div>

      {/* Active Exclusions Notice */}
      {(exclusions.exclude_bibliography || exclusions.exclude_quotes) && (
        <div className="alert alert-info">
          <Info size={18} style={{ flexShrink: 0, marginTop: 2 }} />
          <div>
            <strong>Exclusions Active:</strong>{' '}
            {exclusions.exclude_bibliography &&
              `Bibliography excluded (${exclusions.excluded_bibliography_tokens} tokens). `}
            {exclusions.exclude_quotes &&
              `Quoted text excluded (${exclusions.excluded_quote_tokens} tokens). `}
            {summary.denominator_note}
          </div>
        </div>
      )}

      {/* Top Metrics Strip */}
      <div className="grid-4" style={{ marginBottom: 18 }}>
        <div className="stat-card" style={{ borderTop: `4px solid ${overallColor}` }}>
          <div className="stat-label">Overall Text Similarity</div>
          <div
            className="stat-value"
            style={{ fontSize: '2.15rem', color: overallColor }}
            data-testid="overall-similarity-value"
          >
            {summary.overall_similarity_percent.toFixed(2)}%
          </div>
          <div className="stat-hint">
            {summary.unique_total_matched_tokens} / {summary.eligible_query_tokens} eligible words
          </div>
        </div>
        <div className="stat-card">
          <div className="stat-label">Exact Matching</div>
          <div className="stat-value">{summary.exact_similarity_percent.toFixed(2)}%</div>
          <div className="stat-hint">
            {summary.unique_exact_matched_tokens} unique tokens · {summary.exact_passage_count}{' '}
            passage(s)
          </div>
        </div>
        <div className="stat-card">
          <div className="stat-label">Additional Modified (LCS)</div>
          <div className="stat-value">
            +{summary.additional_approx_similarity_percent.toFixed(2)}%
          </div>
          <div className="stat-hint">
            {summary.unique_additional_approx_tokens} aligned tokens ·{' '}
            {summary.modified_passage_count} passage(s)
          </div>
        </div>
        <div className="stat-card">
          <div className="stat-label">Matching Sources & DSA</div>
          <div className="stat-value">{summary.matching_sources_count}</div>
          <div className="stat-hint">
            {metrics.candidate_doc_count}/{metrics.total_indexed_docs} candidates ·{' '}
            {metrics.execution_time_ms.toFixed(1)} ms
          </div>
        </div>
      </div>

      {/* Filter Bar */}
      <div
        className="card no-print"
        style={{
          padding: '12px 16px',
          marginBottom: 18,
          display: 'flex',
          flexWrap: 'wrap',
          alignItems: 'center',
          justifyContent: 'space-between',
          gap: 12,
        }}
      >
        <div style={{ display: 'flex', alignItems: 'center', gap: 10, flexWrap: 'wrap' }}>
          <span
            style={{
              fontSize: '0.84rem',
              fontWeight: 600,
              color: 'var(--ink-secondary)',
              display: 'inline-flex',
              alignItems: 'center',
              gap: 6,
            }}
          >
            <Filter size={15} /> Filter Matches:
          </span>
          <div className="tabs">
            <button
              type="button"
              className={`tab-btn ${matchTypeFilter === 'all' ? 'active' : ''}`}
              onClick={() => setMatchTypeFilter('all')}
            >
              All ({report.passages.length})
            </button>
            <button
              type="button"
              className={`tab-btn ${matchTypeFilter === 'exact' ? 'active' : ''}`}
              onClick={() => setMatchTypeFilter('exact')}
            >
              Exact ({summary.exact_passage_count})
            </button>
            <button
              type="button"
              className={`tab-btn ${matchTypeFilter === 'potential_modified' ? 'active' : ''}`}
              onClick={() => setMatchTypeFilter('potential_modified')}
            >
              Potential Modified ({summary.modified_passage_count})
            </button>
          </div>
        </div>

        <div style={{ display: 'flex', alignItems: 'center', gap: 8 }}>
          <label htmlFor="source-filter-select" style={{ fontSize: '0.84rem', fontWeight: 600 }}>
            Source:
          </label>
          <select
            id="source-filter-select"
            className="select"
            style={{ width: 'auto', minWidth: 220 }}
            value={sourceFilter}
            onChange={(e) => setSourceFilter(e.target.value)}
          >
            <option value="all">All Matching Sources ({sources.length})</option>
            {sources.map((s) => (
              <option key={s.doc_id} value={s.doc_id}>
                #{s.rank} {s.title.slice(0, 48)} ({s.total_similarity_percent.toFixed(1)}%)
              </option>
            ))}
          </select>
        </div>
      </div>

      {/* Main Split Workspace */}
      <div className="report-workspace">
        {/* Left: Highlighted Extracted Text */}
        <div>
          <div className="document-canvas" data-testid="highlighted-document">
            {pageBlocks.map((pb) => (
              <div key={pb.page}>
                <div className="page-divider">Page {pb.page}</div>
                {pb.segments.map((seg) => {
                  if (!seg.primary) {
                    return <span key={seg.key}>{seg.text}</span>;
                  }
                  const color = getSourceColor(seg.primary.color_index);
                  const isSelected = seg.matchingIds.includes(activePassageId);
                  const isModified = seg.primary.match_type === 'potential_modified';
                  const distinctSources = new Set(
                    seg.matchingIds.map((id) => passageById[id]?.doc_id)
                  ).size;

                  return (
                    <mark
                      key={seg.key}
                      role="button"
                      tabIndex={0}
                      data-testid={`highlight-segment-${seg.primary.passage_id}`}
                      className={`highlight-mark ${isSelected ? 'selected' : ''} ${
                        isModified ? 'modified' : ''
                      }`}
                      style={{
                        backgroundColor: color.bg,
                        color: 'inherit',
                      }}
                      title={`${seg.primary.paper_title} (${
                        isModified ? 'Potential Modified · LCS' : 'Exact Match'
                      }) — Click to compare side by side`}
                      onClick={() => handleSegmentClick(seg.matchingIds)}
                      onKeyDown={(e) => {
                        if (e.key === 'Enter' || e.key === ' ') {
                          e.preventDefault();
                          handleSegmentClick(seg.matchingIds);
                        }
                      }}
                    >
                      {seg.text}
                      {distinctSources > 1 && (
                        <sup className="multi-source-sup">{distinctSources} sources</sup>
                      )}
                    </mark>
                  );
                })}
              </div>
            ))}
          </div>
          <p
            style={{
              fontSize: '0.78rem',
              color: 'var(--ink-muted)',
              marginTop: 8,
              display: 'flex',
              alignItems: 'center',
              gap: 6,
            }}
          >
            <AlertTriangle size={13} /> {report.highlighting_note}
          </p>
        </div>

        {/* Right: Side-by-Side Inspector + Ranked Source Cards */}
        <div style={{ display: 'flex', flexDirection: 'column', gap: 16 }}>
          <PassageInspector
            matchingPassages={inspectedPassages}
            activePassageId={activePassageId}
            onSelectPassage={setActivePassageId}
          />

          <div className="card">
            <h3 className="card-title">
              Ranked Matching Sources ({sources.length})
              <span
                style={{
                  fontSize: '0.74rem',
                  fontWeight: 500,
                  color: 'var(--ink-muted)',
                  marginLeft: 'auto',
                }}
              >
                Sorted via Merge Sort
              </span>
            </h3>
            <p style={{ fontSize: '0.78rem', color: 'var(--ink-muted)', marginTop: -6 }}>
              Per-source percentages may sum above overall similarity when multiple papers share
              overlapping passages; overall similarity uses interval merging to avoid double-counting.
            </p>

            {sources.length === 0 ? (
              <p style={{ color: 'var(--ink-secondary)', fontSize: '0.9rem', margin: 0 }}>
                No qualifying matching passages (≥ {metrics.min_passage_length} words) were found in
                the indexed reference corpus.
              </p>
            ) : (
              sources.map((src) => {
                const color = getSourceColor(src.color_index);
                const isActive = sourceFilter === src.doc_id;
                return (
                  <div
                    key={src.doc_id}
                    className={`source-card ${isActive ? 'active' : ''}`}
                    onClick={() => handleSourceCardClick(src.doc_id)}
                    role="button"
                    tabIndex={0}
                    onKeyDown={(e) => {
                      if (e.key === 'Enter' || e.key === ' ') {
                        e.preventDefault();
                        handleSourceCardClick(src.doc_id);
                      }
                    }}
                  >
                    <div
                      style={{
                        display: 'flex',
                        justifyContent: 'space-between',
                        alignItems: 'flex-start',
                        gap: 10,
                      }}
                    >
                      <div style={{ display: 'flex', gap: 8, alignItems: 'flex-start' }}>
                        <span
                          style={{
                            width: 24,
                            height: 24,
                            borderRadius: 6,
                            background: color.dot,
                            color: '#ffffff',
                            fontWeight: 700,
                            fontSize: '0.78rem',
                            display: 'inline-flex',
                            alignItems: 'center',
                            justifyContent: 'center',
                            flexShrink: 0,
                          }}
                        >
                          {src.rank}
                        </span>
                        <div>
                          <div style={{ fontWeight: 600, fontSize: '0.92rem' }}>{src.title}</div>
                          <div style={{ fontSize: '0.8rem', color: 'var(--ink-secondary)' }}>
                            {(src.authors || []).slice(0, 3).join(', ')}
                            {(src.authors || []).length > 3 ? ' et al.' : ''}
                            {src.year ? ` (${src.year})` : ''}
                          </div>
                        </div>
                      </div>
                      <div style={{ textAlign: 'right', flexShrink: 0 }}>
                        <div style={{ fontWeight: 700, fontSize: '1.05rem', color: color.text }}>
                          {src.total_similarity_percent.toFixed(1)}%
                        </div>
                        <div style={{ fontSize: '0.74rem', color: 'var(--ink-muted)' }}>
                          {src.total_matched_tokens} words
                        </div>
                      </div>
                    </div>

                    <div
                      style={{
                        marginTop: 8,
                        display: 'flex',
                        flexWrap: 'wrap',
                        gap: 6,
                        alignItems: 'center',
                      }}
                    >
                      <span className={getSourceTypeBadgeClass(src.source_type)}>
                        {formatSourceTypeLabel(src.source_type)}
                      </span>
                      <span className="badge badge-exact">
                        {src.exact_passage_count} exact ({src.exact_similarity_percent.toFixed(1)}%)
                      </span>
                      {src.modified_passage_count > 0 && (
                        <span className="badge badge-modified">
                          {src.modified_passage_count} LCS (+
                          {src.additional_approx_percent.toFixed(1)}%)
                        </span>
                      )}
                      {src.source_url && (
                        <a
                          href={src.source_url}
                          target="_blank"
                          rel="noopener noreferrer"
                          onClick={(e) => e.stopPropagation()}
                          style={{
                            fontSize: '0.76rem',
                            marginLeft: 'auto',
                            display: 'inline-flex',
                            alignItems: 'center',
                            gap: 3,
                          }}
                        >
                          Paper <ExternalLink size={11} />
                        </a>
                      )}
                    </div>
                  </div>
                );
              })
            )}
          </div>
        </div>
      </div>
    </div>
  );
}
