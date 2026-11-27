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

export async function analyzeSubmission(formData) {
  const resp = await fetch(`${API_BASE}/analyze`, {
    method: 'POST',
    body: formData,
  });
  return handleResponse(resp);
}

export async function fetchRecentReports(limit = 15) {
  const resp = await fetch(`${API_BASE}/reports?limit=${limit}`);
  return handleResponse(resp);
}

export async function fetchReport(reportId) {
  const resp = await fetch(`${API_BASE}/reports/${encodeURIComponent(reportId)}`);
  return handleResponse(resp);
}

export function getExportReportUrl(reportId) {
  return `${API_BASE}/reports/${encodeURIComponent(reportId)}/export`;
}

export async function traceAlgorithms(payload) {
  const resp = await fetch(`${API_BASE}/algorithms/trace`, {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify(payload),
  });
  return handleResponse(resp);
}
