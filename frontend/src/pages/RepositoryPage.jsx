import React, { useEffect, useRef, useState } from 'react';
import {
  deleteReference,
  fetchReferences,
  importReference,
  uploadReference,
} from '../services/api';
import { formatSourceTypeLabel } from '../components/HighlightPalette';

export default function RepositoryPage({ stats, onCorpusChanged }) {
  const [papers, setPapers] = useState([]);
  const [search, setSearch] = useState('');
  const [loadingList, setLoadingList] = useState(true);

  // Active inline action panel: null | 'upload' | 'import'
  const [activePanel, setActivePanel] = useState(null);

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
  const uploadInputRef = useRef(null);

  // arXiv import state
  const [arxivInput, setArxivInput] = useState('');
  const [importing, setImporting] = useState(false);

  const [feedback, setFeedback] = useState(null); // { type: 'error' | 'success', text }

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

  function handleSearchSubmit(e) {
    e.preventDefault();
    loadPapers(search);
  }

  function handleClearSearch() {
    setSearch('');
    loadPapers('');
  }

  async function handleUpload(e) {
    e.preventDefault();
    setFeedback(null);
    if (!uploadFiles.length) {
      setFeedback({ type: 'error', text: 'Select one or more PDF, DOCX, or TXT files.' });
      return;
    }

    setUploading(true);
    let successCount = 0;
    const errors = [];

    for (const file of uploadFiles) {
      const fd = new FormData();
      fd.append('file', file);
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
      if (uploadInputRef.current) uploadInputRef.current.value = '';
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
        text: `Indexed ${successCount} reference ${successCount === 1 ? 'paper' : 'papers'}.`,
      });
      setActivePanel(null);
    }
  }

  async function handleImport(e) {
    e.preventDefault();
    setFeedback(null);
    if (!arxivInput.trim()) {
      setFeedback({
        type: 'error',
        text: 'Enter an arXiv ID (for example, 1706.03762) or an arxiv.org URL.',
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
        text: `Imported "${imported.title}" (${imported.page_count} pages).`,
      });
      setActivePanel(null);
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
        text: `Removed "${paper.title}" from the repository.`,
      });
    } catch (err) {
      setFeedback({ type: 'error', text: err.message });
    }
  }

  return (
    <div className="page-narrow">
      <div className="page-header">
        <div>
          <h1 className="page-title">Repository</h1>
          <p className="page-subtitle">
            Indexed reference papers used for document similarity checks.
          </p>
        </div>
        <div style={{ display: 'flex', gap: 8, flexWrap: 'wrap' }}>
          <button
            type="button"
            className={`btn btn-sm ${activePanel === 'upload' ? 'btn-primary' : 'btn-secondary'}`}
            onClick={() => setActivePanel(activePanel === 'upload' ? null : 'upload')}
          >
            Upload paper
          </button>
          <button
            type="button"
            className={`btn btn-sm ${activePanel === 'import' ? 'btn-primary' : 'btn-secondary'}`}
            onClick={() => setActivePanel(activePanel === 'import' ? null : 'import')}
          >
            Import from arXiv
          </button>
        </div>
      </div>

      {/* Compact Repository Statistics Row */}
      {stats && (
        <div className="repo-stats-bar" aria-label="Repository statistics">
          <span>
            Indexed papers: <strong>{stats.total_papers}</strong>
          </span>
          <span>
            Indexed words: <strong>{stats.total_tokens_indexed.toLocaleString()}</strong>
          </span>
          <span>
            Unique fingerprints: <strong>{stats.unique_fingerprints.toLocaleString()}</strong>
          </span>
          <span>
            Defaults: <strong>k={stats.default_k}, w={stats.default_w}, min {stats.default_min_passage_length} words</strong>
          </span>
        </div>
      )}

      {feedback && (
        <div
          className={`notice ${feedback.type === 'error' ? 'notice-error' : 'notice-success'}`}
          role="alert"
        >
          {feedback.text}
        </div>
      )}

      {/* Inline Upload Form */}
      {activePanel === 'upload' && (
        <section className="panel" style={{ marginBottom: 18 }}>
          <div className="section-header">
            <h2 className="section-heading">Upload reference paper</h2>
            <button
              type="button"
              className="link-btn"
              style={{ color: 'var(--text-secondary)', fontSize: '0.82rem' }}
              onClick={() => setActivePanel(null)}
            >
              Cancel
            </button>
          </div>

          <form onSubmit={handleUpload}>
            <div className="form-group">
              <label className="form-label" htmlFor="ref-files">
                File(s) (.pdf, .docx, .txt)
              </label>
              <input
                ref={uploadInputRef}
                id="ref-files"
                className="input"
                type="file"
                multiple
                accept=".pdf,.docx,.txt"
                onChange={(e) => setUploadFiles(Array.from(e.target.files || []))}
              />
            </div>

            <div className="form-grid-2">
              <div className="form-group">
                <label className="form-label" htmlFor="ref-title">
                  Title (optional)
                </label>
                <input
                  id="ref-title"
                  className="input"
                  value={title}
                  onChange={(e) => setTitle(e.target.value)}
                  placeholder="Uses document metadata or filename if left blank"
                />
              </div>
              <div className="form-group">
                <label className="form-label" htmlFor="ref-authors">
                  Authors (comma-separated, optional)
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

            <div className="form-grid-3">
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
                  Classification
                </label>
                <select
                  id="ref-source-type"
                  className="select"
                  value={sourceType}
                  onChange={(e) => setSourceType(e.target.value)}
                >
                  <option value="uploaded_reference">Uploaded reference</option>
                  <option value="synthetic_demo">Demo fixture</option>
                </select>
              </div>
            </div>

            <div className="form-grid-2">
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
              {uploading ? 'Indexing…' : 'Upload and index'}
            </button>
          </form>
        </section>
      )}

      {/* Inline arXiv Import Form */}
      {activePanel === 'import' && (
        <section className="panel" style={{ marginBottom: 18 }}>
          <div className="section-header">
            <h2 className="section-heading">Import open-access paper from arXiv</h2>
            <button
              type="button"
              className="link-btn"
              style={{ color: 'var(--text-secondary)', fontSize: '0.82rem' }}
              onClick={() => setActivePanel(null)}
            >
              Cancel
            </button>
          </div>
          <p style={{ fontSize: '0.86rem', color: 'var(--text-secondary)', marginTop: 0 }}>
            Downloads full-text PDF and bibliographic metadata directly from{' '}
            <code>arxiv.org</code>.
          </p>
          <form onSubmit={handleImport} style={{ display: 'flex', gap: 10, flexWrap: 'wrap' }}>
            <input
              id="arxiv-id"
              aria-label="arXiv identifier or URL"
              className="input"
              style={{ flex: '1 1 320px' }}
              value={arxivInput}
              onChange={(e) => setArxivInput(e.target.value)}
              placeholder="e.g., 1706.03762 or https://arxiv.org/abs/1706.03762"
            />
            <button type="submit" className="btn btn-primary" disabled={importing}>
              {importing ? 'Importing…' : 'Import paper'}
            </button>
          </form>
        </section>
      )}

      {/* Search Bar */}
      <div className="repo-toolbar">
        <form onSubmit={handleSearchSubmit} className="search-form">
          <input
            aria-label="Search indexed papers"
            className="input"
            value={search}
            onChange={(e) => setSearch(e.target.value)}
            placeholder="Search title, author, year, or DOI…"
          />
          <button type="submit" className="btn btn-secondary">
            Search
          </button>
          {search && (
            <button
              type="button"
              className="btn btn-secondary"
              onClick={handleClearSearch}
            >
              Clear
            </button>
          )}
        </form>
        <span style={{ fontSize: '0.84rem', color: 'var(--text-secondary)' }}>
          Showing {papers.length} {papers.length === 1 ? 'paper' : 'papers'}
        </span>
      </div>

      {/* Compact Research Paper Table */}
      {loadingList ? (
        <div className="panel-tight">
          <p style={{ margin: 0, color: 'var(--text-secondary)' }}>Loading papers…</p>
        </div>
      ) : papers.length === 0 ? (
        <div className="panel-tight">
          <p style={{ margin: 0, color: 'var(--text-secondary)' }}>
            No matching papers found in the repository.
          </p>
        </div>
      ) : (
        <div className="table-wrap">
          <table className="data-table">
            <thead>
              <tr>
                <th>Title</th>
                <th>Authors</th>
                <th className="col-num">Year</th>
                <th className="col-num">Words</th>
                <th>Source</th>
                <th className="col-action" />
              </tr>
            </thead>
            <tbody>
              {papers.map((p) => {
                const authorList = p.authors || [];
                const authorSummary =
                  authorList.length === 0
                    ? '—'
                    : authorList.length <= 3
                    ? authorList.join(', ')
                    : `${authorList.slice(0, 3).join(', ')} et al.`;

                return (
                  <tr key={p.id}>
                    <td style={{ maxWidth: 380 }}>
                      <div style={{ fontWeight: 500, lineHeight: 1.35 }}>{p.title}</div>
                      {p.doi && (
                        <div
                          className="mono"
                          style={{ fontSize: '0.76rem', color: 'var(--text-secondary)', marginTop: 2 }}
                        >
                          DOI: {p.doi}
                        </div>
                      )}
                    </td>
                    <td style={{ maxWidth: 220, fontSize: '0.84rem', color: 'var(--text-secondary)' }}>
                      {authorSummary}
                    </td>
                    <td className="col-num" style={{ color: 'var(--text-secondary)' }}>
                      {p.year || '—'}
                    </td>
                    <td className="col-num">
                      <div>{(p.token_count ?? 0).toLocaleString()}</div>
                      <div style={{ fontSize: '0.76rem', color: 'var(--text-secondary)' }}>
                        {p.page_count} {p.page_count === 1 ? 'p' : 'pp'} ·{' '}
                        {(p.file_format || '').toUpperCase()}
                      </div>
                    </td>
                    <td style={{ fontSize: '0.84rem', whiteSpace: 'nowrap' }}>
                      {p.source_url ? (
                        <a href={p.source_url} target="_blank" rel="noopener noreferrer">
                          {formatSourceTypeLabel(p.source_type)}
                        </a>
                      ) : (
                        <span style={{ color: 'var(--text-secondary)' }}>
                          {formatSourceTypeLabel(p.source_type)}
                        </span>
                      )}
                    </td>
                    <td className="col-action">
                      <button
                        type="button"
                        className="btn-danger-text"
                        onClick={() => handleDelete(p)}
                        title="Remove paper from repository"
                      >
                        Remove
                      </button>
                    </td>
                  </tr>
                );
              })}
            </tbody>
          </table>
        </div>
      )}
    </div>
  );
}
