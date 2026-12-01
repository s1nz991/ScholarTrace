import React, { useEffect, useRef, useState } from 'react';
import {
  deleteReference,
  discoverPapers,
  fetchDiscoverProviders,
  fetchReferences,
  importDiscoveredPaper,
  importReference,
  uploadReference,
} from '../services/api';
import { formatSourceTypeLabel } from '../components/HighlightPalette';
import BulkImportPanel from '../components/BulkImportPanel';

const STATUS_LABELS = {
  metadata_only: { text: 'Metadata only', cls: '' },
  full_text_available: { text: 'Full text available', cls: 'available' },
  downloading: { text: 'Downloading', cls: 'busy' },
  extracting_text: { text: 'Extracting text', cls: 'busy' },
  indexed: { text: 'Indexed', cls: 'indexed' },
  full_text_unavailable: { text: 'Full text unavailable', cls: 'unavailable' },
  import_failed: { text: 'Import failed', cls: 'failed' },
};

const PROVIDER_LABELS = {
  openalex: 'OpenAlex',
  crossref: 'Crossref',
  arxiv: 'arXiv',
  core: 'CORE',
  europe_pmc: 'Europe PMC',
  semantic_scholar: 'Semantic Scholar',
  local: 'Local',
};

const SUBJECT_OPTIONS = [
  { id: '', label: 'All disciplines' },
  { id: 'computer_science', label: 'Computer science' },
  { id: 'artificial_intelligence', label: 'Artificial intelligence' },
  { id: 'mathematics', label: 'Mathematics' },
  { id: 'physics', label: 'Physics' },
  { id: 'electrical_engineering', label: 'Electrical engineering' },
  { id: 'mechanical_engineering', label: 'Mechanical engineering' },
  { id: 'biology', label: 'Biology' },
  { id: 'medicine', label: 'Medicine' },
  { id: 'chemistry', label: 'Chemistry' },
  { id: 'environmental_science', label: 'Environmental science' },
];

const INDEXED_PAGE_SIZE = 50;

function getStatusInfo(status) {
  return STATUS_LABELS[status] || STATUS_LABELS.metadata_only;
}

