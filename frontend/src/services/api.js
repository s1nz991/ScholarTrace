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

export async function fetchReferences(search = '') {
  const qs = search.trim() ? `?search=${encodeURIComponent(search.trim())}` : '';
  const resp = await fetch(`${API_BASE}/references${qs}`);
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
