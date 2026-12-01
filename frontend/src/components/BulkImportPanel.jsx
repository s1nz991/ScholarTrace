import React, { useEffect, useState } from 'react';
import {
  cancelBulkImport,
  fetchBulkMeta,
  fetchBulkStatus,
  pauseBulkImport,
  resumeBulkImport,
  startBulkImport,
} from '../services/api';

const DEFAULT_SUBJECTS = [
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

const DEFAULT_PROVIDERS = [
  { id: 'arxiv', name: 'arXiv', enabled: true },
  { id: 'openalex', name: 'OpenAlex', enabled: true },
  { id: 'core', name: 'CORE', enabled: true },
  { id: 'europe_pmc', name: 'Europe PMC', enabled: true },
  { id: 'crossref', name: 'Crossref', enabled: true },
  { id: 'semantic_scholar', name: 'Semantic Scholar', enabled: false },
];

const TARGET_PRESETS = [100, 500, 1000, 5000, 10000];

function formatBytesMB(bytes) {
  if (!bytes || bytes <= 0) return '0.0 MB';
  const mb = bytes / (1024 * 1024);
  return mb >= 1024 ? `${(mb / 1024).toFixed(2)} GB` : `${mb.toFixed(1)} MB`;
}

function formatDuration(sec) {
  if (sec === null || sec === undefined || sec < 0 || Number.isNaN(sec)) return 'Estimating…';
  const s = Math.round(sec);
  if (s < 60) return `${s}s`;
  const m = Math.floor(s / 60);
  const rs = s % 60;
  if (m < 60) return `${m}m ${rs}s`;
  const h = Math.floor(m / 60);
  const rm = m % 60;
  return `${h}h ${rm}m`;
}

export default function BulkImportPanel({ onCorpusChanged }) {
  const [meta, setMeta] = useState(null);
  const [statusData, setStatusData] = useState(null);
  const [targetCount, setTargetCount] = useState(1000);
  const [selectedSubjects, setSelectedSubjects] = useState(DEFAULT_SUBJECTS.map((s) => s.id));
  const [selectedProviders, setSelectedProviders] = useState([
    'arxiv',
    'openalex',
    'core',
    'europe_pmc',
    'crossref',
  ]);
  const [busyAction, setBusyAction] = useState('');
  const [error, setError] = useState('');

  async function refreshStatus() {
    try {
      const st = await fetchBulkStatus();
      setStatusData(st);
      if (st?.job?.running === false && st?.job?.indexed_count > 0) {
        onCorpusChanged?.();
      }
      return st;
    } catch {
      return null;
    }
  }

  useEffect(() => {
    let active = true;
    fetchBulkMeta()
      .then((m) => {
        if (!active) return;
        setMeta(m);
        if (Array.isArray(m?.subjects) && m.subjects.length > 0) {
          setSelectedSubjects(m.subjects.map((s) => s.id));
        }
      })
      .catch(() => {});

    fetchBulkStatus()
      .then((st) => {
        if (active) setStatusData(st);
      })
      .catch(() => {});

    return () => {
      active = false;
    };
  }, []);

  const job = statusData?.job || null;
  const isRunning = Boolean(job?.running || job?.status === 'running');
  const canResume = Boolean(
    job && !isRunning && (job.status === 'paused' || job.status === 'interrupted')
  );

  useEffect(() => {
    if (!isRunning) return undefined;
    const timer = setInterval(async () => {
      const st = await fetchBulkStatus(job?.job_id || '').catch(() => null);
      if (st) {
        setStatusData(st);
        onCorpusChanged?.();
      }
    }, 1500);
    return () => clearInterval(timer);
  }, [isRunning, job?.job_id]);

  const subjectsList = meta?.subjects?.length ? meta.subjects : DEFAULT_SUBJECTS;
  const providersList = (meta?.providers?.length ? meta.providers : DEFAULT_PROVIDERS).filter(
    (p) => p.id !== 'unpaywall'
  );
  const presets = meta?.preset_targets?.length ? meta.preset_targets : TARGET_PRESETS;

  function toggleSubject(id) {
    setSelectedSubjects((prev) =>
      prev.includes(id) ? prev.filter((x) => x !== id) : [...prev, id]
    );
  }

  function toggleProvider(id) {
    setSelectedProviders((prev) =>
      prev.includes(id) ? prev.filter((x) => x !== id) : [...prev, id]
    );
  }

  async function handleStart() {
    setError('');
    if (selectedSubjects.length === 0) {
      setError('Select at least one academic discipline.');
      return;
    }
    if (selectedProviders.length === 0) {
      setError('Select at least one academic provider.');
      return;
    }
    setBusyAction('start');
    try {
      const st = await startBulkImport({
        target_count: Number(targetCount),
        subjects: selectedSubjects,
        providers: selectedProviders,
      });
      setStatusData(st);
    } catch (err) {
      setError(err.message || 'Failed to start bulk import.');
    } finally {
      setBusyAction('');
    }
  }

  async function handlePause() {
    setError('');
    setBusyAction('pause');
    try {
      const st = await pauseBulkImport(job?.job_id || '');
      setStatusData(st);
    } catch (err) {
      setError(err.message || 'Failed to pause bulk import.');
    } finally {
      setBusyAction('');
    }
  }

  async function handleResume() {
    setError('');
    setBusyAction('resume');
    try {
      const st = await resumeBulkImport(job?.job_id || '');
      setStatusData(st);
    } catch (err) {
      setError(err.message || 'Failed to resume bulk import.');
    } finally {
      setBusyAction('');
    }
  }

  async function handleCancel() {
    setError('');
    setBusyAction('cancel');
    try {
      const st = await cancelBulkImport(job?.job_id || '');
      setStatusData(st);
      onCorpusChanged?.();
    } catch (err) {
      setError(err.message || 'Failed to cancel bulk import.');
    } finally {
      setBusyAction('');
    }
  }

  const storage = statusData?.storage || meta?.storage || null;
  const repoStats = statusData?.repo_stats || null;

  const target = job?.target_count || targetCount || 1;
  const downloadedCount = job?.downloaded_count || 0;
  const indexedCount = job?.indexed_count || 0;
  const failedCount = job?.failed_count || 0;
  const duplicateCount = job?.duplicate_count || 0;

  const downloadPct = Math.min(100, Math.round((downloadedCount / Math.max(1, target)) * 100));
  const indexPct = Math.min(100, Math.round((indexedCount / Math.max(1, target)) * 100));

  return (
    <div data-testid="bulk-import-section">
      <div className="notice" style={{ marginBottom: 16 }}>
        <strong>Resumable full-text bulk importer:</strong> Discovers and downloads legally
        accessible open-access papers across integrated providers, extracts full text, and
        incrementally indexes fingerprints in SQLite. Metadata-only records are never counted as
        indexed papers. Normal similarity analysis remains available while imports run in the
        background.
      </div>

      {error && (
        <div className="notice notice-error" role="alert">
          {error}
        </div>
      )}

      {job && job.status === 'interrupted' && (
        <div className="notice" role="status" style={{ borderLeft: '3px solid var(--accent)' }}>
          <strong>Checkpoint recovered:</strong> Job <code className="mono">{job.job_id}</code> was
          interrupted at {job.indexed_count} / {job.target_count} indexed papers. Click{' '}
          <strong>Resume</strong> to continue without re-downloading previously processed papers.
        </div>
      )}

      {/* Configuration Panel */}
      <section className="panel" style={{ marginBottom: 18 }}>
        <div className="section-header">
          <h2 className="section-heading">Bulk import configuration</h2>
          {job && (
            <span className={`status-badge ${isRunning ? 'busy' : job.status === 'completed' ? 'indexed' : ''}`}>
              {job.status}
            </span>
          )}
        </div>

        {/* Target Paper Count */}
        <div className="form-group">
          <label className="form-label" htmlFor="bulk-target-select">
            Target full-text paper count
          </label>
          <div style={{ display: 'flex', gap: 8, flexWrap: 'wrap', alignItems: 'center' }}>
            <select
              id="bulk-target-select"
              aria-label="Target paper count"
              className="select"
              style={{ maxWidth: 220 }}
              value={targetCount}
              disabled={isRunning}
              onChange={(e) => setTargetCount(Number(e.target.value))}
            >
              {presets.map((n) => (
                <option key={n} value={n}>
                  {n.toLocaleString()} papers
                </option>
              ))}
            </select>
            <span style={{ fontSize: '0.82rem', color: 'var(--text-secondary)' }}>
              Counts only verified full-text papers successfully extracted and indexed.
            </span>
          </div>
        </div>

        {/* Academic Disciplines */}
        <div className="form-group">
          <div style={{ display: 'flex', justifyContent: 'space-between', alignItems: 'center', marginBottom: 6 }}>
            <span className="form-label" style={{ margin: 0 }}>
              Academic disciplines ({selectedSubjects.length} / {subjectsList.length})
            </span>
            <div style={{ display: 'flex', gap: 10, fontSize: '0.8rem' }}>
              <button
                type="button"
                className="link-btn"
                disabled={isRunning}
                onClick={() => setSelectedSubjects(subjectsList.map((s) => s.id))}
              >
                Select all
              </button>
              <button
                type="button"
                className="link-btn"
                style={{ color: 'var(--text-secondary)' }}
                disabled={isRunning}
                onClick={() => setSelectedSubjects([])}
              >
                Clear
              </button>
            </div>
          </div>
          <div className="bulk-check-grid">
            {subjectsList.map((s) => (
              <label key={s.id} className="checkbox-label bulk-check-item">
                <input
                  type="checkbox"
                  checked={selectedSubjects.includes(s.id)}
                  disabled={isRunning}
                  onChange={() => toggleSubject(s.id)}
                />
                <span>{s.label}</span>
              </label>
            ))}
          </div>
        </div>

        {/* Providers */}
        <div className="form-group">
          <span className="form-label">Discovery &amp; full-text providers</span>
          <div className="bulk-check-grid">
            {providersList.map((p) => (
              <label key={p.id} className="checkbox-label bulk-check-item">
                <input
                  type="checkbox"
                  checked={selectedProviders.includes(p.id)}
                  disabled={isRunning}
                  onChange={() => toggleProvider(p.id)}
                />
                <span>
                  {p.name || p.id}
                  {p.requires_key && !p.enabled ? ' (API key optional/required)' : ''}
                </span>
              </label>
            ))}
          </div>
        </div>

        {/* Controls: Start / Pause / Resume / Cancel */}
        <div style={{ display: 'flex', gap: 10, flexWrap: 'wrap', marginTop: 14 }}>
          <button
            type="button"
            className="btn btn-primary"
            disabled={isRunning || busyAction !== ''}
            onClick={handleStart}
          >
            {busyAction === 'start' ? 'Starting…' : 'Start bulk import'}
          </button>
          <button
            type="button"
            className="btn btn-secondary"
            disabled={!isRunning || busyAction !== ''}
            onClick={handlePause}
          >
            {busyAction === 'pause' ? 'Pausing…' : 'Pause'}
          </button>
          <button
            type="button"
            className={`btn ${canResume ? 'btn-primary' : 'btn-secondary'}`}
            disabled={!canResume || busyAction !== ''}
            onClick={handleResume}
          >
            {busyAction === 'resume' ? 'Resuming…' : 'Resume'}
          </button>
          <button
            type="button"
            className="btn btn-secondary"
            disabled={(!isRunning && !canResume) || busyAction !== ''}
            onClick={handleCancel}
          >
            {busyAction === 'cancel' ? 'Cancelling…' : 'Cancel'}
          </button>
        </div>
      </section>

      {/* Live Progress & Resource Telemetry */}
      <section className="panel" aria-label="Bulk import progress and telemetry">
        <div className="section-header">
          <h2 className="section-heading">Import progress &amp; storage telemetry</h2>
          {job && (
            <span style={{ fontSize: '0.82rem', color: 'var(--text-secondary)' }}>
              Job <code className="mono">{job.job_id}</code>
              {isRunning && job.active_subject
                ? ` · ${job.active_subject} (${job.active_provider})`
                : ''}
            </span>
          )}
        </div>

        {/* Download Progress */}
        <div className="bulk-progress-block">
          <div className="bulk-progress-header">
            <span>Download progress</span>
            <strong>
              {downloadedCount.toLocaleString()} / {target.toLocaleString()} ({downloadPct}%)
            </strong>
          </div>
          <div className="progress-track" role="progressbar" aria-valuenow={downloadPct} aria-valuemin={0} aria-valuemax={100} aria-label="Download progress">
            <div className="progress-fill" style={{ width: `${downloadPct}%` }} />
          </div>
        </div>

        {/* Indexing Progress */}
        <div className="bulk-progress-block">
          <div className="bulk-progress-header">
            <span>Indexing progress</span>
            <strong>
              {indexedCount.toLocaleString()} / {target.toLocaleString()} ({indexPct}%)
            </strong>
          </div>
          <div className="progress-track" role="progressbar" aria-valuenow={indexPct} aria-valuemin={0} aria-valuemax={100} aria-label="Indexing progress">
            <div className="progress-fill progress-fill-index" style={{ width: `${indexPct}%` }} />
          </div>
        </div>

        {/* Core Counters Grid */}
        <div className="bulk-metrics-grid">
          <div className="bulk-metric-card">
            <div className="bulk-metric-label">Successfully indexed</div>
            <div className="bulk-metric-value">{indexedCount.toLocaleString()}</div>
          </div>
          <div className="bulk-metric-card">
            <div className="bulk-metric-label">Failed / unavailable</div>
            <div className="bulk-metric-value">{failedCount.toLocaleString()}</div>
          </div>
          <div className="bulk-metric-card">
            <div className="bulk-metric-label">Duplicates skipped</div>
            <div className="bulk-metric-value">{duplicateCount.toLocaleString()}</div>
          </div>
          <div className="bulk-metric-card">
            <div className="bulk-metric-label">Current storage usage</div>
            <div className="bulk-metric-value">
              {storage ? formatBytesMB(storage.total_storage_bytes) : '—'}
            </div>
            {storage && (
              <div className="bulk-metric-sub">
                DB {formatBytesMB(storage.db_size_bytes)} · RSS{' '}
                {(storage.process_rss_kb / 1024).toFixed(1)} MB
              </div>
            )}
          </div>
          <div className="bulk-metric-card">
            <div className="bulk-metric-label">Total indexed tokens</div>
            <div className="bulk-metric-value">
              {repoStats ? repoStats.total_tokens_indexed.toLocaleString() : '—'}
            </div>
            {repoStats && (
              <div className="bulk-metric-sub">
                {repoStats.total_papers.toLocaleString()} total local papers
              </div>
            )}
          </div>
          <div className="bulk-metric-card">
            <div className="bulk-metric-label">Unique fingerprints</div>
            <div className="bulk-metric-value">
              {repoStats ? repoStats.unique_fingerprints.toLocaleString() : '—'}
            </div>
            {repoStats && (
              <div className="bulk-metric-sub">
                {(repoStats.total_fingerprint_postings || 0).toLocaleString()} postings
              </div>
            )}
          </div>
          <div className="bulk-metric-card">
            <div className="bulk-metric-label">Observed throughput</div>
            <div className="bulk-metric-value">
              {job?.throughput_papers_per_min > 0
                ? `${job.throughput_papers_per_min.toFixed(1)} / min`
                : '—'}
            </div>
          </div>
          <div className="bulk-metric-card">
            <div className="bulk-metric-label">Estimated completion</div>
            <div className="bulk-metric-value">
              {job?.status === 'completed'
                ? 'Done'
                : isRunning
                ? formatDuration(job?.eta_seconds)
                : '—'}
            </div>
          </div>
        </div>

        {job?.last_error && (
          <div className="notice notice-error" style={{ marginTop: 14, marginBottom: 0 }}>
            {job.last_error}
          </div>
        )}

        {Array.isArray(job?.recent_events) && job.recent_events.length > 0 && (
          <div style={{ marginTop: 16 }}>
            <div className="form-label" style={{ marginBottom: 6 }}>
              Recent activity
            </div>
            <ul className="bulk-event-log">
              {job.recent_events.slice().reverse().map((ev, i) => (
                <li key={i}>{ev}</li>
              ))}
            </ul>
          </div>
        )}
      </section>
    </div>
  );
}
