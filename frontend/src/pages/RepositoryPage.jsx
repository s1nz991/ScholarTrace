import React, { useEffect, useState } from 'react';
import {
  AlertCircle,
  CheckCircle2,
  Database,
  DownloadCloud,
  ExternalLink,
  Search,
  Trash2,
  Upload,
} from 'lucide-react';
import {
  deleteReference,
  fetchReferences,
  importReference,
  uploadReference,
} from '../services/api';
import {
  formatSourceTypeLabel,
  getSourceTypeBadgeClass,
} from '../components/HighlightPalette';

export default function RepositoryPage({ onCorpusChanged }) {
  const [papers, setPapers] = useState([]);
  const [search, setSearch] = useState('');
  const [loadingList, setLoadingList] = useState(true);

  // Upload state
  const [uploadFiles, setUploadFiles] = useState([]);
  const [title, setTitle] = useState('');
  const [authors, setAuthors] = useState('');
  const [year, setYear] = useState('');
  const [doi, setDoi] = useState('');
  const [sourceUrl, setSourceUrl] = useState('');
  const [licenseInfo, setLicenseInfo] = useState('');
  const [sourceType, setSourceType] = useState('uploaded_reference');
  const [uploading, setUploading] = useState(false);

  // Open-access import state
  const [arxivInput, setArxivInput] = useState('');
  const [importing, setImporting] = useState(false);

  const [feedback, setFeedback] = useState(null); // { type: 'error'|'success', text }

  async function loadPapers(query = search) {
    setLoadingList(true);
    try {
      const data = await fetchReferences(query);
      setPapers(data.papers || []);
    } catch (err) {
      setFeedback({ type: 'error', text: err.message });
    } finally {
      setLoadingList(false);
    }
  }

  useEffect(() => {
    loadPapers('');
  }, []);

  async function handleSearchSubmit(e) {
    e.preventDefault();
    loadPapers(search);
  }

  async function handleUpload(e) {
    e.preventDefault();
    setFeedback(null);
    if (!uploadFiles.length) {
      setFeedback({ type: 'error', text: 'Please select one or more PDF, DOCX, or TXT files.' });
      return;
    }

    setUploading(true);
    let successCount = 0;
    const errors = [];

    for (const file of uploadFiles) {
      const fd = new FormData();
      fd.append('file', file);
      // Apply optional explicit metadata when uploading a single file
      if (uploadFiles.length === 1 && title.trim()) fd.append('title', title.trim());
      if (authors.trim()) fd.append('authors', authors.trim());
      if (year.trim()) fd.append('year', year.trim());
      if (uploadFiles.length === 1 && doi.trim()) fd.append('doi', doi.trim());
      if (uploadFiles.length === 1 && sourceUrl.trim()) fd.append('source_url', sourceUrl.trim());
      if (licenseInfo.trim()) fd.append('license_info', licenseInfo.trim());
      fd.append('source_type', sourceType);

      try {
        await uploadReference(fd);
        successCount += 1;
      } catch (err) {
        errors.push(`${file.name}: ${err.message}`);
      }
    }

    setUploading(false);
    if (successCount > 0) {
      setUploadFiles([]);
      setTitle('');
      setAuthors('');
      setYear('');
      setDoi('');
      setSourceUrl('');
      setLicenseInfo('');
      await loadPapers(search);
      onCorpusChanged?.();
    }

    if (errors.length > 0) {
      setFeedback({
        type: 'error',
        text: `Indexed ${successCount} file(s). Errors: ${errors.join(' | ')}`,
      });
    } else {
      setFeedback({
        type: 'success',
        text: `Successfully extracted and indexed ${successCount} reference paper(s).`,
      });
    }
  }

  async function handleImport(e) {
    e.preventDefault();
    setFeedback(null);
    if (!arxivInput.trim()) {
      setFeedback({
        type: 'error',
        text: 'Enter an arXiv ID (e.g. 1706.03762) or https://arxiv.org URL.',
      });
      return;
    }
    setImporting(true);
    try {
      const imported = await importReference(arxivInput.trim());
      setArxivInput('');
      await loadPapers(search);
      onCorpusChanged?.();
      setFeedback({
        type: 'success',
        text: `Imported and indexed full-text paper: "${imported.title}" (${imported.page_count} pages, ${imported.fingerprint_count} fingerprints).`,
      });
    } catch (err) {
      setFeedback({ type: 'error', text: err.message });
    } finally {
      setImporting(false);
    }
  }

  async function handleDelete(paper) {
    setFeedback(null);
    try {
      await deleteReference(paper.id);
      await loadPapers(search);
      onCorpusChanged?.();
      setFeedback({
        type: 'success',
        text: `Removed "${paper.title}" and purged its inverted index postings.`,
      });
    } catch (err) {
      setFeedback({ type: 'error', text: err.message });
    }
  }

  return (
    <div>
      <div className="page-header">
        <div>
          <h1 className="page-title">Academic Paper Reference Repository</h1>
          <p className="page-subtitle">
            Upload local PDF/DOCX/TXT reference papers or import verified open-access full-text
            papers from arXiv. Every paper is tokenized, fingerprinted via Winnowing, and indexed in
            SQLite.
          </p>
        </div>
      </div>

      {feedback && (
        <div
          className={`alert ${feedback.type === 'error' ? 'alert-error' : 'alert-success'}`}
          role="alert"
        >
          {feedback.type === 'error' ? (
            <AlertCircle size={18} style={{ flexShrink: 0, marginTop: 2 }} />
          ) : (
            <CheckCircle2 size={18} style={{ flexShrink: 0, marginTop: 2 }} />
          )}
          <span>{feedback.text}</span>
        </div>
      )}

      <div className="grid-2" style={{ marginBottom: 22, alignItems: 'start' }}>
        {/* Local Reference Upload */}
        <div className="card">
          <h2 className="card-title">
            <Upload size={18} /> Add Local Reference Paper(s)
          </h2>
          <form onSubmit={handleUpload}>
            <div className="form-group">
              <label className="form-label" htmlFor="ref-files">
                Select File(s) (.pdf, .docx, .txt)
              </label>
              <input
                id="ref-files"
                className="input"
                type="file"
                multiple
                accept=".pdf,.docx,.txt"
                onChange={(e) => setUploadFiles(Array.from(e.target.files || []))}
              />
            </div>

            <div className="grid-2">
              <div className="form-group">
                <label className="form-label" htmlFor="ref-title">
                  Title (optional; uses PDF metadata or filename)
                </label>
                <input
                  id="ref-title"
                  className="input"
                  value={title}
                  onChange={(e) => setTitle(e.target.value)}
                  placeholder="Paper title"
                />
              </div>
              <div className="form-group">
                <label className="form-label" htmlFor="ref-authors">
                  Authors (comma-separated)
                </label>
                <input
                  id="ref-authors"
                  className="input"
                  value={authors}
                  onChange={(e) => setAuthors(e.target.value)}
                  placeholder="A. Vaswani, N. Shazeer"
                />
              </div>
            </div>

            <div className="grid-3">
              <div className="form-group">
                <label className="form-label" htmlFor="ref-year">
                  Year
                </label>
                <input
                  id="ref-year"
                  className="input"
                  type="number"
                  min={1900}
                  max={2100}
                  value={year}
                  onChange={(e) => setYear(e.target.value)}
                  placeholder="2024"
                />
              </div>
              <div className="form-group">
                <label className="form-label" htmlFor="ref-doi">
                  DOI (optional)
                </label>
                <input
                  id="ref-doi"
                  className="input"
                  value={doi}
                  onChange={(e) => setDoi(e.target.value)}
                  placeholder="10.xxxx/xxxxx"
                />
              </div>
              <div className="form-group">
                <label className="form-label" htmlFor="ref-source-type">
                  Document Classification
                </label>
                <select
                  id="ref-source-type"
                  className="select"
                  value={sourceType}
                  onChange={(e) => setSourceType(e.target.value)}
                >
                  <option value="uploaded_reference">Uploaded Reference</option>
                  <option value="synthetic_demo">Synthetic Demo Fixture</option>
                </select>
              </div>
            </div>

            <div className="grid-2">
              <div className="form-group">
                <label className="form-label" htmlFor="ref-url">
                  Source URL (optional)
                </label>
                <input
                  id="ref-url"
                  className="input"
                  value={sourceUrl}
                  onChange={(e) => setSourceUrl(e.target.value)}
                  placeholder="https://..."
                />
              </div>
              <div className="form-group">
                <label className="form-label" htmlFor="ref-license">
                  License (optional)
                </label>
                <input
                  id="ref-license"
                  className="input"
                  value={licenseInfo}
                  onChange={(e) => setLicenseInfo(e.target.value)}
                  placeholder="e.g., CC BY 4.0"
                />
              </div>
            </div>

            <button type="submit" className="btn btn-primary" disabled={uploading}>
              {uploading ? (
                <>
                  <span className="spinner" /> Extracting & Indexing…
                </>
              ) : (
                <>
                  <Upload size={16} /> Upload & Index Paper(s)
                </>
              )}
            </button>
          </form>
        </div>

        {/* Open-Access arXiv Import */}
        <div className="card">
          <h2 className="card-title">
            <DownloadCloud size={18} /> Import Open-Access Paper (arXiv)
          </h2>
          <p style={{ fontSize: '0.88rem', color: 'var(--ink-secondary)', marginTop: 0 }}>
            Imports verified bibliographic metadata and downloads the <strong>full-text PDF</strong>{' '}
            directly from <code>arxiv.org</code> (abstract-only fallback is disabled). External URLs
            are strictly restricted to <code>arxiv.org</code> for SSRF protection.
          </p>
          <form onSubmit={handleImport}>
            <div className="form-group">
              <label className="form-label" htmlFor="arxiv-id">
                arXiv Identifier or URL
              </label>
              <input
                id="arxiv-id"
                className="input"
                value={arxivInput}
                onChange={(e) => setArxivInput(e.target.value)}
                placeholder="e.g., 1706.03762 or https://arxiv.org/abs/1706.03762"
              />
            </div>
            <button type="submit" className="btn btn-primary" disabled={importing}>
              {importing ? (
                <>
                  <span className="spinner" /> Downloading Full-Text PDF & Indexing…
                </>
              ) : (
                <>
                  <DownloadCloud size={16} /> Import Full-Text arXiv Paper
                </>
              )}
            </button>
          </form>
        </div>
      </div>

      {/* Indexed Papers Table */}
      <div className="card">
        <div
          style={{
            display: 'flex',
            justifyContent: 'space-between',
            alignItems: 'center',
            flexWrap: 'wrap',
            gap: 12,
            marginBottom: 16,
          }}
        >
          <h2 className="card-title" style={{ margin: 0 }}>
            <Database size={18} /> Indexed Reference Papers ({papers.length})
          </h2>
          <form
            onSubmit={handleSearchSubmit}
            style={{ display: 'flex', gap: 8, width: 'min(380px, 100%)' }}
          >
            <input
              className="input"
              value={search}
              onChange={(e) => setSearch(e.target.value)}
              placeholder="Search title, author, year, DOI…"
            />
            <button type="submit" className="btn btn-secondary">
              <Search size={15} /> Search
            </button>
          </form>
        </div>

        {loadingList ? (
          <p style={{ color: 'var(--ink-secondary)' }}>Loading indexed papers…</p>
        ) : papers.length === 0 ? (
          <p style={{ color: 'var(--ink-secondary)' }}>
            No matching papers found in the repository.
          </p>
        ) : (
          <div className="table-wrap">
            <table className="data-table">
              <thead>
                <tr>
                  <th>Paper Title & Source</th>
                  <th>Authors</th>
                  <th>Year</th>
                  <th>Type</th>
                  <th>Index Stats</th>
                  <th>Status</th>
                  <th />
                </tr>
              </thead>
              <tbody>
                {papers.map((p) => (
                  <tr key={p.id}>
                    <td style={{ maxWidth: 360 }}>
                      <div style={{ fontWeight: 600 }}>{p.title}</div>
                      <div
                        style={{
                          fontSize: '0.78rem',
                          color: 'var(--ink-muted)',
                          marginTop: 2,
                          display: 'flex',
                          flexWrap: 'wrap',
                          gap: 8,
                        }}
                      >
                        {p.doi && <span className="mono">DOI: {p.doi}</span>}
                        {p.source_url && (
                          <a href={p.source_url} target="_blank" rel="noopener noreferrer">
                            Source Link <ExternalLink size={11} />
                          </a>
                        )}
                        {p.license && <span>{p.license}</span>}
                      </div>
                    </td>
                    <td style={{ maxWidth: 220, fontSize: '0.84rem' }}>
                      {(p.authors || []).slice(0, 4).join(', ')}
                      {(p.authors || []).length > 4 ? ` +${p.authors.length - 4} more` : ''}
                    </td>
                    <td>{p.year || '—'}</td>
                    <td>
                      <span className={getSourceTypeBadgeClass(p.source_type)}>
                        {formatSourceTypeLabel(p.source_type)}
                      </span>
                    </td>
                    <td style={{ fontSize: '0.8rem', color: 'var(--ink-secondary)' }}>
                      <div>{p.page_count} pg · {p.file_format.toUpperCase()}</div>
                      <div>{p.token_count.toLocaleString()} tokens</div>
                      <div>{p.fingerprint_count.toLocaleString()} fingerprints</div>
                    </td>
                    <td>
                      <span className="badge badge-indexed">
                        {p.indexed ? 'Indexed' : 'Pending'}
                      </span>
                    </td>
                    <td>
                      <button
                        type="button"
                        className="btn btn-danger btn-sm"
                        onClick={() => handleDelete(p)}
                        title="Delete reference paper and index entries"
                      >
                        <Trash2 size={14} /> Remove
                      </button>
                    </td>
                  </tr>
                ))}
              </tbody>
            </table>
          </div>
        )}
      </div>
    </div>
  );
}
