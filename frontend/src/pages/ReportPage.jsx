import React, { useEffect, useMemo, useRef, useState } from 'react';
import PassageInspector from '../components/PassageInspector';
import ReportAnalytics from '../components/ReportAnalytics';
import { formatSourceTypeLabel, getSourceColor } from '../components/HighlightPalette';
import { getExportReportUrl, uploadReference } from '../services/api';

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

function formatRefStatus(status) {
  switch (status) {
    case 'indexed_local':
    case 'matched_local':
      return { label: 'Indexed (Local)', cls: 'indexed' };
    case 'retrieved_full_text':
      return { label: 'Retrieved Full Text', cls: 'indexed' };
    case 'metadata_only_paywalled':
      return { label: 'Paywalled / Metadata Only', cls: 'busy' };
    case 'retrieval_failed':
      return { label: 'Retrieval Failed', cls: 'failed' };
    case 'unresolved':
      return { label: 'Unresolved', cls: 'unavailable' };
    default:
      return { label: status || 'Unknown', cls: '' };
  }
}

function normalizeRefCoverage(raw) {
  if (!raw) return null;
  const total = Number(raw.total_references ?? raw.total_extracted ?? 0);
  const local = Number(raw.indexed_local_count ?? raw.matched_local_count ?? 0);
  const retrieved = Number(raw.retrieved_full_text_count ?? 0);
  const accessible = Number(raw.accessible_total_count ?? raw.full_text_available_count ?? (local + retrieved));
  const paywalled = Number(raw.metadata_only_paywalled_count ?? 0);
  const failed = Number(raw.retrieval_failed_count ?? 0);
  const unresolved = Number(raw.unresolved_count ?? 0);
  const entries = (raw.references || raw.entries || []).map((r, idx) => {
    const authorsVal = Array.isArray(r.resolved_authors) && r.resolved_authors.length > 0
      ? r.resolved_authors.join(', ')
      : (r.authors || r.extracted_authors || '');
    return {
      index: r.ref_number ?? r.index ?? (idx + 1),
      citation_key: r.citation_key || `[${r.ref_number ?? r.index ?? (idx + 1)}]`,
      title: r.resolved_title || r.extracted_title || r.raw_text || r.raw_citation || 'Untitled reference',
      authors: authorsVal,
      year: r.resolved_year ?? r.year ?? r.extracted_year ?? null,
      doi: r.resolved_doi || r.doi || r.extracted_doi || null,
      source_url: r.resolved_url || r.source_url || null,
      status: r.status || 'unresolved',
      detail: r.status_reason || r.detail || '',
      local_paper_id: r.local_paper_id || null,
    };
  });
  return {
    total,
    local,
    retrieved,
    accessible,
    paywalled,
    failed,
    unresolved,
    coverage_percent: Number(raw.coverage_percent ?? (total > 0 ? (accessible / total) * 100 : 0)),
    incomplete_coverage: Boolean(raw.incomplete_coverage ?? (total > 0 && accessible < total)),
    coverage_note:
      raw.coverage_note ||
      (total > 0 && accessible < total
        ? `${accessible} of ${total} cited references had accessible full text (${paywalled} paywalled/metadata-only, ${failed + unresolved} failed/unresolved). Similarity reflects only retrieved full-text sources.`
        : ''),
    entries,
  };
}

