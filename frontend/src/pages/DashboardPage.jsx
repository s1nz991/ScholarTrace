import React, { useState } from 'react';
import {
  AlertCircle,
  BookOpen,
  Clock,
  FileText,
  FileUp,
  Play,
  Sliders,
  Sparkles,
} from 'lucide-react';
import { analyzeSubmission } from '../services/api';

export default function DashboardPage({
  stats,
  recentReports,
  onReportReady,
  onOpenReport,
  onNavigate,
}) {
  const [mode, setMode] = useState('paste'); // 'paste' | 'upload'
  const [title, setTitle] = useState('');
  const [pastedText, setPastedText] = useState('');
  const [selectedFile, setSelectedFile] = useState(null);

  const [showAdvanced, setShowAdvanced] = useState(false);
  const [k, setK] = useState(5);
  const [w, setW] = useState(4);
  const [minPassageLength, setMinPassageLength] = useState(8);
  const [enableLcs, setEnableLcs] = useState(true);
  const [excludeBibliography, setExcludeBibliography] = useState(false);
  const [excludeQuotes, setExcludeQuotes] = useState(false);

  const [loading, setLoading] = useState(false);
  const [error, setError] = useState('');

  async function handleAnalyze(e) {
    e.preventDefault();
    setError('');

    const formData = new FormData();
    if (mode === 'upload') {
      if (!selectedFile) {
        setError('Please choose a PDF, DOCX, or TXT file to analyze.');
        return;
      }
      formData.append('file', selectedFile);
    } else {
      if (!pastedText.trim()) {
        setError('Please paste academic text to analyze.');
        return;
      }
      formData.append('text', pastedText);
    }

    if (title.trim()) formData.append('title', title.trim());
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
      setError(err.message || 'Analysis failed.');
    } finally {
      setLoading(false);
    }
  }

  return (
    <div>
      <div className="page-header">
        <div>
          <h1 className="page-title">Academic Similarity Detection Dashboard</h1>
          <p className="page-subtitle">
            Submit a research paper (PDF, DOCX, TXT) or paste academic prose to detect exact and
            lightly modified textual overlaps against the indexed reference repository.
          </p>
        </div>
        <div style={{ display: 'flex', gap: 10 }}>
          <button
            type="button"
            className="btn btn-secondary"
            onClick={() => onNavigate('repository')}
          >
            <BookOpen size={16} /> Manage Repository
          </button>
          <button
            type="button"
            className="btn btn-secondary"
            onClick={() => onNavigate('visualizer')}
          >
            <Sparkles size={16} /> DSA Visualizer
          </button>
        </div>
      </div>

      {/* Repository Summary Stats */}
      <div className="grid-4" style={{ marginBottom: 22 }}>
        <div className="stat-card">
          <div className="stat-label">Indexed Reference Papers</div>
          <div className="stat-value">{stats ? stats.total_papers : '—'}</div>
          <div className="stat-hint">
            {stats
              ? `${stats.real_academic_papers} arXiv · ${stats.uploaded_references} uploaded · ${stats.synthetic_demo_papers} synthetic`
              : 'Loading repository stats…'}
          </div>
        </div>
        <div className="stat-card">
          <div className="stat-label">Unique Fingerprints</div>
          <div className="stat-value">
            {stats ? stats.unique_fingerprints.toLocaleString() : '—'}
          </div>
          <div className="stat-hint">
            {stats
              ? `${stats.total_fingerprint_postings.toLocaleString()} hash-table postings`
              : 'Inverted index keys'}
          </div>
        </div>
        <div className="stat-card">
          <div className="stat-label">Indexed Word Tokens</div>
          <div className="stat-value">
            {stats ? stats.total_tokens_indexed.toLocaleString() : '—'}
          </div>
          <div className="stat-hint">Full-text normalized academic corpus</div>
        </div>
        <div className="stat-card">
          <div className="stat-label">Default DSA Parameters</div>
          <div className="stat-value">
            k={stats?.default_k ?? 5}, w={stats?.default_w ?? 4}
          </div>
          <div className="stat-hint">
            Min passage: {stats?.default_min_passage_length ?? 8} words (Rabin–Karp + Winnowing)
          </div>
        </div>
      </div>

      {stats && stats.total_papers === 0 && (
        <div className="alert alert-warning">
          <AlertCircle size={18} style={{ flexShrink: 0, marginTop: 2 }} />
          <div>
            <strong>Reference repository is currently empty.</strong> Upload reference papers or
            import open-access arXiv papers from the{' '}
            <button
              type="button"
              onClick={() => onNavigate('repository')}
              style={{
                background: 'none',
                border: 'none',
                color: 'var(--brand)',
                fontWeight: 700,
                cursor: 'pointer',
                padding: 0,
                textDecoration: 'underline',
              }}
            >
              Reference Repository
            </button>{' '}
            tab before analyzing submissions.
          </div>
        </div>
      )}

      <div className="grid-2" style={{ alignItems: 'start' }}>
        {/* Main Submission Form */}
        <div className="card">
          <div
            style={{
              display: 'flex',
              justifyContent: 'space-between',
              alignItems: 'center',
              flexWrap: 'wrap',
              gap: 10,
              marginBottom: 16,
            }}
          >
            <h2 className="card-title" style={{ margin: 0 }}>
              <FileText size={18} /> Submit Document for Similarity Check
            </h2>
            <div className="tabs">
              <button
                type="button"
                className={`tab-btn ${mode === 'paste' ? 'active' : ''}`}
                onClick={() => {
                  setMode('paste');
                  setError('');
                }}
              >
                Paste Text
              </button>
              <button
                type="button"
                className={`tab-btn ${mode === 'upload' ? 'active' : ''}`}
                onClick={() => {
                  setMode('upload');
                  setError('');
                }}
              >
                Upload File
              </button>
            </div>
          </div>

          {error && (
            <div className="alert alert-error" role="alert">
              <AlertCircle size={18} style={{ flexShrink: 0, marginTop: 2 }} />
              <span>{error}</span>
            </div>
          )}

          <form onSubmit={handleAnalyze}>
            <div className="form-group">
              <label className="form-label" htmlFor="submission-title">
                Submission Title (optional)
              </label>
              <input
                id="submission-title"
                className="input"
                type="text"
                value={title}
                onChange={(e) => setTitle(e.target.value)}
                placeholder="e.g., Literature Review Draft — Section 2"
              />
            </div>

            {mode === 'paste' ? (
              <div className="form-group">
                <label className="form-label" htmlFor="submission-text">
                  Academic Text
                </label>
                <textarea
                  id="submission-text"
                  className="textarea"
                  value={pastedText}
                  onChange={(e) => setPastedText(e.target.value)}
                  placeholder="Paste academic paragraphs, abstracts, or full manuscript text here..."
                />
              </div>
            ) : (
              <div className="form-group">
                <label className="form-label">Upload Paper (.pdf, .docx, .txt — max 25 MB)</label>
                <label className="dropzone" style={{ display: 'block' }}>
                  <input
                    type="file"
                    accept=".pdf,.docx,.txt"
                    style={{ display: 'none' }}
                    onChange={(e) => {
                      const f = e.target.files?.[0] || null;
                      setSelectedFile(f);
                      setError('');
                    }}
                  />
                  <FileUp size={28} style={{ color: 'var(--brand)', marginBottom: 8 }} />
                  <div style={{ fontWeight: 600, fontSize: '0.95rem' }}>
                    {selectedFile ? selectedFile.name : 'Click to choose a PDF, DOCX, or TXT file'}
                  </div>
                  <div style={{ fontSize: '0.82rem', color: 'var(--ink-muted)', marginTop: 4 }}>
                    {selectedFile
                      ? `${(selectedFile.size / 1024).toFixed(1)} KB selected`
                      : 'Multi-page PDFs retain page numbers and exact character offsets'}
                  </div>
                </label>
              </div>
            )}

            {/* Exclusion Toggles */}
            <div
              style={{
                padding: '12px 14px',
                background: 'var(--surface-muted)',
                borderRadius: 8,
                marginBottom: 14,
              }}
            >
              <div className="checkbox-row" style={{ marginBottom: showAdvanced ? 12 : 0 }}>
                <label className="checkbox-label">
                  <input
                    type="checkbox"
                    checked={enableLcs}
                    onChange={(e) => setEnableLcs(e.target.checked)}
                  />
                  Enable bounded LCS (modified passages)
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

              <button
                type="button"
                onClick={() => setShowAdvanced(!showAdvanced)}
                style={{
                  marginTop: 8,
                  background: 'none',
                  border: 'none',
                  color: 'var(--brand)',
                  fontSize: '0.82rem',
                  fontWeight: 600,
                  cursor: 'pointer',
                  padding: 0,
                  display: 'inline-flex',
                  alignItems: 'center',
                  gap: 5,
                }}
              >
                <Sliders size={14} />{' '}
                {showAdvanced ? 'Hide DSA parameters' : 'Configure DSA parameters (k, w, min length)'}
              </button>

              {showAdvanced && (
                <div className="grid-3" style={{ marginTop: 12 }}>
                  <div>
                    <label className="form-label" htmlFor="param-k">
                      k-gram Size (k)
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
                      Winnowing Window (w)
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
                      Min Passage Words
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

            <button
              type="submit"
              className="btn btn-primary"
              disabled={loading}
              style={{ width: '100%' }}
            >
              {loading ? (
                <>
                  <span className="spinner" /> Running Rabin–Karp, Winnowing & LCS Analysis…
                </>
              ) : (
                <>
                  <Play size={16} /> Start Similarity Analysis
                </>
              )}
            </button>
          </form>
        </div>

        {/* Recent Reports + Academic Notice */}
        <div style={{ display: 'flex', flexDirection: 'column', gap: 16 }}>
          <div className="card">
            <h2 className="card-title">
              <Clock size={18} /> Recent Similarity Reports
            </h2>
            {!recentReports || recentReports.length === 0 ? (
              <p style={{ color: 'var(--ink-secondary)', fontSize: '0.9rem', margin: 0 }}>
                No reports generated yet. Submit a document on the left to create your first
                side-by-side similarity report.
              </p>
            ) : (
              <div className="table-wrap">
                <table className="data-table">
                  <thead>
                    <tr>
                      <th>Submission</th>
                      <th>Overall</th>
                      <th>Exact / LCS</th>
                      <th>Sources</th>
                      <th />
                    </tr>
                  </thead>
                  <tbody>
                    {recentReports.map((rep) => (
                      <tr key={rep.id}>
                        <td>
                          <div style={{ fontWeight: 600 }}>{rep.submission_title}</div>
                          <div style={{ fontSize: '0.76rem', color: 'var(--ink-muted)' }}>
                            {rep.submission_format.toUpperCase()} ·{' '}
                            {new Date(rep.created_at).toLocaleString()}
                          </div>
                        </td>
                        <td style={{ fontWeight: 700 }}>{rep.overall_similarity.toFixed(1)}%</td>
                        <td style={{ fontSize: '0.82rem', color: 'var(--ink-secondary)' }}>
                          {rep.exact_similarity.toFixed(1)}% / +{rep.additional_approx_similarity.toFixed(1)}%
                        </td>
                        <td>{rep.source_count}</td>
                        <td>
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
          </div>

          <div className="alert alert-info" style={{ marginBottom: 0 }}>
            <AlertCircle size={18} style={{ flexShrink: 0, marginTop: 2 }} />
            <div style={{ fontSize: '0.84rem' }}>
              <strong>Scope & Academic Integrity Notice:</strong> ScholarTrace checks submissions
              only against papers indexed in this local repository. Similarity percentages quantify
              lexical overlap (exact matches + bounded LCS aligned tokens) and are{' '}
              <strong>not</strong> definitive evidence of plagiarism.
            </div>
          </div>
        </div>
      </div>
    </div>
  );
}
