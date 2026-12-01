import React, { useMemo, useRef, useState } from 'react';
import { analyzeSubmission } from '../services/api';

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
  const [excludeBibliography, setExcludeBibliography] = useState(false);
  const [excludeQuotes, setExcludeQuotes] = useState(false);

  const [loading, setLoading] = useState(false);
  const [error, setError] = useState('');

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
    formData.append('exclude_bibliography', String(excludeBibliography));
    formData.append('exclude_quotes', String(excludeQuotes));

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

      {stats && stats.total_papers === 0 && (
        <div className="notice" role="status">
          The reference repository is currently empty. Add papers in the{' '}
          <button
            type="button"
            className="link-btn"
            onClick={() => onNavigate('repository')}
          >
            Repository
          </button>{' '}
          before running a similarity check.
        </div>
      )}

      {/* Main Document Submission Form */}
      <section className="panel" aria-label="Check a document">
        <div className="tab-bar" role="tablist">
          <button
            type="button"
            role="tab"
            aria-selected={mode === 'paste'}
            className={`tab-btn ${mode === 'paste' ? 'active' : ''}`}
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
                      onClick={() => fileInputRef.current?.click()}
                    >
                      Change file
                    </button>
                    <button
                      type="button"
                      className="btn-danger-text"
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
                      <div>
                        <label className="form-label" htmlFor="param-minlen">
                          Minimum passage words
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
                    </div>
                  )}
                </div>
              </div>
            )}
          </div>

          <div style={{ display: 'flex', alignItems: 'center', justifyContent: 'space-between', gap: 12 }}>
            <button type="submit" className="btn btn-primary" disabled={loading}>
              {loading ? 'Checking similarity…' : 'Check similarity'}
            </button>
          </div>
        </form>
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