export default function ReportPage({ report, onNavigate, onCorpusChanged }) {
  const [activeTab, setActiveTab] = useState('detailed'); // 'detailed' | 'references' | 'analytics'
  const [matchTypeFilter, setMatchTypeFilter] = useState('all'); // 'all' | 'exact' | 'potential_modified'
  const [citationFilter, setCitationFilter] = useState('all'); // 'all' | 'uncited' | 'cited'
  const [sourceFilter, setSourceFilter] = useState('all'); // 'all' | doc_id
  const [selectedPassageIds, setSelectedPassageIds] = useState([]);
  const [activePassageId, setActivePassageId] = useState(null);
  const [pendingJump, setPendingJump] = useState(null);
  const [uploadingRefKey, setUploadingRefKey] = useState(null);
  const [uploadedRefs, setUploadedRefs] = useState({});
  const [refUploadMessage, setRefUploadMessage] = useState('');
  const [refUploadError, setRefUploadError] = useState('');
  const refFileInputRef = useRef(null);
  const activeUploadRefObj = useRef(null);
  const markRefs = useRef({});
  const segOffsetRefs = useRef([]);

  useEffect(() => {
    setActiveTab('detailed');
    setMatchTypeFilter('all');
    setCitationFilter('all');
    setSourceFilter('all');
    setSelectedPassageIds([]);
    setActivePassageId(null);
    setPendingJump(null);
    setUploadedRefs({});
    setRefUploadMessage('');
    setRefUploadError('');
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
      if (citationFilter !== 'all') {
        const cs = p.citation_status || 'uncited';
        if (cs !== citationFilter) return false;
      }
      if (sourceFilter !== 'all' && p.doc_id !== sourceFilter) return false;
      return true;
    });
  }, [report, matchTypeFilter, citationFilter, sourceFilter]);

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
            Analyze a document or open a saved report from History to review highlighted passages and
            matching sources.
          </p>
          <div style={{ display: 'flex', gap: 10 }}>
            <button
              type="button"
              className="btn btn-primary"
              onClick={() => onNavigate?.('dashboard')}
            >
              Analyze Document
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
  const coverage = report.coverage || null;
  const refsCov = normalizeRefCoverage(report.references_coverage);
  const refEntries = refsCov?.entries || [];
  const semReview = report.semantic_review || null;
  const semMatches = report.semantic_matches || [];
  const hasCitationInfo = (report.passages || []).some((p) => Boolean(p.citation_status));
  const citedCount = (report.passages || []).filter((p) => p.citation_status === 'cited').length;
  const uncitedCount = (report.passages || []).length - citedCount;

  const isUnifiedOrOnline =
    report.analysis_mode === 'unified' ||
    report.analysis_mode === 'online_assisted' ||
    coverage?.analysis_mode === 'unified' ||
    coverage?.analysis_mode === 'online_assisted';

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
        (matchTypeFilter === 'all' || p.match_type === matchTypeFilter) &&
        (citationFilter === 'all' || (p.citation_status || 'uncited') === citationFilter)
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
    setCitationFilter('all');
    setSourceFilter('all');
    if (passageId) {
      setSelectedPassageIds([passageId]);
      setActivePassageId(passageId);
    }
    setPendingJump({ passageId: passageId || null, charStart: charStart ?? null });
    setActiveTab('detailed');
  }

  function triggerRefPdfUpload(refEntry) {
    activeUploadRefObj.current = refEntry;
    setRefUploadError('');
    setRefUploadMessage('');
    if (refFileInputRef.current) {
      refFileInputRef.current.value = '';
      refFileInputRef.current.click();
    }
  }

  async function handleRefFileChosen(e) {
    const file = e.target.files?.[0];
    const refEntry = activeUploadRefObj.current;
    if (!file || !refEntry) return;

    const key = refEntry.citation_key || String(refEntry.index);
    setUploadingRefKey(key);
    setRefUploadError('');
    setRefUploadMessage('');

    try {
      const fd = new FormData();
      fd.append('file', file);
      fd.append('title', refEntry.title || file.name);
      if (refEntry.authors) fd.append('authors', refEntry.authors);
      if (refEntry.year) fd.append('year', String(refEntry.year));
      if (refEntry.doi) fd.append('doi', refEntry.doi);
      const result = await uploadReference(fd);
      setUploadedRefs((prev) => ({ ...prev, [key]: result.id || true }));
      setRefUploadMessage(
        `Indexed "${refEntry.title || file.name}" into your local repository. Re-run Analyze Document to include it in similarity scoring.`
      );
      onCorpusChanged?.();
    } catch (err) {
      setRefUploadError(err.message || 'Failed to upload reference PDF.');
    } finally {
      setUploadingRefKey(null);
    }
  }

  const hasMultiplePages = pageBlocks.length > 1;
  markRefs.current = {};
  segOffsetRefs.current = [];
  const hasIncompleteCoverage = Boolean(
    refsCov?.incomplete_coverage || coverage?.provider_search_incomplete
  );

  return (
    <div>
      {/* Hidden file picker for legally obtained paywalled reference PDFs */}
      <input
        ref={refFileInputRef}
        type="file"
        accept=".pdf,.docx,.txt"
        style={{ display: 'none' }}
        onChange={handleRefFileChosen}
      />

      {/* Report Top Header */}
      <div className="report-topbar">
        <div>
          <h1 className="page-title">{report.submission_title}</h1>
          <div className="report-meta">
            {report.submission_format.toUpperCase()} · {report.page_count}{' '}
            {report.page_count === 1 ? 'page' : 'pages'} ·{' '}
            {report.analysis_mode === 'unified'
              ? 'Unified analysis'
              : isUnifiedOrOnline
              ? 'Combined analysis'
              : 'Repository analysis'}{' '}
            · {formatReportDate(report.created_at)}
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

      {/* Report Tabs: Detailed report | References | Analytics */}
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
        {refsCov && refsCov.total > 0 && (
          <button
            type="button"
            role="tab"
            aria-selected={activeTab === 'references'}
            className={`tab-btn ${activeTab === 'references' ? 'active' : ''}`}
            onClick={() => setActiveTab('references')}
          >
            References ({refsCov.accessible}/{refsCov.total})
          </button>
        )}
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

      {/* Coverage & Transparency Banner */}
      {(isUnifiedOrOnline || refsCov) && (coverage || refsCov) && (
        <section
          className={`coverage-panel ${hasIncompleteCoverage ? 'incomplete' : ''}`}
          aria-label="Source discovery and retrieval coverage"
          data-testid="coverage-panel"
        >
          <div className="coverage-header">
            <strong>
              {hasIncompleteCoverage
                ? 'Incomplete source coverage — some referenced papers could not be retrieved'
                : 'Source discovery & retrieval coverage'}
            </strong>
            {coverage?.providers_searched?.length > 0 && (
              <span>Providers searched: {coverage.providers_searched.join(', ')}</span>
            )}
          </div>
          <div className="coverage-metrics">
            {refsCov && refsCov.total > 0 && (
              <>
                <span>
                  References retrieved (full text):{' '}
                  <strong>
                    {refsCov.accessible} / {refsCov.total} (
                    {refsCov.coverage_percent.toFixed(1)}%)
                  </strong>
                </span>
                <span>
                  Paywalled / metadata only:{' '}
                  <strong>{refsCov.paywalled}</strong>
                </span>
              </>
            )}
            {coverage && (
              <>
                <span>
                  Online candidates: <strong>{coverage.unique_candidates ?? 0}</strong>
                </span>
                <span>
                  Papers retrieved: <strong>{coverage.papers_retrieved ?? 0}</strong>
                </span>
                <span>
                  Papers compared:{' '}
                  <strong>{coverage.papers_compared ?? metrics.total_indexed_docs}</strong>
                </span>
              </>
            )}
          </div>
          {coverage?.provider_search_incomplete && (coverage.provider_warnings || []).length > 0 && (
            <div className="coverage-warning">
              Partial provider warning: {coverage.provider_warnings.join(' · ')}
            </div>
          )}
          <p className="coverage-note">
            {refsCov?.coverage_note ||
              coverage?.transparency_note ||
              'Similarity scores reflect only papers whose full text was legally retrieved and compared. Metadata or abstracts are never counted as full text.'}
            {refsCov &&
              (refsCov.paywalled > 0 || refsCov.failed > 0 || refsCov.unresolved > 0) && (
                <>
                  {' '}
                  <button
                    type="button"
                    className="link-btn"
                    style={{ fontSize: '0.79rem' }}
                    onClick={() => setActiveTab('references')}
                  >
                    Review unavailable references &amp; upload PDFs
                  </button>
                </>
              )}
          </p>
        </section>
      )}

      {/* Active Exclusions Notice */}
      {(exclusions.exclude_bibliography || exclusions.exclude_quotes) && (
        <div className="notice">
          <strong>Active exclusions:</strong>{' '}
          {exclusions.exclude_bibliography &&
            `Bibliography excluded (${exclusions.excluded_bibliography_tokens} words; appendix preserved). `}
          {exclusions.exclude_quotes &&
            `Quoted text excluded (${exclusions.excluded_quote_tokens} words). `}
          {summary.denominator_note}
        </div>
      )}

      {activeTab === 'analytics' ? (
        <ReportAnalytics report={report} onJumpToPassage={handleJumpFromAnalytics} />
      ) : activeTab === 'references' && refsCov ? (
        /* References Coverage & Legal PDF Upload Tab */
        <section className="panel" data-testid="references-coverage-panel">
          <div className="section-header">
            <div>
              <h2 className="section-heading">
                Cited reference retrieval coverage ({refsCov.accessible} of{' '}
                {refsCov.total} full text retrieved)
              </h2>
              <p className="analytics-sub">
                Paywalled or access-restricted references are never bypassed. You may upload legally
                obtained PDF copies directly into your repository below.
              </p>
            </div>
          </div>

          {refUploadMessage && (
            <div className="notice notice-success" role="status">
              {refUploadMessage}
            </div>
          )}
          {refUploadError && (
            <div className="notice notice-error" role="alert">
              {refUploadError}
            </div>
          )}

          <div className="kpi-grid" style={{ marginBottom: 16 }}>
            <div className="kpi-card">
              <div className="kpi-label">Extracted references</div>
              <div className="kpi-value">{refsCov.total}</div>
            </div>
            <div className="kpi-card">
              <div className="kpi-label">Local repository match</div>
              <div className="kpi-value">{refsCov.local}</div>
            </div>
            <div className="kpi-card">
              <div className="kpi-label">Retrieved full text</div>
              <div className="kpi-value">{refsCov.retrieved}</div>
            </div>
            <div className="kpi-card">
              <div className="kpi-label">Paywalled / metadata only</div>
              <div className="kpi-value">{refsCov.paywalled}</div>
            </div>
            <div className="kpi-card">
              <div className="kpi-label">Failed / unresolved</div>
              <div className="kpi-value">{refsCov.failed + refsCov.unresolved}</div>
            </div>
          </div>

          <div className="table-wrap">
            <table className="data-table">
              <thead>
                <tr>
                  <th>Ref</th>
                  <th>Title &amp; Authors</th>
                  <th className="col-num">Year</th>
                  <th>Status</th>
                  <th>Link</th>
                  <th className="col-action">Repository</th>
                </tr>
              </thead>
              <tbody>
                {refEntries.map((r) => {
                  const key = r.citation_key || String(r.index);
                  const wasUploaded = Boolean(uploadedRefs[key]);
                  const st = wasUploaded
                    ? { label: 'Uploaded & Indexed', cls: 'indexed' }
                    : formatRefStatus(r.status);
                  const needsUpload =
                    !wasUploaded &&
                    r.status !== 'indexed_local' &&
                    r.status !== 'matched_local' &&
                    r.status !== 'retrieved_full_text';
                  return (
                    <tr key={key}>
                      <td className="mono" style={{ whiteSpace: 'nowrap', fontWeight: 600 }}>
                        {r.citation_key}
                      </td>
                      <td>
                        <div style={{ fontWeight: 500, lineHeight: 1.35 }}>{r.title}</div>
                        <div style={{ fontSize: '0.78rem', color: 'var(--text-secondary)', marginTop: 2 }}>
                          {r.authors || 'Unknown authors'}
                          {r.doi ? ` · DOI: ${r.doi}` : ''}
                        </div>
                        {r.detail && (
                          <div style={{ fontSize: '0.76rem', color: 'var(--text-secondary)', marginTop: 2 }}>
                            {r.detail}
                          </div>
                        )}
                      </td>
                      <td className="col-num">{r.year || '—'}</td>
                      <td>
                        <span className={`status-badge ${st.cls}`}>{st.label}</span>
                      </td>
                      <td style={{ whiteSpace: 'nowrap', fontSize: '0.8rem' }}>
                        {r.source_url ? (
                          <a href={r.source_url} target="_blank" rel="noopener noreferrer">
                            Open
                          </a>
                        ) : r.doi ? (
                          <a
                            href={`https://doi.org/${encodeURIComponent(r.doi)}`}
                            target="_blank"
                            rel="noopener noreferrer"
                          >
                            DOI
                          </a>
                        ) : (
                          '—'
                        )}
                      </td>
                      <td className="col-action">
                        {needsUpload ? (
                          <button
                            type="button"
                            className="btn btn-secondary btn-sm"
                            disabled={uploadingRefKey === key}
                            onClick={() => triggerRefPdfUpload(r)}
                          >
                            {uploadingRefKey === key ? 'Uploading…' : 'Upload PDF'}
                          </button>
                        ) : (
                          <span style={{ fontSize: '0.78rem', color: 'var(--text-secondary)' }}>
                            In corpus
                          </span>
                        )}
                      </td>
                    </tr>
                  );
                })}
              </tbody>
            </table>
          </div>
        </section>
      ) : (
        /* 70 / 30 Document Review Layout */
        <div className="report-workspace">
          {/* Left Section (~70%): Document Reader + Separate Semantic Passage Review */}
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

                {hasCitationInfo && report.passages.length > 0 && (
                  <div className="filter-group" role="group" aria-label="Filter by citation status">
                    <button
                      type="button"
                      className={`filter-btn ${citationFilter === 'all' ? 'active' : ''}`}
                      onClick={() => setCitationFilter('all')}
                    >
                      All citations
                    </button>
                    <button
                      type="button"
                      className={`filter-btn ${citationFilter === 'uncited' ? 'active' : ''}`}
                      onClick={() => setCitationFilter('uncited')}
                    >
                      Uncited ({uncitedCount})
                    </button>
                    <button
                      type="button"
                      className={`filter-btn ${citationFilter === 'cited' ? 'active' : ''}`}
                      onClick={() => setCitationFilter('cited')}
                    >
                      Cited ({citedCount})
                    </button>
                  </div>
                )}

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
                        style={{ backgroundColor: color.bg }}
                        title={`${seg.primary.paper_title} (${
                          isModified ? 'Modified passage' : 'Exact match'
                        }${
                          seg.primary.citation_status === 'cited' ? ', Cited' : ''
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

            {/* Separate Semantic Passage Review Section */}
            {semMatches.length > 0 && (
              <section
                className="panel"
                style={{ marginTop: 20 }}
                aria-label="Semantic passage review"
                data-testid="semantic-review-section"
              >
                <div className="section-header">
                  <div>
                    <h2 className="section-heading">
                      Semantic passage review ({semMatches.length}{' '}
                      {semMatches.length === 1 ? 'passage' : 'passages'})
                    </h2>
                    <p className="analytics-sub">
                      Reported separately from textual similarity. Highlights paraphrased or
                      semantically close passages for human academic review.
                    </p>
                  </div>
                  {semReview?.embedding_backend && (
                    <span className="status-badge">{semReview.embedding_backend}</span>
                  )}
                </div>

                <div className="semantic-list">
                  {semMatches.map((sm) => (
                    <div key={sm.semantic_id} className="semantic-card">
                      <div className="semantic-card-head">
                        <div>
                          <div style={{ fontWeight: 600, fontSize: '0.88rem' }}>
                            {sm.paper_title}
                          </div>
                          <div style={{ fontSize: '0.78rem', color: 'var(--text-secondary)' }}>
                            {(sm.authors || []).slice(0, 3).join(', ') || 'Unknown authors'}
                            {sm.year ? ` (${sm.year})` : ''}
                            {sm.doi ? ` · DOI: ${sm.doi}` : ''}
                            {sm.source_url && (
                              <>
                                {' · '}
                                <a href={sm.source_url} target="_blank" rel="noopener noreferrer">
                                  Source
                                </a>
                              </>
                            )}
                          </div>
                        </div>
                        <div style={{ display: 'flex', gap: 6, alignItems: 'center', flexWrap: 'wrap' }}>
                          <span
                            className={`status-badge ${
                              sm.category === 'paraphrase_candidate' ? 'busy' : 'available'
                            }`}
                          >
                            {sm.category === 'paraphrase_candidate'
                              ? 'Paraphrase candidate'
                              : 'Semantically related'}
                          </span>
                          <span className="status-badge">
                            Cosine {Number(sm.cosine_similarity || 0).toFixed(2)}
                          </span>
                          {sm.citation_status && (
                            <span
                              className={`citation-badge ${
                                sm.citation_status === 'cited' ? 'cited' : 'uncited'
                              }`}
                            >
                              {sm.citation_status === 'cited'
                                ? `Cited${sm.citation_marker ? ` (${sm.citation_marker})` : ''}`
                                : 'Uncited'}
                            </span>
                          )}
                        </div>
                      </div>

                      <div className="excerpt-compare-grid" style={{ marginTop: 10 }}>
                        <div>
                          <div className="excerpt-label">
                            <span>Submitted passage</span>
                            <span>p. {sm.query_page_start || 1}</span>
                          </div>
                          <div className="excerpt-box">{sm.query_excerpt}</div>
                        </div>
                        <div>
                          <div className="excerpt-label">
                            <span>Reference passage</span>
                            <span>p. {sm.source_page_start || 1}</span>
                          </div>
                          <div className="excerpt-box">{sm.source_excerpt}</div>
                        </div>
                      </div>
                    </div>
                  ))}
                </div>
              </section>
            )}
          </div>

          {/* Right Section (~30%): Summary, Inspector, Ranked Sources */}
          <aside className="report-sidebar" aria-label="Similarity summary and sources">
            {/* Compact Summary Block */}
            <div className="summary-box">
              <div className="summary-score-row">
                <span className="summary-score-label">Textual similarity</span>
                <span
                  className="summary-score-value"
                  data-testid="overall-similarity-value"
                >
                  {summary.overall_similarity_percent.toFixed(2)}%
                </span>
              </div>

              <dl className="summary-metrics">
                <dt>Exact / modified</dt>
                <dd>
                  {summary.exact_similarity_percent.toFixed(1)}% / +
                  {summary.additional_approx_similarity_percent.toFixed(1)}%
                </dd>

                {semReview && (
                  <>
                    <dt>Semantic review (separate)</dt>
                    <dd data-testid="semantic-similarity-value">
                      {Number(semReview.semantic_similarity_percent || 0).toFixed(1)}% (
                      {semReview.semantic_match_count ?? 0})
                    </dd>
                  </>
                )}

                <dt>Matched words</dt>
                <dd>{summary.unique_total_matched_tokens.toLocaleString()}</dd>

                <dt>Eligible words</dt>
                <dd>{summary.eligible_query_tokens.toLocaleString()}</dd>

                <dt>Matching sources</dt>
                <dd>{summary.matching_sources_count}</dd>

                {refsCov && refsCov.total > 0 && (
                  <>
                    <dt>References full text</dt>
                    <dd>
                      {refsCov.accessible} / {refsCov.total}
                    </dd>
                  </>
                )}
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
                  No matching lexical passages of at least {metrics.min_passage_length} words were
                  found across the compared full-text sources.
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
              Textual similarity is computed from the union of verified matched eligible words
              (preventing double counting) across actually retrieved full-text sources. Semantic
              relatedness is reported separately for human review and does not by itself establish
              plagiarism.
            </div>
          </aside>
        </div>
      )}
    </div>
  );
}
