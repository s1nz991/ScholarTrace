import React, { useEffect, useMemo, useState } from 'react';
import { fetchHistoryAnalytics } from '../services/api';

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

function formatAxisDate(isoString) {
  if (!isoString) return '';
  const d = new Date(isoString);
  if (Number.isNaN(d.getTime())) return isoString.slice(0, 10);
  return d.toLocaleDateString(undefined, { month: 'short', day: 'numeric' });
}

function deriveAnalyticsFromReports(reports) {
  if (!reports || reports.length === 0) {
    return {
      total_reports: 0,
      average_similarity_percent: 0,
      highest_similarity: null,
      lowest_similarity: null,
      timeline: [],
      frequently_matched_sources: [],
    };
  }
  const sorted = [...reports].sort((a, b) =>
    String(a.created_at || '').localeCompare(String(b.created_at || ''))
  );
  let sum = 0;
  let hi = sorted[0];
  let lo = sorted[0];
  for (const r of sorted) {
    const val = Number(r.overall_similarity || 0);
    sum += val;
    if (val > Number(hi.overall_similarity || 0)) hi = r;
    if (val < Number(lo.overall_similarity || 0)) lo = r;
  }
  return {
    total_reports: sorted.length,
    average_similarity_percent: Number((sum / sorted.length).toFixed(2)),
    highest_similarity: {
      percent: Number(hi.overall_similarity || 0),
      report_id: hi.id,
      submission_title: hi.submission_title,
      created_at: hi.created_at,
    },
    lowest_similarity: {
      percent: Number(lo.overall_similarity || 0),
      report_id: lo.id,
      submission_title: lo.submission_title,
      created_at: lo.created_at,
    },
    timeline: sorted.map((r) => ({
      report_id: r.id,
      submission_title: r.submission_title,
      submission_format: r.submission_format,
      overall_similarity: Number(r.overall_similarity || 0),
      exact_similarity: Number(r.exact_similarity || 0),
      additional_approx_similarity: Number(r.additional_approx_similarity || 0),
      source_count: r.source_count ?? 0,
      created_at: r.created_at,
    })),
    frequently_matched_sources: [],
  };
}

