const API_BASE = '/api';

async function handleResponse(resp) {
  if (!resp.ok) {
    let message = `Request failed with status ${resp.status}`;
    try {
      const err = await resp.json();
      if (err && err.detail) {
        message = typeof err.detail === 'string' ? err.detail : JSON.stringify(err.detail);
      }
    } catch {
      // keep fallback message
    }
    throw new Error(message);
  }
  return resp.json();
}

export async function fetchHealth() {
  const resp = await fetch(`${API_BASE}/health`);
  return handleResponse(resp);
}

export async function fetchStats() {
  const resp = await fetch(`${API_BASE}/stats`);
  return handleResponse(resp);
}

export async function fetchReferences(search = '', options = {}) {
  const qs = new URLSearchParams();
  if (search && search.trim()) qs.set('search', search.trim());
  if (options.subject) qs.set('subject', options.subject);
  if (options.limit) qs.set('limit', String(options.limit));
  if (options.offset) qs.set('offset', String(options.offset));
  const qstr = qs.toString();
  const resp = await fetch(`${API_BASE}/references${qstr ? `?${qstr}` : ''}`);
  return handleResponse(resp);
}

export async function uploadReference(formData) {
  const resp = await fetch(`${API_BASE}/references/upload`, {
    method: 'POST',
    body: formData,
  });
  return handleResponse(resp);
}

export async function importReference(identifierOrUrl) {
  const resp = await fetch(`${API_BASE}/references/import`, {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify({ identifier_or_url: identifierOrUrl }),
  });
  return handleResponse(resp);
}

export async function deleteReference(paperId) {
  const resp = await fetch(`${API_BASE}/references/${encodeURIComponent(paperId)}`, {
    method: 'DELETE',
  });
  return handleResponse(resp);
}

export async function discoverPapers(params = {}) {
  const qs = new URLSearchParams();
  if (params.q) qs.set('q', params.q);
  if (params.field) qs.set('field', params.field);
  if (params.provider) qs.set('provider', params.provider);
  if (params.sort) qs.set('sort', params.sort);
  if (params.year_from) qs.set('year_from', String(params.year_from));
  if (params.year_to) qs.set('year_to', String(params.year_to));
  if (params.open_access) qs.set('open_access', 'true');
  if (params.page) qs.set('page', String(params.page));
  if (params.per_page) qs.set('per_page', String(params.per_page));
  const resp = await fetch(`${API_BASE}/discover/search?${qs.toString()}`);
  return handleResponse(resp);
}

export async function fetchDiscoverProviders() {
  const resp = await fetch(`${API_BASE}/discover/providers`);
  return handleResponse(resp);
}

export async function importDiscoveredPaper(paperPayload) {
  const resp = await fetch(`${API_BASE}/discover/import`, {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify(paperPayload),
  });
  const data = await resp.json().catch(() => ({}));
  if (!resp.ok) {
    const err = new Error(data.detail || data.message || `Import failed (${resp.status})`);
    err.indexing_status = data.indexing_status || 'import_failed';
    throw err;
  }
  return data;
}

export async function startUnifiedAnalysis(formData) {
  const resp = await fetch(`${API_BASE}/analyze/unified`, {
    method: 'POST',
    body: formData,
  });
  return handleResponse(resp);
}

export async function analyzeSubmission(formData) {
  const resp = await fetch(`${API_BASE}/analyze`, {
    method: 'POST',
    body: formData,
  });
  return handleResponse(resp);
}

export async function startOnlineAnalysis(formData) {
  const resp = await fetch(`${API_BASE}/analyze/online`, {
    method: 'POST',
    body: formData,
  });
  return handleResponse(resp);
}

export async function fetchOnlineAnalysisJob(jobId) {
  const resp = await fetch(`${API_BASE}/analyze/jobs/${encodeURIComponent(jobId)}`);
  return handleResponse(resp);
}

export async function cancelOnlineAnalysisJob(jobId) {
  const resp = await fetch(`${API_BASE}/analyze/jobs/${encodeURIComponent(jobId)}/cancel`, {
    method: 'POST',
  });
  return handleResponse(resp);
}

export const fetchAnalysisJob = fetchOnlineAnalysisJob;
export const cancelAnalysisJob = cancelOnlineAnalysisJob;

export async function fetchRecentReports(limit = 15) {
  const resp = await fetch(`${API_BASE}/reports?limit=${limit}`);
  return handleResponse(resp);
}

export async function fetchHistoryAnalytics() {
  const resp = await fetch(`${API_BASE}/reports/analytics`);
  return handleResponse(resp);
}

export async function fetchReport(reportId) {
  const resp = await fetch(`${API_BASE}/reports/${encodeURIComponent(reportId)}`);
  return handleResponse(resp);
}

export function getExportReportUrl(reportId) {
  return `${API_BASE}/reports/${encodeURIComponent(reportId)}/export`;
}

export async function fetchBulkMeta() {
  const resp = await fetch(`${API_BASE}/bulk-import/meta`);
  return handleResponse(resp);
}

export async function fetchBulkStatus(jobId = '') {
  const qs = jobId ? `?job_id=${encodeURIComponent(jobId)}` : '';
  const resp = await fetch(`${API_BASE}/bulk-import/status${qs}`);
  return handleResponse(resp);
}

export async function fetchBulkJobs() {
  const resp = await fetch(`${API_BASE}/bulk-import/jobs`);
  return handleResponse(resp);
}

export async function startBulkImport(payload) {
  const resp = await fetch(`${API_BASE}/bulk-import/start`, {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify(payload),
  });
  return handleResponse(resp);
}

export async function pauseBulkImport(jobId = '') {
  const resp = await fetch(`${API_BASE}/bulk-import/pause`, {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify(jobId ? { job_id: jobId } : {}),
  });
  return handleResponse(resp);
}

export async function resumeBulkImport(jobId = '') {
  const resp = await fetch(`${API_BASE}/bulk-import/resume`, {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify(jobId ? { job_id: jobId } : {}),
  });
  return handleResponse(resp);
}

export async function cancelBulkImport(jobId = '') {
  const resp = await fetch(`${API_BASE}/bulk-import/cancel`, {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify(jobId ? { job_id: jobId } : {}),
  });
  return handleResponse(resp);
}