export default function RepositoryPage({ stats, onCorpusChanged }) {
  const [section, setSection] = useState('indexed'); // 'indexed' | 'discover' | 'bulk'

  // Indexed papers state
  const [papers, setPapers] = useState([]);
  const [totalPapersCount, setTotalPapersCount] = useState(0);
  const [indexedPage, setIndexedPage] = useState(1);
  const [subjectFilter, setSubjectFilter] = useState('');
  const [search, setSearch] = useState('');
  const [loadingList, setLoadingList] = useState(true);
  const [activePanel, setActivePanel] = useState(null); // null | 'upload' | 'import'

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

  // arXiv quick import state
  const [arxivInput, setArxivInput] = useState('');
  const [importing, setImporting] = useState(false);

  // Discover papers state
  const [discQuery, setDiscQuery] = useState('');
  const [discField, setDiscField] = useState('all'); // all | title | author | doi
  const [discProvider, setDiscProvider] = useState('all'); // all | openalex | arxiv | crossref | semantic_scholar
  const [discYearFrom, setDiscYearFrom] = useState('');
  const [discYearTo, setDiscYearTo] = useState('');
  const [discOpenAccess, setDiscOpenAccess] = useState(false);
  const [discSort, setDiscSort] = useState('relevance'); // relevance | year
  const [discPage, setDiscPage] = useState(1);
  const [discLoading, setDiscLoading] = useState(false);
  const [discResult, setDiscResult] = useState(null);
  const [discError, setDiscError] = useState('');
  const [expandedAbs, setExpandedAbs] = useState({});
  const [statusOverrides, setStatusOverrides] = useState({});
  const [providerInfo, setProviderInfo] = useState(null);

  const [feedback, setFeedback] = useState(null); // { type: 'error' | 'success', text }

  async function loadPapers(query = search, page = indexedPage, subj = subjectFilter) {
    setLoadingList(true);
    try {
      const offset = Math.max(0, (page - 1) * INDEXED_PAGE_SIZE);
      const data = await fetchReferences(query, {
        limit: INDEXED_PAGE_SIZE,
        offset,
        subject: subj || undefined,
      });
      const list = data.papers || [];
      setPapers(list);
      setTotalPapersCount(typeof data.total === 'number' ? data.total : list.length);
    } catch (err) {
      setFeedback({ type: 'error', text: err.message });
    } finally {
      setLoadingList(false);
    }
  }

  useEffect(() => {
    loadPapers('', 1, '');
    fetchDiscoverProviders()
      .then((info) => setProviderInfo(info))
      .catch(() => {});
  }, []);

  function handleSearchSubmit(e) {
    e.preventDefault();
    setIndexedPage(1);
    loadPapers(search, 1, subjectFilter);
  }

  function handleClearSearch() {
    setSearch('');
    setSubjectFilter('');
    setIndexedPage(1);
    loadPapers('', 1, '');
  }

  function handleSubjectChange(nextSubj) {
    setSubjectFilter(nextSubj);
    setIndexedPage(1);
    loadPapers(search, 1, nextSubj);
  }

  function handleIndexedPageChange(nextPage) {
    setIndexedPage(nextPage);
    loadPapers(search, nextPage, subjectFilter);
  }

  async function runDiscover(pageNum = 1) {
    if (!discQuery.trim()) {
      setDiscError('Enter keywords, a paper title, an author name, or a DOI to search.');
      return;
    }
    setDiscError('');
    setDiscLoading(true);
    setDiscPage(pageNum);
    try {
      const res = await discoverPapers({
        q: discQuery.trim(),
        field: discField,
        provider: discProvider,
        sort: discSort,
        year_from: discYearFrom.trim() || undefined,
        year_to: discYearTo.trim() || undefined,
        open_access: discOpenAccess,
        page: pageNum,
        per_page: 10,
      });
      setDiscResult(res);
      setStatusOverrides({});
    } catch (err) {
      setDiscError(err.message || 'External academic search failed.');
    } finally {
      setDiscLoading(false);
    }
  }

  function handleDiscoverSubmit(e) {
    e.preventDefault();
    runDiscover(1);
  }

  async function handleImportDiscovered(paper, idxKey) {
    setFeedback(null);
    setStatusOverrides((prev) => ({
      ...prev,
      [idxKey]: { status: 'downloading', note: 'Downloading full text…' },
    }));

    // Short visual transition while backend downloads & runs pdftotext extraction
    const phaseTimer = setTimeout(() => {
      setStatusOverrides((prev) =>
        prev[idxKey]?.status === 'downloading'
          ? { ...prev, [idxKey]: { status: 'extracting_text', note: 'Extracting text and indexing…' } }
          : prev
      );
    }, 900);

    try {
      const res = await importDiscoveredPaper(paper);
      clearTimeout(phaseTimer);
      setStatusOverrides((prev) => ({
        ...prev,
        [idxKey]: {
          status: res.indexing_status || 'indexed',
          note: res.message || 'Indexed into local repository.',
        },
      }));
      await loadPapers(search);
      onCorpusChanged?.();
      setFeedback({
        type: 'success',
        text: `Imported "${paper.title}" — ${res.message || 'Indexed into local repository.'}`,
      });
    } catch (err) {
      clearTimeout(phaseTimer);
      const nextStatus = err.indexing_status || 'import_failed';
      setStatusOverrides((prev) => ({
        ...prev,
        [idxKey]: { status: nextStatus, note: err.message },
      }));
      setFeedback({
        type: 'error',
        text: `"${paper.title}": ${err.message}`,
      });
    }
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
            Manage locally indexed reference papers and discover open-access academic literature.
          </p>
        </div>
        {section === 'indexed' && (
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
        )}
      </div>

      {/* Repository Top-Level Sections: Indexed papers | Discover papers | Bulk import */}
      <div className="tab-bar" role="tablist" aria-label="Repository sections">
        <button
          type="button"
          role="tab"
          aria-selected={section === 'indexed'}
          className={`tab-btn ${section === 'indexed' ? 'active' : ''}`}
          onClick={() => {
            setSection('indexed');
            loadPapers(search, indexedPage, subjectFilter);
          }}
        >
          Indexed papers {stats ? `(${stats.total_papers.toLocaleString()})` : ''}
        </button>
        <button
          type="button"
          role="tab"
          aria-selected={section === 'discover'}
          className={`tab-btn ${section === 'discover' ? 'active' : ''}`}
          onClick={() => setSection('discover')}
        >
          Discover papers
        </button>
        <button
          type="button"
          role="tab"
          aria-selected={section === 'bulk'}
          className={`tab-btn ${section === 'bulk' ? 'active' : ''}`}
          onClick={() => setSection('bulk')}
        >
          Bulk import
        </button>
      </div>

      {/* Compact Repository Statistics Row */}
      {stats && (
        <div className="repo-stats-bar" aria-label="Repository statistics">
          <span>
            Locally indexed papers: <strong>{stats.total_papers}</strong>
          </span>
          <span>
            Indexed words: <strong>{stats.total_tokens_indexed.toLocaleString()}</strong>
          </span>
          <span>
            Unique fingerprints: <strong>{stats.unique_fingerprints.toLocaleString()}</strong>
          </span>
          <span>
            Defaults:{' '}
            <strong>
              k={stats.default_k}, w={stats.default_w}, min {stats.default_min_passage_length} words
            </strong>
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

      {section === 'indexed' ? (
        <>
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

          {/* Local Indexed Papers Search Bar */}
          <div className="repo-toolbar">
            <form onSubmit={handleSearchSubmit} className="search-form">
              <input
                aria-label="Search indexed papers"
                className="input"
                value={search}
                onChange={(e) => setSearch(e.target.value)}
                placeholder="Search title, author, year, or DOI…"
              />
              <select
                aria-label="Filter by discipline"
                className="select"
                style={{ width: 190, flex: '0 0 auto' }}
                value={subjectFilter}
                onChange={(e) => handleSubjectChange(e.target.value)}
              >
                {SUBJECT_OPTIONS.map((opt) => (
                  <option key={opt.id || 'all'} value={opt.id}>
                    {opt.label}
                  </option>
                ))}
              </select>
              <button type="submit" className="btn btn-secondary">
                Search
              </button>
              {(search || subjectFilter) && (
                <button
                  type="button"
                  className="btn btn-secondary"
                  onClick={handleClearSearch}
                >
                  Clear
                </button>
              )}
            </form>
            <div style={{ display: 'flex', alignItems: 'center', gap: 10 }}>
              <span style={{ fontSize: '0.84rem', color: 'var(--text-secondary)' }}>
                Showing {papers.length} of {totalPapersCount.toLocaleString()} locally indexed{' '}
                {totalPapersCount === 1 ? 'paper' : 'papers'}
              </span>
              {totalPapersCount > INDEXED_PAGE_SIZE && (
                <div style={{ display: 'flex', gap: 6 }}>
                  <button
                    type="button"
                    className="btn btn-secondary btn-sm"
                    disabled={loadingList || indexedPage <= 1}
                    onClick={() => handleIndexedPageChange(indexedPage - 1)}
                  >
                    Prev
                  </button>
                  <span style={{ fontSize: '0.8rem', color: 'var(--text-secondary)', alignSelf: 'center' }}>
                    Page {indexedPage} / {Math.ceil(totalPapersCount / INDEXED_PAGE_SIZE)}
                  </span>
                  <button
                    type="button"
                    className="btn btn-secondary btn-sm"
                    disabled={loadingList || indexedPage * INDEXED_PAGE_SIZE >= totalPapersCount}
                    onClick={() => handleIndexedPageChange(indexedPage + 1)}
                  >
                    Next
                  </button>
                </div>
              )}
            </div>
          </div>

          {/* Indexed Research Paper Table */}
          {loadingList ? (
            <div className="panel-tight">
              <p style={{ margin: 0, color: 'var(--text-secondary)' }}>Loading papers…</p>
            </div>
          ) : papers.length === 0 ? (
            <div className="panel-tight">
              <p style={{ margin: 0, color: 'var(--text-secondary)' }}>
                No matching papers found in the local repository.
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
                    <th>Source / Status</th>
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
                    const statusInfo = getStatusInfo(p.indexing_status || (p.indexed ? 'indexed' : 'metadata_only'));

                    return (
                      <tr key={p.id}>
                        <td style={{ maxWidth: 360 }}>
                          <div style={{ fontWeight: 500, lineHeight: 1.35 }}>{p.title}</div>
                          <div style={{ fontSize: '0.76rem', color: 'var(--text-secondary)', marginTop: 2 }}>
                            {p.venue && <span>{p.venue} · </span>}
                            {p.doi && <span className="mono">DOI: {p.doi}</span>}
                          </div>
                        </td>
                        <td style={{ maxWidth: 210, fontSize: '0.84rem', color: 'var(--text-secondary)' }}>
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
                        <td style={{ fontSize: '0.82rem', whiteSpace: 'nowrap' }}>
                          <div>
                            {p.source_url ? (
                              <a href={p.source_url} target="_blank" rel="noopener noreferrer">
                                {PROVIDER_LABELS[p.provider] || formatSourceTypeLabel(p.source_type)}
                              </a>
                            ) : (
                              <span style={{ color: 'var(--text-secondary)' }}>
                                {PROVIDER_LABELS[p.provider] || formatSourceTypeLabel(p.source_type)}
                              </span>
                            )}
                          </div>
                          <div style={{ marginTop: 3 }}>
                            <span className={`status-badge ${statusInfo.cls}`}>{statusInfo.text}</span>
                          </div>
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
        </>
      ) : section === 'bulk' ? (
        <BulkImportPanel onCorpusChanged={onCorpusChanged} />
      ) : (
        /* Discover Papers Section */
        <div data-testid="discover-papers-section">
          <div className="notice" style={{ marginBottom: 16 }}>
            <strong>Catalog scope:</strong> Global discovery queries external academic metadata
            databases (OpenAlex, arXiv, Crossref, CORE, Europe PMC
            {providerInfo?.providers?.some((p) => p.id === 'semantic_scholar' && p.enabled)
              ? ', Semantic Scholar'
              : ''}
            ). Discovered papers are metadata candidates only — they are <strong>not</strong>{' '}
            locally indexed until you import legally accessible full text.
          </div>

          <section className="panel" style={{ marginBottom: 18 }}>
            <form onSubmit={handleDiscoverSubmit}>
              <div className="form-group">
                <label className="form-label" htmlFor="discover-query">
                  Search global academic catalogs
                </label>
                <div style={{ display: 'flex', gap: 8, flexWrap: 'wrap' }}>
                  <select
                    aria-label="Search field"
                    className="select"
                    style={{ width: 140, flex: '0 0 auto' }}
                    value={discField}
                    onChange={(e) => setDiscField(e.target.value)}
                  >
                    <option value="all">Keywords</option>
                    <option value="title">Paper title</option>
                    <option value="author">Author</option>
                    <option value="doi">DOI lookup</option>
                  </select>
                  <input
                    id="discover-query"
                    className="input"
                    style={{ flex: '1 1 280px' }}
                    value={discQuery}
                    onChange={(e) => setDiscQuery(e.target.value)}
                    placeholder={
                      discField === 'doi'
                        ? 'e.g., 10.48550/arXiv.1706.03762'
                        : discField === 'author'
                        ? 'e.g., Ashish Vaswani'
                        : 'e.g., flash attention memory efficient transformer'
                    }
                  />
                  <button type="submit" className="btn btn-primary" disabled={discLoading}>
                    {discLoading ? 'Searching…' : 'Search catalogs'}
                  </button>
                </div>
              </div>

              <div className="form-grid-3" style={{ alignItems: 'end' }}>
                <div>
                  <label className="form-label" htmlFor="disc-provider">
                    Provider
                  </label>
                  <select
                    id="disc-provider"
                    className="select"
                    value={discProvider}
                    onChange={(e) => setDiscProvider(e.target.value)}
                  >
                    <option value="all">All active providers</option>
                    <option value="openalex">OpenAlex (primary)</option>
                    <option value="arxiv">arXiv (open-access PDFs)</option>
                    <option value="core">CORE (open-access repositories)</option>
                    <option value="europe_pmc">Europe PMC (biomedical XML/PDF)</option>
                    <option value="crossref">Crossref (DOI metadata)</option>
                    <option value="semantic_scholar">Semantic Scholar</option>
                  </select>
                </div>

                <div style={{ display: 'grid', gridTemplateColumns: '1fr 1fr', gap: 8 }}>
                  <div>
                    <label className="form-label" htmlFor="disc-year-from">
                      Year from
                    </label>
                    <input
                      id="disc-year-from"
                      type="number"
                      min={1900}
                      max={2100}
                      className="input"
                      value={discYearFrom}
                      onChange={(e) => setDiscYearFrom(e.target.value)}
                      placeholder="2015"
                    />
                  </div>
                  <div>
                    <label className="form-label" htmlFor="disc-year-to">
                      Year to
                    </label>
                    <input
                      id="disc-year-to"
                      type="number"
                      min={1900}
                      max={2100}
                      className="input"
                      value={discYearTo}
                      onChange={(e) => setDiscYearTo(e.target.value)}
                      placeholder="2026"
                    />
                  </div>
                </div>

                <div>
                  <label className="form-label" htmlFor="disc-sort">
                    Sort by
                  </label>
                  <select
                    id="disc-sort"
                    className="select"
                    value={discSort}
                    onChange={(e) => setDiscSort(e.target.value)}
                  >
                    <option value="relevance">Relevance</option>
                    <option value="year">Publication year (newest)</option>
                  </select>
                </div>
              </div>

              <div style={{ marginTop: 12 }}>
                <label className="checkbox-label">
                  <input
                    type="checkbox"
                    checked={discOpenAccess}
                    onChange={(e) => setDiscOpenAccess(e.target.checked)}
                  />
                  Open-access papers only
                </label>
              </div>
            </form>
          </section>

          {discError && (
            <div className="notice notice-error" role="alert">
              {discError}
            </div>
          )}

          {discResult && (
            <div>
              <div className="repo-toolbar">
                <div style={{ fontSize: '0.84rem', color: 'var(--text-secondary)' }}>
                  Discovered <strong>{discResult.discovered_count}</strong> deduplicated papers
                  (from {discResult.total_raw_candidates} raw candidates across{' '}
                  {(discResult.providers_searched || []).map((p) => PROVIDER_LABELS[p] || p).join(', ')}
                  ) · Page {discResult.page}
                  {discResult.estimated_catalog_total > 0 && (
                    <> · Global catalog estimate: {discResult.estimated_catalog_total.toLocaleString()}</>
                  )}
                </div>

                <div style={{ display: 'flex', gap: 6 }}>
                  <button
                    type="button"
                    className="btn btn-secondary btn-sm"
                    disabled={discLoading || discPage <= 1}
                    onClick={() => runDiscover(discPage - 1)}
                  >
                    Previous
                  </button>
                  <button
                    type="button"
                    className="btn btn-secondary btn-sm"
                    disabled={discLoading || (discResult.papers || []).length === 0}
                    onClick={() => runDiscover(discPage + 1)}
                  >
                    Next
                  </button>
                </div>
              </div>

              {discResult.incomplete && (discResult.warnings || []).length > 0 && (
                <div className="notice" role="status">
                  <strong>Partial results:</strong> {discResult.warnings.join(' · ')}
                </div>
              )}

              {(discResult.papers || []).length === 0 ? (
                <div className="panel-tight">
                  <p style={{ margin: 0, color: 'var(--text-secondary)' }}>
                    No academic papers matched the current query and filters.
                  </p>
                </div>
              ) : (
                <div>
                  {(discResult.papers || []).map((paper, idx) => {
                    const key = paper.doi || paper.openalex_id || paper.arxiv_id || `${idx}-${paper.title}`;
                    const override = statusOverrides[key];
                    const currentStatus = override?.status || paper.indexing_status || 'metadata_only';
                    const badge = getStatusInfo(currentStatus);
                    const isBusy = currentStatus === 'downloading' || currentStatus === 'extracting_text';
                    const isIndexed = currentStatus === 'indexed';
                    const canImport = !isIndexed && !isBusy && (paper.full_text_available || paper.pdf_url || paper.arxiv_id || paper.doi);
                    const authorList = paper.authors || [];
                    const authorStr =
                      authorList.length === 0
                        ? 'Unknown author'
                        : authorList.length <= 4
                        ? authorList.join(', ')
                        : `${authorList.slice(0, 4).join(', ')} et al.`;
                    const absText = paper.abstract || '';
                    const isExpanded = !!expandedAbs[key];
                    const shortAbs =
                      absText.length > 260 && !isExpanded ? `${absText.slice(0, 260)}…` : absText;

                    return (
                      <article key={key} className="discover-card">
                        <div className="discover-card-head">
                          <div style={{ minWidth: 0 }}>
                            <h3 className="discover-title">{paper.title}</h3>
                            <div className="discover-meta">
                              <span>{authorStr}</span>
                              {paper.year && <span>· {paper.year}</span>}
                              {paper.venue && <span>· {paper.venue}</span>}
                              <span>· Provider: {PROVIDER_LABELS[paper.provider] || paper.provider}</span>
                            </div>
                          </div>
                          <div style={{ display: 'flex', flexDirection: 'column', alignItems: 'flex-end', gap: 5, flexShrink: 0 }}>
                            <span className={`status-badge ${badge.cls}`}>{badge.text}</span>
                            <span style={{ fontSize: '0.75rem', color: 'var(--text-secondary)' }}>
                              {paper.open_access ? 'Open access' : 'Access varies / closed'}
                            </span>
                          </div>
                        </div>

                        {absText && (
                          <p className="discover-abstract">
                            {shortAbs}{' '}
                            {absText.length > 260 && (
                              <button
                                type="button"
                                className="link-btn"
                                style={{ fontSize: '0.8rem' }}
                                onClick={() =>
                                  setExpandedAbs((prev) => ({ ...prev, [key]: !prev[key] }))
                                }
                              >
                                {isExpanded ? 'Show less' : 'Show more'}
                              </button>
                            )}
                          </p>
                        )}

                        {override?.note && (
                          <div style={{ fontSize: '0.8rem', color: 'var(--text-secondary)', marginTop: 8 }}>
                            {override.note}
                          </div>
                        )}

                        <div className="discover-footer">
                          <div style={{ display: 'flex', flexWrap: 'wrap', gap: '4px 12px', color: 'var(--text-secondary)' }}>
                            {paper.doi && <span className="mono">DOI: {paper.doi}</span>}
                            {paper.arxiv_id && <span className="mono">arXiv: {paper.arxiv_id}</span>}
                            {paper.landing_url && (
                              <a href={paper.landing_url} target="_blank" rel="noopener noreferrer">
                                Original paper
                              </a>
                            )}
                            {paper.pdf_url && (
                              <a href={paper.pdf_url} target="_blank" rel="noopener noreferrer">
                                OA PDF
                              </a>
                            )}
                          </div>

                          <div>
                            {isIndexed ? (
                              <span style={{ fontSize: '0.8rem', color: 'var(--accent)', fontWeight: 600 }}>
                                Locally indexed
                              </span>
                            ) : (
                              <button
                                type="button"
                                className="btn btn-secondary btn-sm"
                                disabled={!canImport}
                                onClick={() => handleImportDiscovered(paper, key)}
                              >
                                {isBusy
                                  ? badge.text + '…'
                                  : paper.full_text_available
                                  ? 'Import & index full text'
                                  : 'Check OA & import'}
                              </button>
                            )}
                          </div>
                        </div>
                      </article>
                    );
                  })}
                </div>
              )}
            </div>
          )}
        </div>
      )}
    </div>
  );
}