export default function HistoryPage({ reports = [], onOpenReport, onNavigate }) {
  const [serverAnalytics, setServerAnalytics] = useState(null);
  const [showTimelineTable, setShowTimelineTable] = useState(false);

  useEffect(() => {
    let active = true;
    fetchHistoryAnalytics()
      .then((data) => {
        if (active && data && typeof data.total_reports === 'number') {
          setServerAnalytics(data);
        }
      })
      .catch(() => {
        // Fallback to prop-derived analytics if endpoint is mocked or offline
      });
    return () => {
      active = false;
    };
  }, [reports.length]);

  const analytics = useMemo(() => {
    if (serverAnalytics && serverAnalytics.total_reports >= reports.length) {
      return serverAnalytics;
    }
    return deriveAnalyticsFromReports(reports);
  }, [serverAnalytics, reports]);

  const timeline = analytics.timeline || [];
  const freqSources = analytics.frequently_matched_sources || [];

  // SVG chart layout
  const chartW = 680;
  const chartH = 190;
  const padL = 42;
  const padR = 20;
  const padT = 18;
  const padB = 34;
  const plotW = chartW - padL - padR;
  const plotH = chartH - padT - padB;

  const points = useMemo(() => {
    if (timeline.length === 0) return [];
    return timeline.map((pt, idx) => {
      const x =
        timeline.length === 1
          ? padL + plotW / 2
          : padL + (idx / (timeline.length - 1)) * plotW;
      const pct = Math.max(0, Math.min(100, Number(pt.overall_similarity || 0)));
      const y = padT + plotH - (pct / 100) * plotH;
      return { ...pt, x, y, pct };
    });
  }, [timeline, plotW, plotH]);

  const polylineStr = points.map((p) => `${p.x.toFixed(1)},${p.y.toFixed(1)}`).join(' ');

  return (
    <div className="page-narrow">
      <div className="page-header">
        <div>
          <h1 className="page-title">History</h1>
          <p className="page-subtitle">
            Saved similarity reports and aggregate analytics across analyzed documents.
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

      {reports.length === 0 && analytics.total_reports === 0 ? (
        <div className="panel" data-testid="empty-history-state">
          <h2 className="section-heading" style={{ marginBottom: 6 }}>
            No report history yet
          </h2>
          <p style={{ margin: 0, color: 'var(--text-secondary)' }}>
            No saved reports yet. Submit a document on the{' '}
            <button
              type="button"
              className="link-btn"
              onClick={() => onNavigate('dashboard')}
            >
              New analysis
            </button>{' '}
            page to generate a similarity report and populate report history analytics.
          </p>
        </div>
      ) : (
        <>
          {/* Report History Analytics Summary KPIs */}
          <section
            className="kpi-grid history-kpi-grid"
            aria-label="Report history summary metrics"
            data-testid="history-analytics-kpis"
          >
            <div className="kpi-card">
              <div className="kpi-label">Total analyzed documents</div>
              <div className="kpi-value">{analytics.total_reports}</div>
            </div>
            <div className="kpi-card">
              <div className="kpi-label">Average similarity</div>
              <div className="kpi-value">
                {Number(analytics.average_similarity_percent || 0).toFixed(2)}%
              </div>
            </div>
            <div className="kpi-card">
              <div className="kpi-label">Highest similarity</div>
              <div className="kpi-value">
                {analytics.highest_similarity
                  ? `${Number(analytics.highest_similarity.percent).toFixed(2)}%`
                  : '—'}
              </div>
              {analytics.highest_similarity && (
                <button
                  type="button"
                  className="link-btn kpi-link"
                  onClick={() => onOpenReport(analytics.highest_similarity.report_id)}
                  title={analytics.highest_similarity.submission_title}
                >
                  {analytics.highest_similarity.submission_title}
                </button>
              )}
            </div>
            <div className="kpi-card">
              <div className="kpi-label">Lowest similarity</div>
              <div className="kpi-value">
                {analytics.lowest_similarity
                  ? `${Number(analytics.lowest_similarity.percent).toFixed(2)}%`
                  : '—'}
              </div>
              {analytics.lowest_similarity && (
                <button
                  type="button"
                  className="link-btn kpi-link"
                  onClick={() => onOpenReport(analytics.lowest_similarity.report_id)}
                  title={analytics.lowest_similarity.submission_title}
                >
                  {analytics.lowest_similarity.submission_title}
                </button>
              )}
            </div>
          </section>

          {/* Similarity Over Time Chart */}
          <section className="panel" style={{ marginBottom: 20 }} aria-labelledby="trend-heading">
            <div className="section-header">
              <div>
                <h2 id="trend-heading" className="section-heading">
                  Similarity over time
                </h2>
                <p className="analytics-sub">
                  {timeline.length === 1
                    ? 'Single saved report recorded. Analyze additional documents to observe trends over time.'
                    : `Chronological similarity percentages across ${timeline.length} saved reports.`}
                </p>
              </div>
              <button
                type="button"
                className="link-btn"
                style={{ fontSize: '0.8rem' }}
                onClick={() => setShowTimelineTable((v) => !v)}
              >
                {showTimelineTable ? 'Hide data table' : 'View data table'}
              </button>
            </div>

            <div className="trend-chart-wrap">
              <svg
                viewBox={`0 0 ${chartW} ${chartH}`}
                className="trend-svg"
                role="img"
                aria-label={`Similarity percentage over time across ${timeline.length} saved reports`}
              >
                <title>Similarity Percentage Over Time</title>
                {[0, 25, 50, 75, 100].map((tick) => {
                  const y = padT + plotH - (tick / 100) * plotH;
                  return (
                    <g key={tick}>
                      <line
                        x1={padL}
                        y1={y}
                        x2={chartW - padR}
                        y2={y}
                        stroke={tick === 0 ? '#CCCCCC' : '#EAECEA'}
                        strokeDasharray={tick === 0 ? undefined : '3 3'}
                      />
                      <text x={padL - 8} y={y + 3} textAnchor="end" fontSize="10" fill="#666666">
                        {tick}%
                      </text>
                    </g>
                  );
                })}

                {points.length > 1 && (
                  <polyline
                    fill="none"
                    stroke="#243E35"
                    strokeWidth="2"
                    points={polylineStr}
                  />
                )}

                {points.map((pt, idx) => {
                  const showLabel =
                    points.length <= 8 ||
                    idx === 0 ||
                    idx === points.length - 1 ||
                    idx % Math.ceil(points.length / 6) === 0;
                  return (
                    <g
                      key={pt.report_id || idx}
                      style={{ cursor: 'pointer' }}
                      onClick={() => onOpenReport(pt.report_id)}
                    >
                      <circle cx={pt.x} cy={pt.y} r="4.5" fill="#243E35" stroke="#FFFFFF" strokeWidth="1.5">
                        <title>
                          {pt.submission_title}: {pt.pct.toFixed(2)}% ({formatDate(pt.created_at)})
                        </title>
                      </circle>
                      {points.length === 1 && (
                        <text
                          x={pt.x}
                          y={pt.y - 10}
                          textAnchor="middle"
                          fontSize="11"
                          fontWeight="600"
                          fill="#243E35"
                        >
                          {pt.pct.toFixed(1)}%
                        </text>
                      )}
                      {showLabel && (
                        <text
                          x={pt.x}
                          y={chartH - 10}
                          textAnchor="middle"
                          fontSize="9.5"
                          fill="#666666"
                        >
                          {formatAxisDate(pt.created_at)}
                        </text>
                      )}
                    </g>
                  );
                })}
              </svg>
            </div>

            {showTimelineTable && (
              <div className="table-wrap" style={{ marginTop: 12 }}>
                <table className="data-table">
                  <thead>
                    <tr>
                      <th>Date</th>
                      <th>Document</th>
                      <th className="col-num">Overall</th>
                      <th className="col-num">Exact</th>
                      <th className="col-num">Modified</th>
                    </tr>
                  </thead>
                  <tbody>
                    {timeline.map((pt) => (
                      <tr key={pt.report_id}>
                        <td style={{ whiteSpace: 'nowrap', color: 'var(--text-secondary)' }}>
                          {formatDate(pt.created_at)}
                        </td>
                        <td>{pt.submission_title}</td>
                        <td className="col-num">{Number(pt.overall_similarity).toFixed(2)}%</td>
                        <td className="col-num">{Number(pt.exact_similarity).toFixed(2)}%</td>
                        <td className="col-num">
                          +{Number(pt.additional_approx_similarity).toFixed(2)}%
                        </td>
                      </tr>
                    ))}
                  </tbody>
                </table>
              </div>
            )}
          </section>

          {/* Frequently Matched Sources */}
          {freqSources.length > 0 && (
            <section className="panel" style={{ marginBottom: 20 }} aria-labelledby="freq-sources-heading">
              <div className="section-header">
                <h2 id="freq-sources-heading" className="section-heading">
                  Frequently matched sources
                </h2>
              </div>
              <div className="table-wrap">
                <table className="data-table" data-testid="frequently-matched-sources-table">
                  <thead>
                    <tr>
                      <th>Source paper</th>
                      <th className="col-num">Reports matched</th>
                      <th className="col-num">Total matched words</th>
                      <th className="col-num">Avg. similarity</th>
                    </tr>
                  </thead>
                  <tbody>
                    {freqSources.map((src) => (
                      <tr key={src.doc_id}>
                        <td>
                          <div style={{ fontWeight: 500 }}>
                            {src.source_url ? (
                              <a href={src.source_url} target="_blank" rel="noopener noreferrer">
                                {src.title}
                              </a>
                            ) : (
                              src.title
                            )}
                          </div>
                          {src.doi && (
                            <div className="mono" style={{ fontSize: '0.76rem', color: 'var(--text-secondary)' }}>
                              DOI: {src.doi}
                            </div>
                          )}
                        </td>
                        <td className="col-num" style={{ fontWeight: 600 }}>
                          {src.matched_report_count}
                        </td>
                        <td className="col-num">
                          {Number(src.total_matched_words || 0).toLocaleString()}
                        </td>
                        <td className="col-num">
                          {Number(src.average_similarity_percent || 0).toFixed(2)}%
                        </td>
                      </tr>
                    ))}
                  </tbody>
                </table>
              </div>
            </section>
          )}

          {/* Saved Reports Table */}
          <div className="section-header">
            <h2 className="section-heading">Saved reports ({reports.length})</h2>
          </div>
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
        </>
      )}
    </div>
  );
}
