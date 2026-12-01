import React from 'react';

function formatDate(isoString) {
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

export default function HistoryPage({ reports = [], onOpenReport, onNavigate }) {
  return (
    <div className="page-narrow">
      <div className="page-header">
        <div>
          <h1 className="page-title">History</h1>
          <p className="page-subtitle">
            Saved similarity reports from previous document checks.
          </p>
        </div>
        <button
          type="button"
          className="btn btn-primary"
          onClick={() => onNavigate('dashboard')}
        >
          New analysis
        </button>
      </div>

      {reports.length === 0 ? (
        <div className="panel">
          <p style={{ margin: 0, color: 'var(--text-secondary)' }}>
            No saved reports yet. Submit a document on the{' '}
            <button
              type="button"
              className="link-btn"
              onClick={() => onNavigate('dashboard')}
            >
              New analysis
            </button>{' '}
            page to generate a similarity report.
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
                <th className="col-num">Matching sources</th>
                <th className="col-action">Report</th>
              </tr>
            </thead>
            <tbody>
              {reports.map((rep) => (
                <tr key={rep.id}>
                  <td>
                    <div style={{ fontWeight: 600 }}>{rep.submission_title}</div>
                    {rep.submission_format && (
                      <div style={{ fontSize: '0.78rem', color: 'var(--text-secondary)' }}>
                        {rep.submission_format.toUpperCase()}
                      </div>
                    )}
                  </td>
                  <td style={{ color: 'var(--text-secondary)', whiteSpace: 'nowrap' }}>
                    {formatDate(rep.created_at)}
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
                      Open report
                    </button>
                  </td>
                </tr>
              ))}
            </tbody>
          </table>
        </div>
      )}
    </div>
  );
}
