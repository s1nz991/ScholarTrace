import React, { useEffect, useMemo, useRef, useState } from 'react';
import {
  cancelAnalysisJob,
  fetchAnalysisJob,
  startUnifiedAnalysis,
} from '../services/api';

const UNIFIED_STAGES = [
  { id: 'processing_document', label: 'Processing document' },
  { id: 'extracting_references', label: 'Resolving references' },
  { id: 'searching_databases', label: 'Searching academic databases' },
  { id: 'retrieving_papers', label: 'Retrieving open-access full text' },
  { id: 'comparing_documents', label: 'Comparing sources & semantics' },
  { id: 'generating_report', label: 'Generating consolidated report' },
];

function formatShortDate(isoString) {
  if (!isoString) return '—';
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

export default function DashboardPage({
  stats,
  recentReports = [],
  onReportReady,
  onOpenReport,
  onNavigate,
}) {
  const [inputMode, setInputMode] = useState('paste'); // 'paste' | 'upload'
  const [title, setTitle] = useState('');
  const [pastedText, setPastedText] = useState('');
  const [selectedFile, setSelectedFile] = useState(null);
  const fileInputRef = useRef(null);

  const [showSettings, setShowSettings] = useState(false);
  const [showAdvanced, setShowAdvanced] = useState(false);

  // Unified detection defaults
  const [excludeBibliography, setExcludeBibliography] = useState(true);
  const [excludeQuotes, setExcludeQuotes] = useState(false);
  const [excludeInsignificantMatches, setExcludeInsignificantMatches] = useState(true);
  const [enableLcs, setEnableLcs] = useState(true);
  const [enableSemantic, setEnableSemantic] = useState(true);
  const [enableOnlineDiscovery, setEnableOnlineDiscovery] = useState(true);
  const [minPassageLength, setMinPassageLength] = useState(8);

  // Advanced settings
  const [k, setK] = useState(5);
  const [w, setW] = useState(4);
  const [maxRefDownloads, setMaxRefDownloads] = useState(18);
  const [maxOnlineDownloads, setMaxOnlineDownloads] = useState(8);
  const [timeoutSec, setTimeoutSec] = useState(120);

  const [loading, setLoading] = useState(false);
  const [jobState, setJobState] = useState(null);
  const [cancelling, setCancelling] = useState(false);
  const [error, setError] = useState('');
  const pollTimerRef = useRef(null);

  useEffect(() => {
    return () => {
      if (pollTimerRef.current) clearInterval(pollTimerRef.current);
    };
  }, []);

  const wordCount = useMemo(() => {
    const trimmed = pastedText.trim();
    if (!trimmed) return 0;
    return trimmed.split(/\s+/).length;
  }, [pastedText]);

  const fiveRecentReports = useMemo(() => recentReports.slice(0, 5), [recentReports]);

  function handleRemoveFile() {
    setSelectedFile(null);
    setError('');
    if (fileInputRef.current) {
      fileInputRef.current.value = '';
    }
  }

  function stopPolling() {
    if (pollTimerRef.current) {
      clearInterval(pollTimerRef.current);
      pollTimerRef.current = null;
    }
  }

  async function handleCancelAnalysis() {
    if (!jobState?.job_id) return;
    setCancelling(true);
    try {
      await cancelAnalysisJob(jobState.job_id);
    } catch {
      // Polling will reflect final state
    }
  }

  async function handleAnalyze(e) {
    e.preventDefault();
    setError('');

    const formData = new FormData();
    if (inputMode === 'upload') {
      if (!selectedFile) {
        setError('Please select a PDF, DOCX, or TXT document to analyze.');
        return;
      }
      formData.append('file', selectedFile);
      if (title.trim()) {
        formData.append('title', title.trim());
      }
    } else {
      if (!pastedText.trim()) {
        setError('Please paste document text to analyze.');
        return;
      }
      formData.append('text', pastedText);
      formData.append('title', title.trim() || 'Untitled document');
    }

    formData.append('k', String(k));
    formData.append('w', String(w));
    formData.append('min_passage_length', String(minPassageLength));
    formData.append('enable_lcs', String(enableLcs));
    formData.append('enable_semantic', String(enableSemantic));
    formData.append('enable_online_discovery', String(enableOnlineDiscovery));
    formData.append('exclude_insignificant_matches', String(excludeInsignificantMatches));
    formData.append('exclude_bibliography', String(excludeBibliography));
    formData.append('exclude_quotes', String(excludeQuotes));
    formData.append('max_ref_downloads', String(maxRefDownloads));
    formData.append('max_downloads', String(maxOnlineDownloads));
    formData.append('timeout_sec', String(timeoutSec));

    setLoading(true);
    setCancelling(false);
    try {
      const started = await startUnifiedAnalysis(formData);
      setJobState(started);
      stopPolling();
      pollTimerRef.current = setInterval(async () => {
        try {
          const snap = await fetchAnalysisJob(started.job_id);
          setJobState(snap);
          if (snap.status === 'completed' && snap.report) {
            stopPolling();
            setLoading(false);
            setCancelling(false);
            setJobState(null);
            onReportReady(snap.report);
          } else if (
            snap.status === 'cancelled' ||
            snap.status === 'failed' ||
            snap.status === 'timed_out'
          ) {
            stopPolling();
            setLoading(false);
            setCancelling(false);
            setError(
              snap.status === 'cancelled'
                ? 'Document analysis was cancelled.'
                : snap.error || 'Document analysis failed.'
            );
          }
        } catch (pollErr) {
          stopPolling();
          setLoading(false);
          setCancelling(false);
          setError(pollErr.message || 'Lost connection while tracking analysis progress.');
        }
      }, 700);
    } catch (err) {
      setLoading(false);
      setJobState(null);
      setError(err.message || 'Could not start document analysis.');
    }
  }

  const activeStageIndex = useMemo(() => {
    if (!jobState?.stage) return -1;
    if (jobState.stage === 'completed') return UNIFIED_STAGES.length;
    if (jobState.stage === 'indexing_full_text') {
      return UNIFIED_STAGES.findIndex((s) => s.id === 'retrieving_papers');
    }
    return UNIFIED_STAGES.findIndex((s) => s.id === jobState.stage);
  }, [jobState]);

  return (
    <div className="page-narrow">
      <div className="page-header">
        <div>
          <h1 className="page-title">Analyze Document</h1>
          <p className="page-subtitle">
            Searches your local repository ({stats ? stats.total_papers.toLocaleString() : '—'} indexed
            papers), resolves cited references, discovers accessible open-access sources, and generates
            one consolidated similarity report.
          </p>
        </div>
      </div>

      {/* Main Unified Document Submission Form */}
      <section className="panel" aria-label="Analyze Document">
        <div className="tab-bar" role="tablist">
          <button
            type="button"
            role="tab"
            aria-selected={inputMode === 'paste'}
            className={`tab-btn ${inputMode === 'paste' ? 'active' : ''}`}
            disabled={loading}
            onClick={() => {
              setInputMode('paste');
              setError('');
            }}
          >
            Paste text
          </button>
          <button
            type="button"
            role="tab"
            aria-selected={inputMode === 'upload'}
            className={`tab-btn ${inputMode === 'upload' ? 'active' : ''}`}
            disabled={loading}
            onClick={() => {
              setInputMode('upload');
              setError('');
            }}
          >
            Upload document
          </button>
        </div>

        {error && (
          <div className="notice notice-error" role="alert">
            {error}
          </div>
        )}

        <form onSubmit={handleAnalyze}>
          <div className="form-group">
            <label className="form-label" htmlFor="submission-title">
              Document title (optional)
            </label>
            <input
              id="submission-title"
              className="input"
              type="text"
              value={title}
              onChange={(e) => setTitle(e.target.value)}
              placeholder="Untitled document"
              disabled={loading}
            />
          </div>

          {inputMode === 'paste' ? (
            <div className="form-group">
              <div className="form-label-row">
                <label className="form-label" htmlFor="submission-text">
                  Document text
                </label>
                <span className="word-count" data-testid="live-word-count">
                  {wordCount.toLocaleString()} {wordCount === 1 ? 'word' : 'words'}
                </span>
              </div>
              <textarea
                id="submission-text"
                className="textarea"
                value={pastedText}
                onChange={(e) => setPastedText(e.target.value)}
                placeholder="Paste research paper text, sections, or excerpts here..."
                disabled={loading}
              />
            </div>
          ) : (
            <div className="form-group">
              <label className="form-label" htmlFor="submission-file">
                Document file (.pdf, .docx, .txt — max 25 MB)
              </label>
              <input
                ref={fileInputRef}
                id="submission-file"
                type="file"
                accept=".pdf,.docx,.txt"
                style={{ display: 'none' }}
                disabled={loading}
                onChange={(e) => {
                  const f = e.target.files?.[0] || null;
                  setSelectedFile(f);
                  setError('');
                }}
              />

              {selectedFile ? (
                <div className="file-selected-row">
                  <div>
                    <div className="file-selected-name">{selectedFile.name}</div>
                    <div className="file-selected-meta">
                      {(selectedFile.size / 1024).toFixed(1)} KB
                    </div>
                  </div>
                  <div style={{ display: 'flex', gap: 8, flexShrink: 0 }}>
                    <button
                      type="button"
                      className="btn btn-secondary btn-sm"
                      disabled={loading}
                      onClick={() => fileInputRef.current?.click()}
                    >
                      Change file
                    </button>
                    <button
                      type="button"
                      className="btn-danger-text"
                      disabled={loading}
                      onClick={handleRemoveFile}
                    >
                      Remove
                    </button>
                  </div>
                </div>
              ) : (
                <label htmlFor="submission-file" className="file-dropzone">
                  <div style={{ fontWeight: 600, color: 'var(--text)' }}>
                    Choose a PDF, DOCX, or TXT file
                  </div>
                  <div style={{ fontSize: '0.82rem', color: 'var(--text-secondary)', marginTop: 4 }}>
                    Extracts text, page boundaries, and bibliography entries automatically.
                  </div>
                </label>
              )}
            </div>
          )}

          {/* Collapsed Analysis Settings */}
          <div className="settings-section">
            <button
              type="button"
              className="settings-toggle"
              aria-expanded={showSettings}
              onClick={() => setShowSettings((prev) => !prev)}
            >
              <span>{showSettings ? '▾' : '▸'}</span>
              <span>Analysis settings</span>
            </button>

            {showSettings && (
              <div className="settings-body">
                <div className="checkbox-stack">
                  <label className="checkbox-label">
                    <input
                      type="checkbox"
                      checked={excludeBibliography}
                      onChange={(e) => setExcludeBibliography(e.target.checked)}
                    />
                    Exclude bibliography section (preserves appendix)
                  </label>
                  <label className="checkbox-label">
                    <input
                      type="checkbox"
                      checked={enableLcs}
                      onChange={(e) => setEnableLcs(e.target.checked)}
                    />
                    Detect modified passages
                  </label>
                  <label className="checkbox-label">
                    <input
                      type="checkbox"
                      checked={enableSemantic}
                      onChange={(e) => setEnableSemantic(e.target.checked)}
                    />
                    Semantic paraphrase review (separate metric)
                  </label>
                  <label className="checkbox-label">
                    <input
                      type="checkbox"
                      checked={excludeInsignificantMatches}
                      onChange={(e) => setExcludeInsignificantMatches(e.target.checked)}
                    />
                    Exclude insignificant matches (stop words &amp; common academic phrases)
                  </label>
                  <label className="checkbox-label">
                    <input
                      type="checkbox"
                      checked={excludeQuotes}
                      onChange={(e) => setExcludeQuotes(e.target.checked)}
                    />
                    Exclude quoted text
                  </label>
                </div>

                <div style={{ marginTop: 12, maxWidth: 260 }}>
                  <label className="form-label" htmlFor="param-minlen">
                    Minimum matching passage length (words)
                  </label>
                  <input
                    id="param-minlen"
                    type="number"
                    min={3}
                    max={50}
                    className="input"
                    value={minPassageLength}
                    onChange={(e) => setMinPassageLength(Number(e.target.value))}
                  />
                </div>

                <div className="advanced-subsection">
                  <button
                    type="button"
                    className="settings-toggle"
                    aria-expanded={showAdvanced}
                    onClick={() => setShowAdvanced((prev) => !prev)}
                  >
                    <span>{showAdvanced ? '▾' : '▸'}</span>
                    <span>Advanced settings</span>
                  </button>

                  {showAdvanced && (
                    <div style={{ marginTop: 12 }}>
                      <div className="checkbox-stack" style={{ marginBottom: 12 }}>
                        <label className="checkbox-label">
                          <input
                            type="checkbox"
                            checked={enableOnlineDiscovery}
                            onChange={(e) => setEnableOnlineDiscovery(e.target.checked)}
                          />
                          Search external academic databases (OpenAlex, Crossref, arXiv, Europe PMC,
                          Semantic Scholar, CORE, Unpaywall)
                        </label>
                      </div>

                      <div className="form-grid-3">
                        <div>
                          <label className="form-label" htmlFor="param-ref-dl">
                            Max reference downloads
                          </label>
                          <input
                            id="param-ref-dl"
                            type="number"
                            min={0}
                            max={40}
                            className="input"
                            value={maxRefDownloads}
                            onChange={(e) => setMaxRefDownloads(Number(e.target.value))}
                          />
                        </div>
                        <div>
                          <label className="form-label" htmlFor="param-online-dl">
                            Max uncited OA downloads
                          </label>
                          <input
                            id="param-online-dl"
                            type="number"
                            min={0}
                            max={20}
                            className="input"
                            value={maxOnlineDownloads}
                            onChange={(e) => setMaxOnlineDownloads(Number(e.target.value))}
                          />
                        </div>
                        <div>
                          <label className="form-label" htmlFor="param-timeout">
                            Time budget (seconds)
                          </label>
                          <input
                            id="param-timeout"
                            type="number"
                            min={15}
                            max={300}
                            className="input"
                            value={timeoutSec}
                            onChange={(e) => setTimeoutSec(Number(e.target.value))}
                          />
                        </div>
                      </div>

                      <div className="form-grid-3" style={{ marginTop: 12 }}>
                        <div>
                          <label className="form-label" htmlFor="param-k">
                            k-gram size (k)
                          </label>
                          <input
                            id="param-k"
                            type="number"
                            min={2}
                            max={12}
                            className="input"
                            value={k}
                            onChange={(e) => setK(Number(e.target.value))}
                          />
                        </div>
                        <div>
                          <label className="form-label" htmlFor="param-w">
                            Winnowing window (w)
                          </label>
                          <input
                            id="param-w"
                            type="number"
                            min={1}
                            max={12}
                            className="input"
                            value={w}
                            onChange={(e) => setW(Number(e.target.value))}
                          />
                        </div>
                      </div>
                    </div>
                  )}
                </div>
              </div>
            )}
          </div>

          <div style={{ display: 'flex', alignItems: 'center', justifyContent: 'space-between', gap: 12, flexWrap: 'wrap' }}>
            <button type="submit" className="btn btn-primary" disabled={loading}>
              {loading ? 'Analyzing document…' : 'Analyze Document'}
            </button>
            <span style={{ fontSize: '0.8rem', color: 'var(--text-secondary)' }}>
              Compares local repository, cited references, and accessible open-access literature in one run.
            </span>
          </div>
        </form>

        {/* Live Unified Pipeline Progress & Cancellation Panel */}
        {jobState && loading && (
          <div className="progress-panel" role="status" aria-live="polite" data-testid="unified-progress-panel">
            <div style={{ display: 'flex', justifyContent: 'space-between', alignItems: 'center', gap: 12 }}>
              <div>
                <strong>{jobState.stage_label || 'Analyzing document'}</strong>{' '}
                <span style={{ color: 'var(--text-secondary)', fontSize: '0.82rem' }}>
                  ({jobState.progress_percent ?? 0}% ·{' '}
                  {((jobState.elapsed_ms || 0) / 1000).toFixed(1)}s)
                </span>
              </div>
              <button
                type="button"
                className="btn-danger-text"
                disabled={cancelling}
                onClick={handleCancelAnalysis}
              >
                {cancelling ? 'Cancelling…' : 'Cancel analysis'}
              </button>
            </div>

            <div style={{ fontSize: '0.83rem', color: 'var(--text-secondary)', marginTop: 4 }}>
              {jobState.stage_detail}
            </div>

            <div className="stage-list">
              {UNIFIED_STAGES.map((st, idx) => {
                const cls =
                  idx < activeStageIndex ? 'done' : idx === activeStageIndex ? 'active' : '';
                return (
                  <div key={st.id} className={`stage-item ${cls}`}>
                    {idx < activeStageIndex ? '✓ ' : idx === activeStageIndex ? '▸ ' : ''}
                    {st.label}
                  </div>
                );
              })}
            </div>

            {jobState.coverage && (
              <div className="coverage-metrics">
                {jobState.coverage.references_total > 0 && (
                  <span>
                    References full text:{' '}
                    <strong>
                      {jobState.coverage.references_accessible ?? 0} / {jobState.coverage.references_total}
                    </strong>
                  </span>
                )}
                <span>
                  Online candidates:{' '}
                  <strong>{jobState.coverage.unique_candidates ?? 0}</strong>
                </span>
                <span>
                  Retrieved: <strong>{jobState.coverage.papers_retrieved ?? 0}</strong>
                </span>
                <span>
                  Newly indexed: <strong>{jobState.coverage.papers_newly_indexed ?? 0}</strong>
                </span>
                <span>
                  Paywalled / unavailable:{' '}
                  <strong>{jobState.coverage.papers_inaccessible_or_failed ?? 0}</strong>
                </span>
              </div>
            )}
          </div>
        )}
      </section>

      {/* Five Most Recent Reports Below Submission Form */}
      <section style={{ marginTop: 28 }} aria-label="Recent reports">
        <div className="section-header">
          <h2 className="section-heading">Recent reports</h2>
          {recentReports.length > 0 && (
            <button
              type="button"
              className="link-btn"
              onClick={() => onNavigate('history')}
            >
              View all history
            </button>
          )}
        </div>

        {fiveRecentReports.length === 0 ? (
          <div className="panel-tight">
            <p style={{ margin: 0, color: 'var(--text-secondary)', fontSize: '0.88rem' }}>
              No reports yet. Submit a document above to generate a similarity report.
            </p>
          </div>
        ) : (
          <div className="table-wrap">
            <table className="data-table">
              <thead>
                <tr>
                  <th>Document title</th>
                  <th>Submission date</th>
                  <th className="col-num">Similarity</th>
                  <th className="col-num">Sources</th>
                  <th className="col-action" />
                </tr>
              </thead>
              <tbody>
                {fiveRecentReports.map((rep) => (
                  <tr key={rep.id}>
                    <td style={{ fontWeight: 500 }}>{rep.submission_title}</td>
                    <td style={{ color: 'var(--text-secondary)', whiteSpace: 'nowrap' }}>
                      {formatShortDate(rep.created_at)}
                    </td>
                    <td className="col-num" style={{ fontWeight: 600 }}>
                      {Number(rep.overall_similarity || 0).toFixed(1)}%
                    </td>
                    <td className="col-num">{rep.source_count ?? 0}</td>
                    <td className="col-action">
                      <button
                        type="button"
                        className="btn btn-secondary btn-sm"
                        onClick={() => onOpenReport(rep.id)}
                      >
                        Open
                      </button>
                    </td>
                  </tr>
                ))}
              </tbody>
            </table>
          </div>
        )}
      </section>
    </div>
  );
}
