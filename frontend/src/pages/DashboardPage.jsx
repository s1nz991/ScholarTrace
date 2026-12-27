import React, { useEffect, useMemo, useRef, useState } from 'react';
import {
  analyzeSubmission,
  cancelOnlineAnalysisJob,
  fetchOnlineAnalysisJob,
  startOnlineAnalysis,
} from '../services/api';

const ONLINE_STAGES = [
  { id: 'processing_document', label: 'Processing document' },
  { id: 'searching_databases', label: 'Searching academic databases' },
  { id: 'retrieving_papers', label: 'Retrieving candidate papers' },
  { id: 'indexing_full_text', label: 'Indexing available full text' },
  { id: 'comparing_documents', label: 'Comparing documents' },
  { id: 'generating_report', label: 'Generating report' },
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
  const [mode, setMode] = useState('paste'); // 'paste' | 'upload'
  const [analysisMode, setAnalysisMode] = useState('local'); // 'local' | 'online_assisted'
  const [consentExternal, setConsentExternal] = useState(false);

  const [title, setTitle] = useState('');
  const [pastedText, setPastedText] = useState('');
  const [selectedFile, setSelectedFile] = useState(null);
  const fileInputRef = useRef(null);

  const [showSettings, setShowSettings] = useState(false);
  const [showAdvanced, setShowAdvanced] = useState(false);
  const [k, setK] = useState(5);
  const [w, setW] = useState(4);
  const [minPassageLength, setMinPassageLength] = useState(8);
  const [enableLcs, setEnableLcs] = useState(true);
  const [excludeInsignificantMatches, setExcludeInsignificantMatches] = useState(true);
  const [excludeBibliography, setExcludeBibliography] = useState(true);
  const [excludeQuotes, setExcludeQuotes] = useState(false);

  // Conservative online analysis limits
  const [maxQueries, setMaxQueries] = useState(6);
  const [maxDownloads, setMaxDownloads] = useState(12);
  const [timeoutSec, setTimeoutSec] = useState(120);

  const [loading, setLoading] = useState(false);
  const [onlineJob, setOnlineJob] = useState(null);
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

  async function handleCancelOnline() {
    if (!onlineJob?.job_id) return;
    setCancelling(true);
    try {
      await cancelOnlineAnalysisJob(onlineJob.job_id);
    } catch {
      // Polling will reflect final state
    }
  }

  async function handleAnalyze(e) {
    e.preventDefault();
    setError('');

    const formData = new FormData();
    if (mode === 'upload') {
      if (!selectedFile) {
        setError('Please select a PDF, DOCX, or TXT document to check.');
        return;
      }
      formData.append('file', selectedFile);
      if (title.trim()) {
        formData.append('title', title.trim());
      }
    } else {
      if (!pastedText.trim()) {
        setError('Please paste document text to check.');
        return;
      }
      formData.append('text', pastedText);
      formData.append('title', title.trim() || 'Untitled document');
    }

    formData.append('k', String(k));
    formData.append('w', String(w));
    formData.append('min_passage_length', String(minPassageLength));
    formData.append('enable_lcs', String(enableLcs));
    formData.append('exclude_insignificant_matches', String(excludeInsignificantMatches));
    formData.append('exclude_bibliography', String(excludeBibliography));
    formData.append('exclude_quotes', String(excludeQuotes));

    if (analysisMode === 'online_assisted') {
      if (!consentExternal) {
        setError(
          'Please confirm consent before sending extracted keywords, distinctive phrases and citation DOI identifiers to external academic search providers.'
        );
        return;
      }
      formData.append('consent_external_search', 'true');
      formData.append('max_queries', String(maxQueries));
      formData.append('max_downloads', String(maxDownloads));
      formData.append('timeout_sec', String(timeoutSec));

      setLoading(true);
      setCancelling(false);
      try {
        const started = await startOnlineAnalysis(formData);
        setOnlineJob(started);
        stopPolling();
        pollTimerRef.current = setInterval(async () => {
          try {
            const snap = await fetchOnlineAnalysisJob(started.job_id);
            setOnlineJob(snap);
            if (snap.status === 'completed' && snap.report) {
              stopPolling();
              setLoading(false);
              setCancelling(false);
              setOnlineJob(null);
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
                  ? 'Online-assisted analysis was cancelled.'
                  : snap.error || 'Online-assisted analysis failed.'
              );
            }
          } catch (pollErr) {
            stopPolling();
            setLoading(false);
            setCancelling(false);
            setError(pollErr.message || 'Lost connection while tracking online analysis progress.');
          }
        }, 700);
      } catch (err) {
        setLoading(false);
        setOnlineJob(null);
        setError(err.message || 'Could not start online-assisted analysis.');
      }
      return;
    }

    setLoading(true);
    try {
      const report = await analyzeSubmission(formData);
      onReportReady(report);
    } catch (err) {
      setError(err.message || 'Similarity check failed.');
    } finally {
      setLoading(false);
    }
  }

  const activeStageIndex = useMemo(() => {
    if (!onlineJob?.stage) return -1;
    if (onlineJob.stage === 'completed') return ONLINE_STAGES.length;
    return ONLINE_STAGES.findIndex((s) => s.id === onlineJob.stage);
  }, [onlineJob]);

  return (
    <div className="page-narrow">
      <div className="page-header">
        <div>
          <h1 className="page-title">Check a document</h1>
          <p className="page-subtitle">
            Compare your document against the indexed academic repository.
          </p>
        </div>
      </div>

      {stats && stats.total_papers === 0 && analysisMode === 'local' && (
        <div className="notice" role="status">
          The reference repository is currently empty. Add papers in the{' '}
          <button
            type="button"
            className="link-btn"
            onClick={() => onNavigate('repository')}
          >
            Repository
          </button>{' '}
          or switch to <strong>Online-assisted analysis</strong> below.
        </div>
      )}

      {/* Main Document Submission Form */}
      <section className="panel" aria-label="Check a document">
        {/* Analysis Mode Selector: Local vs Online-assisted */}
        <div className="form-group">
          <span className="form-label">Analysis mode</span>
          <div className="mode-selector" role="radiogroup" aria-label="Analysis mode">
            <button
              type="button"
              role="radio"
              aria-checked={analysisMode === 'local'}
              className={`mode-card ${analysisMode === 'local' ? 'active' : ''}`}
              disabled={loading}
              onClick={() => {
                setAnalysisMode('local');
                setError('');
              }}
            >
              <div className="mode-card-title">Local analysis</div>
              <div className="mode-card-desc">
                Fast offline comparison against locally indexed repository papers (
                {stats ? stats.total_papers : '—'} papers).
              </div>
            </button>
            <button
              type="button"
              role="radio"
              aria-checked={analysisMode === 'online_assisted'}
              className={`mode-card ${analysisMode === 'online_assisted' ? 'active' : ''}`}
              disabled={loading}
              onClick={() => {
                setAnalysisMode('online_assisted');
                setError('');
              }}
            >
              <div className="mode-card-title">Online-assisted analysis</div>
              <div className="mode-card-desc">
                Searches OpenAlex and other academic catalogs using short phrases and citation DOIs, retrieves open-access
                full text, indexes, and compares.
              </div>
            </button>
          </div>
        </div>

        <div className="tab-bar" role="tablist">
          <button
            type="button"
            role="tab"
            aria-selected={mode === 'paste'}
            className={`tab-btn ${mode === 'paste' ? 'active' : ''}`}
            disabled={loading}
            onClick={() => {
              setMode('paste');
              setError('');
            }}
          >
            Paste text
          </button>
          <button
            type="button"
            role="tab"
            aria-selected={mode === 'upload'}
            className={`tab-btn ${mode === 'upload' ? 'active' : ''}`}
            disabled={loading}
            onClick={() => {
              setMode('upload');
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

          {mode === 'paste' ? (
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
                placeholder="Paste manuscript text, sections, or excerpts here..."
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
                    Multi-page PDF files preserve page numbers for passage review.
                  </div>
                </label>
              )}
            </div>
          )}

          {/* Privacy Consent Box for Online-Assisted Mode */}
          {analysisMode === 'online_assisted' && (
            <div className="consent-box" data-testid="online-consent-box">
              <label className="checkbox-label" style={{ alignItems: 'flex-start' }}>
                <input
                  type="checkbox"
                  checked={consentExternal}
                  disabled={loading}
                  onChange={(e) => setConsentExternal(e.target.checked)}
                  style={{ marginTop: 3 }}
                />
                <span>
                  <strong>External search consent:</strong> I consent to sending short extracted
                  keywords, distinctive phrases and citation DOI identifiers (never the full submitted document) to external
                  academic search APIs (OpenAlex, Europe PMC, arXiv, Crossref) to locate legally accessible
                  open-access full-text papers.
                </span>
              </label>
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
                      checked={enableLcs}
                      onChange={(e) => setEnableLcs(e.target.checked)}
                    />
                    Detect modified passages
                  </label>
                  <label className="checkbox-label">
                    <input
                      type="checkbox"
                      checked={excludeInsignificantMatches}
                      onChange={(e) => setExcludeInsignificantMatches(e.target.checked)}
                    />
                    Exclude insignificant matches (stop words &amp; short boilerplate)
                  </label>
                  <label className="checkbox-label">
                    <input
                      type="checkbox"
                      checked={excludeBibliography}
                      onChange={(e) => setExcludeBibliography(e.target.checked)}
                    />
                    Exclude bibliography section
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

                {analysisMode === 'online_assisted' && (
                  <div className="advanced-subsection">
                    <div className="form-grid-3">
                      <div>
                        <label className="form-label" htmlFor="online-max-queries">
                          Max search queries (1–8)
                        </label>
                        <input
                          id="online-max-queries"
                          type="number"
                          min={1}
                          max={8}
                          className="input"
                          value={maxQueries}
                          onChange={(e) => setMaxQueries(Number(e.target.value))}
                        />
                      </div>
                      <div>
                        <label className="form-label" htmlFor="online-max-downloads">
                          Max OA downloads (1–12)
                        </label>
                        <input
                          id="online-max-downloads"
                          type="number"
                          min={1}
                          max={12}
                          className="input"
                          value={maxDownloads}
                          onChange={(e) => setMaxDownloads(Number(e.target.value))}
                        />
                      </div>
                      <div>
                        <label className="form-label" htmlFor="online-timeout">
                          Time budget (seconds)
                        </label>
                        <input
                          id="online-timeout"
                          type="number"
                          min={10}
                          max={180}
                          className="input"
                          value={timeoutSec}
                          onChange={(e) => setTimeoutSec(Number(e.target.value))}
                        />
                      </div>
                    </div>
                  </div>
                )}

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
                  )}
                </div>
              </div>
            )}
          </div>

          <div style={{ display: 'flex', alignItems: 'center', justifyContent: 'space-between', gap: 12 }}>
            <button type="submit" className="btn btn-primary" disabled={loading}>
              {loading
                ? analysisMode === 'online_assisted'
                  ? 'Running online-assisted check…'
                  : 'Checking similarity…'
                : analysisMode === 'online_assisted'
                ? 'Run online-assisted check'
                : 'Check similarity'}
            </button>
          </div>
        </form>

        {/* Live 6-Stage Progress & Cancellation Panel for Online-Assisted Jobs */}
        {onlineJob && loading && (
          <div className="progress-panel" role="status" aria-live="polite" data-testid="online-progress-panel">
            <div style={{ display: 'flex', justifyContent: 'space-between', alignItems: 'center', gap: 12 }}>
              <div>
                <strong>{onlineJob.stage_label || 'Running analysis'}</strong>{' '}
                <span style={{ color: 'var(--text-secondary)', fontSize: '0.82rem' }}>
                  ({onlineJob.progress_percent ?? 0}% ·{' '}
                  {((onlineJob.elapsed_ms || 0) / 1000).toFixed(1)}s)
                </span>
              </div>
              <button
                type="button"
                className="btn-danger-text"
                disabled={cancelling}
                onClick={handleCancelOnline}
              >
                {cancelling ? 'Cancelling…' : 'Cancel analysis'}
              </button>
            </div>

            <div style={{ fontSize: '0.83rem', color: 'var(--text-secondary)', marginTop: 4 }}>
              {onlineJob.stage_detail}
            </div>

            <div className="stage-list">
              {ONLINE_STAGES.map((st, idx) => {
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

            {onlineJob.coverage && (
              <div className="coverage-metrics">
                <span>
                  Candidates discovered:{' '}
                  <strong>{onlineJob.coverage.candidates_discovered ?? 0}</strong>
                </span>
                <span>
                  Unique candidates: <strong>{onlineJob.coverage.unique_candidates ?? 0}</strong>
                </span>
                <span>
                  Retrieved: <strong>{onlineJob.coverage.papers_retrieved ?? 0}</strong>
                </span>
                <span>
                  Newly indexed: <strong>{onlineJob.coverage.papers_newly_indexed ?? 0}</strong>
                </span>
                <span>
                  Unavailable/failed:{' '}
                  <strong>{onlineJob.coverage.papers_inaccessible_or_failed ?? 0}</strong>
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
