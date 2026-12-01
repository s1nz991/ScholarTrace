import React, { useMemo, useState } from 'react';
import { getSourceColor } from './HighlightPalette';

const DONUT_COLORS = {
  exact: '#243E35',
  modified: '#9A7842',
  unmatched: '#E3E6E4',
};

function getHeatmapColor(percent) {
  if (percent <= 0) return '#F1F3F2';
  if (percent < 20) return '#D3E3DC';
  if (percent < 45) return '#9AC0B0';
  if (percent < 70) return '#518771';
  return '#243E35';
}

function getHeatmapTextColor(percent) {
  return percent >= 45 ? '#FFFFFF' : '#222222';
}

function deriveFallbackAnalytics(report) {
  const summary = report?.summary || {};
  const elig = Number(summary.eligible_query_tokens || 0);
  const exactTok = Number(summary.unique_exact_matched_tokens || 0);
  const modTok = Number(summary.unique_additional_approx_tokens || 0);
  const unmTok = Math.max(0, elig - exactTok - modTok);
  const exactPct = elig > 0 ? Number(((exactTok / elig) * 100).toFixed(2)) : 0;
  const modPct = elig > 0 ? Number(((modTok / elig) * 100).toFixed(2)) : 0;
  const unmPct = elig > 0 ? Number(Math.max(0, 100 - exactPct - modPct).toFixed(2)) : 0;

  const sources = (report?.ranked_sources || []).map((s) => ({
    rank: s.rank,
    color_index: s.color_index,
    doc_id: s.doc_id,
    title: s.title,
    matched_words: s.total_matched_tokens || 0,
    exact_matched_words: s.exact_matched_tokens || 0,
    modified_matched_words: s.additional_approx_tokens || 0,
    similarity_percent: s.total_similarity_percent || 0,
    unique_to_source_words: s.total_matched_tokens || 0,
    shared_with_other_sources_words: 0,
    exact_passage_count: s.exact_passage_count || 0,
    modified_passage_count: s.modified_passage_count || 0,
    source_url: s.source_url || null,
  }));

  const sumPct = Number(
    sources.reduce((acc, s) => acc + Number(s.similarity_percent || 0), 0).toFixed(2)
  );
  const overall = Number(summary.overall_similarity_percent || 0);

  return {
    similarity_distribution: {
      exact_tokens: exactTok,
      modified_tokens: modTok,
      unmatched_tokens: unmTok,
      eligible_tokens: elig,
      exact_percent: exactPct,
      modified_percent: modPct,
      unmatched_percent: unmPct,
      total_percent: elig > 0 ? 100 : 0,
      unmatched_note:
        'Unmatched content showed no qualifying lexical match against the compared papers; it does not prove originality.',
    },
    source_contributions: {
      sources,
      sum_of_source_percentages: sumPct,
      overall_deduplicated_percent: overall,
      overlapping_words: 0,
      has_overlap: sumPct > overall + 0.05,
      overlap_note:
        sumPct > overall + 0.05
          ? 'Multiple sources match overlapping passages in this document. Individual source percentages are NOT additive.'
          : 'No overlapping passages were detected across different matching sources in this report.',
    },
    heatmap_segments: [],
    paragraphs: [],
    document_analytics: {
      total_word_count: Number(summary.total_query_tokens || 0),
      eligible_word_count: elig,
      character_count: (report?.submitted_text || '').length,
      character_count_no_spaces: (report?.submitted_text || '').replace(/\s+/g, '').length,
      sentence_count: 0,
      paragraph_count: 0,
      unique_word_count: 0,
      average_sentence_length: 0,
      vocabulary_diversity: 0,
      vocabulary_diversity_percent: 0,
      distinct_matching_sources: sources.length,
      most_frequent_words: [],
      top_keywords: [],
      longest_verified_passage: null,
    },
  };
}

export default function ReportAnalytics({ report, onJumpToPassage }) {
  const analytics = useMemo(
    () => report?.analytics || deriveFallbackAnalytics(report),
    [report]
  );

  const [showDistTable, setShowDistTable] = useState(false);
  const [showSourceTable, setShowSourceTable] = useState(false);
  const [showHeatmapTable, setShowHeatmapTable] = useState(false);
  const [activeSegIdx, setActiveSegIdx] = useState(null);

  const dist = analytics.similarity_distribution || {};
  const srcContrib = analytics.source_contributions || { sources: [] };
  const sources = srcContrib.sources || [];
  const heatmap = analytics.heatmap_segments || [];
  const paragraphs = analytics.paragraphs || [];
  const docStats = analytics.document_analytics || {};

  const exactPct = Number(dist.exact_percent || 0);
  const modPct = Number(dist.modified_percent || 0);
  const unmPct = Number(dist.unmatched_percent || 0);
  const totalPct = Number(dist.total_percent || 0);

  // SVG Donut math (circumference = 2 * pi * r)
  const radius = 58;
  const circumference = 2 * Math.PI * radius;
  const exactDash = (exactPct / 100) * circumference;
  const modDash = (modPct / 100) * circumference;
  const unmDash = (unmPct / 100) * circumference;

  const maxSourceWords = useMemo(
    () => Math.max(1, ...sources.map((s) => Number(s.matched_words || 0))),
    [sources]
  );

  const maxKeywordCount = useMemo(
    () => Math.max(1, ...(docStats.top_keywords || []).map((k) => Number(k.count || 0))),
    [docStats]
  );

  const maxFreqCount = useMemo(
    () => Math.max(1, ...(docStats.most_frequent_words || []).map((w) => Number(w.count || 0))),
    [docStats]
  );

  const hoveredSeg =
    activeSegIdx != null && heatmap[activeSegIdx] ? heatmap[activeSegIdx] : null;

  return (
    <div className="analytics-stack" data-testid="report-analytics-view">
      {/* Row 1: Similarity Distribution (Donut) + Source Contribution (Horizontal Bar) */}
      <div className="analytics-grid-2">
        {/* A. Similarity Distribution */}
        <section className="panel" aria-labelledby="dist-heading">
          <div className="section-header">
            <h2 id="dist-heading" className="section-heading">
              Similarity distribution
            </h2>
            <button
              type="button"
              className="link-btn"
              style={{ fontSize: '0.8rem' }}
              onClick={() => setShowDistTable((v) => !v)}
            >
              {showDistTable ? 'Hide table' : 'View table'}
            </button>
          </div>

          <div className="donut-layout">
            <div className="donut-wrap">
              <svg
                viewBox="0 0 160 160"
                width="160"
                height="160"
                role="img"
                aria-label={`Similarity distribution: ${exactPct.toFixed(2)}% exact matching, ${modPct.toFixed(2)}% modified matching, ${unmPct.toFixed(2)}% unmatched content.`}
              >
                <title>Similarity Distribution Donut Chart</title>
                <circle
                  cx="80"
                  cy="80"
                  r={radius}
                  fill="none"
                  stroke="#EFEFEF"
                  strokeWidth="22"
                />
                {dist.eligible_tokens > 0 && (
                  <>
                    {/* Unmatched arc */}
                    <circle
                      cx="80"
                      cy="80"
                      r={radius}
                      fill="none"
                      stroke={DONUT_COLORS.unmatched}
                      strokeWidth="22"
                      strokeDasharray={`${unmDash} ${circumference}`}
                      strokeDashoffset={-(exactDash + modDash)}
                      transform="rotate(-90 80 80)"
                    />
                    {/* Modified arc */}
                    {modPct > 0 && (
                      <circle
                        cx="80"
                        cy="80"
                        r={radius}
                        fill="none"
                        stroke={DONUT_COLORS.modified}
                        strokeWidth="22"
                        strokeDasharray={`${modDash} ${circumference}`}
                        strokeDashoffset={-exactDash}
                        transform="rotate(-90 80 80)"
                      />
                    )}
                    {/* Exact arc */}
                    {exactPct > 0 && (
                      <circle
                        cx="80"
                        cy="80"
                        r={radius}
                        fill="none"
                        stroke={DONUT_COLORS.exact}
                        strokeWidth="22"
                        strokeDasharray={`${exactDash} ${circumference}`}
                        strokeDashoffset="0"
                        transform="rotate(-90 80 80)"
                      />
                    )}
                  </>
                )}
                <text
                  x="80"
                  y="76"
                  textAnchor="middle"
                  style={{ fontSize: '20px', fontWeight: 700, fill: '#222222' }}
                >
                  {(exactPct + modPct).toFixed(1)}%
                </text>
                <text
                  x="80"
                  y="94"
                  textAnchor="middle"
                  style={{ fontSize: '10.5px', fill: '#666666' }}
                >
                  matched
                </text>
              </svg>
            </div>

            <div className="donut-legend">
              <div className="legend-row">
                <span className="legend-dot" style={{ background: DONUT_COLORS.exact }} />
                <div className="legend-text">
                  <div className="legend-label">Exact matching content</div>
                  <div className="legend-sub">
                    {Number(dist.exact_tokens || 0).toLocaleString()} words
                  </div>
                </div>
                <strong className="legend-val" data-testid="dist-exact-pct">
                  {exactPct.toFixed(2)}%
                </strong>
              </div>

              <div className="legend-row">
                <span className="legend-dot" style={{ background: DONUT_COLORS.modified }} />
                <div className="legend-text">
                  <div className="legend-label">Modified matching content</div>
                  <div className="legend-sub">
                    {Number(dist.modified_tokens || 0).toLocaleString()} aligned words
                  </div>
                </div>
                <strong className="legend-val" data-testid="dist-modified-pct">
                  {modPct.toFixed(2)}%
                </strong>
              </div>

              <div className="legend-row">
                <span
                  className="legend-dot"
                  style={{ background: DONUT_COLORS.unmatched, border: '1px solid #CCCCCC' }}
                />
                <div className="legend-text">
                  <div className="legend-label">Unmatched content</div>
                  <div className="legend-sub">
                    {Number(dist.unmatched_tokens || 0).toLocaleString()} words
                  </div>
                </div>
                <strong className="legend-val" data-testid="dist-unmatched-pct">
                  {unmPct.toFixed(2)}%
                </strong>
              </div>

              <div className="legend-total">
                <span>Mutually exclusive total</span>
                <strong>{totalPct.toFixed(2)}%</strong>
              </div>
            </div>
          </div>

          <p className="analytics-note">
            {dist.unmatched_note ||
              'Unmatched content showed no qualifying lexical match against compared papers and does not prove originality.'}
          </p>

          {showDistTable && (
            <div className="table-wrap" style={{ marginTop: 12 }}>
              <table className="data-table">
                <thead>
                  <tr>
                    <th>Category</th>
                    <th className="col-num">Eligible words</th>
                    <th className="col-num">Share</th>
                  </tr>
                </thead>
                <tbody>
                  <tr>
                    <td>Exact matching content</td>
                    <td className="col-num">{Number(dist.exact_tokens || 0).toLocaleString()}</td>
                    <td className="col-num">{exactPct.toFixed(2)}%</td>
                  </tr>
                  <tr>
                    <td>Modified matching content</td>
                    <td className="col-num">{Number(dist.modified_tokens || 0).toLocaleString()}</td>
                    <td className="col-num">{modPct.toFixed(2)}%</td>
                  </tr>
                  <tr>
                    <td>Unmatched content (not proven original)</td>
                    <td className="col-num">{Number(dist.unmatched_tokens || 0).toLocaleString()}</td>
                    <td className="col-num">{unmPct.toFixed(2)}%</td>
                  </tr>
                </tbody>
              </table>
            </div>
          )}
        </section>

        {/* B. Source Contribution Horizontal Bar Chart */}
        <section className="panel" aria-labelledby="source-contrib-heading">
          <div className="section-header">
            <h2 id="source-contrib-heading" className="section-heading">
              Source contribution
            </h2>
            {sources.length > 0 && (
              <button
                type="button"
                className="link-btn"
                style={{ fontSize: '0.8rem' }}
                onClick={() => setShowSourceTable((v) => !v)}
              >
                {showSourceTable ? 'Hide table' : 'View table'}
              </button>
            )}
          </div>

          {sources.length === 0 ? (
            <p style={{ color: 'var(--text-secondary)', margin: 0, fontSize: '0.88rem' }}>
              No matching academic sources were detected in this report.
            </p>
          ) : (
            <>
              <div
                className="hbar-list"
                role="list"
                aria-label="Matching sources ranked by matching word count"
              >
                {sources.map((src) => {
                  const color = getSourceColor(src.color_index);
                  const widthPct = Math.max(
                    3,
                    (Number(src.matched_words || 0) / maxSourceWords) * 100
                  );
                  return (
                    <div key={src.doc_id} className="hbar-item" role="listitem">
                      <div className="hbar-label-row">
                        <span className="hbar-title" title={src.title}>
                          <span
                            className="source-rank-swatch"
                            style={{
                              background: color.bg,
                              borderColor: color.border,
                              color: color.text,
                              marginRight: 6,
                            }}
                          >
                            {src.rank}
                          </span>
                          {src.title}
                        </span>
                        <span className="hbar-meta">
                          <strong>{Number(src.similarity_percent || 0).toFixed(2)}%</strong> (
                          {Number(src.matched_words || 0).toLocaleString()} words)
                        </span>
                      </div>
                      <div className="hbar-track">
                        <div
                          className="hbar-fill"
                          style={{ width: `${widthPct}%`, backgroundColor: color.dot }}
                        />
                      </div>
                      {Number(src.shared_with_other_sources_words || 0) > 0 && (
                        <div className="hbar-submeta">
                          {Number(src.unique_to_source_words || 0)} unique to this source ·{' '}
                          {Number(src.shared_with_other_sources_words || 0)} shared with other sources
                        </div>
                      )}
                    </div>
                  );
                })}
              </div>

              <div
                className={`analytics-overlap-box ${srcContrib.has_overlap ? 'has-overlap' : ''}`}
                data-testid="source-overlap-notice"
              >
                <div>
                  <strong>Overlap accounting:</strong> Sum of individual source shares is{' '}
                  <strong>{Number(srcContrib.sum_of_source_percentages || 0).toFixed(2)}%</strong>;
                  deduplicated overall similarity is{' '}
                  <strong>
                    {Number(srcContrib.overall_deduplicated_percent || 0).toFixed(2)}%
                  </strong>
                  {Number(srcContrib.overlapping_words || 0) > 0 && (
                    <> ({Number(srcContrib.overlapping_words).toLocaleString()} overlapping words)</>
                  )}
                  .
                </div>
                <div style={{ marginTop: 3 }}>{srcContrib.overlap_note}</div>
              </div>

              {showSourceTable && (
                <div className="table-wrap" style={{ marginTop: 12 }}>
                  <table className="data-table">
                    <thead>
                      <tr>
                        <th>#</th>
                        <th>Source title</th>
                        <th className="col-num">Matched words</th>
                        <th className="col-num">Unique / Shared</th>
                        <th className="col-num">Similarity</th>
                      </tr>
                    </thead>
                    <tbody>
                      {sources.map((src) => (
                        <tr key={src.doc_id}>
                          <td>{src.rank}</td>
                          <td>{src.title}</td>
                          <td className="col-num">{Number(src.matched_words || 0).toLocaleString()}</td>
                          <td className="col-num">
                            {Number(src.unique_to_source_words || 0)} /{' '}
                            {Number(src.shared_with_other_sources_words || 0)}
                          </td>
                          <td className="col-num">
                            {Number(src.similarity_percent || 0).toFixed(2)}%
                          </td>
                        </tr>
                      ))}
                    </tbody>
                  </table>
                </div>
              )}
            </>
          )}
        </section>
      </div>

      {/* C. Document Similarity Heatmap */}
      <section className="panel" aria-labelledby="heatmap-heading">
        <div className="section-header">
          <div>
            <h2 id="heatmap-heading" className="section-heading">
              Document similarity heatmap
            </h2>
            <p className="analytics-sub">
              Positional segments across the submitted document. Select any segment to jump to that
              passage in the Detailed report.
            </p>
          </div>
          {heatmap.length > 0 && (
            <button
              type="button"
              className="link-btn"
              style={{ fontSize: '0.8rem' }}
              onClick={() => setShowHeatmapTable((v) => !v)}
            >
              {showHeatmapTable ? 'Hide table' : 'View table'}
            </button>
          )}
        </div>

        {heatmap.length === 0 ? (
          <p style={{ color: 'var(--text-secondary)', margin: 0, fontSize: '0.88rem' }}>
            Not enough eligible text to divide into positional segments.
          </p>
        ) : (
          <>
            <div
              className="heatmap-strip"
              role="group"
              aria-label="Document positional similarity heatmap"
            >
              {heatmap.map((seg, idx) => {
                const pct = Number(seg.similarity_percent || 0);
                return (
                  <button
                    key={seg.segment_index}
                    type="button"
                    className={`heatmap-cell ${activeSegIdx === idx ? 'active' : ''}`}
                    data-testid={`heatmap-segment-${seg.segment_index}`}
                    style={{
                      backgroundColor: getHeatmapColor(pct),
                      color: getHeatmapTextColor(pct),
                    }}
                    title={`Segment ${seg.segment_index} (${seg.label}): ${pct.toFixed(1)}% matched (${seg.matched_words}/${seg.eligible_words} eligible words)`}
                    aria-label={`Segment ${seg.segment_index}, ${seg.label}, ${pct.toFixed(1)} percent matching, ${seg.matched_words} of ${seg.eligible_words} eligible words. Click to view in Detailed report.`}
                    onMouseEnter={() => setActiveSegIdx(idx)}
                    onFocus={() => setActiveSegIdx(idx)}
                    onClick={() =>
                      onJumpToPassage?.({
                        passageId: seg.primary_passage_id,
                        charStart: seg.char_start,
                        label: `Segment ${seg.segment_index} (${seg.label})`,
                      })
                    }
                  >
                    <span className="heatmap-cell-pct">{Math.round(pct)}%</span>
                  </button>
                );
              })}
            </div>

            <div className="heatmap-footer">
              <div className="heatmap-scale" aria-label="Color intensity scale">
                <span>0%</span>
                <span className="scale-swatch" style={{ background: '#F1F3F2' }} />
                <span className="scale-swatch" style={{ background: '#D3E3DC' }} />
                <span className="scale-swatch" style={{ background: '#9AC0B0' }} />
                <span className="scale-swatch" style={{ background: '#518771' }} />
                <span className="scale-swatch" style={{ background: '#243E35' }} />
                <span>100%</span>
              </div>

              <div className="heatmap-readout">
                {hoveredSeg ? (
                  <>
                    <strong>
                      Segment {hoveredSeg.segment_index} ({hoveredSeg.label})
                    </strong>
                    {' · '}
                    {Number(hoveredSeg.similarity_percent || 0).toFixed(1)}% matched (
                    {hoveredSeg.matched_words}/{hoveredSeg.eligible_words} eligible words, p.{' '}
                    {hoveredSeg.page_start})
                    {hoveredSeg.preview ? ` — “${hoveredSeg.preview}”` : ''}
                  </>
                ) : (
                  'Hover or click a segment to inspect similarity concentration.'
                )}
              </div>
            </div>

            {showHeatmapTable && (
              <div className="table-wrap" style={{ marginTop: 12 }}>
                <table className="data-table">
                  <thead>
                    <tr>
                      <th>Segment</th>
                      <th>Position</th>
                      <th className="col-num">Page</th>
                      <th className="col-num">Eligible words</th>
                      <th className="col-num">Matched words</th>
                      <th className="col-num">Similarity</th>
                      <th className="col-action" />
                    </tr>
                  </thead>
                  <tbody>
                    {heatmap.map((seg) => (
                      <tr key={seg.segment_index}>
                        <td>#{seg.segment_index}</td>
                        <td>{seg.label}</td>
                        <td className="col-num">{seg.page_start}</td>
                        <td className="col-num">{seg.eligible_words}</td>
                        <td className="col-num">{seg.matched_words}</td>
                        <td className="col-num">
                          {Number(seg.similarity_percent || 0).toFixed(2)}%
                        </td>
                        <td className="col-action">
                          <button
                            type="button"
                            className="link-btn"
                            onClick={() =>
                              onJumpToPassage?.({
                                passageId: seg.primary_passage_id,
                                charStart: seg.char_start,
                              })
                            }
                          >
                            Locate
                          </button>
                        </td>
                      </tr>
                    ))}
                  </tbody>
                </table>
              </div>
            )}
          </>
        )}
      </section>

      {/* D. Paragraph-Level Analysis (Bar Chart + Table) */}
      <section className="panel" aria-labelledby="para-heading">
        <div className="section-header">
          <div>
            <h2 id="para-heading" className="section-heading">
              Paragraph-level analysis ({paragraphs.length}{' '}
              {paragraphs.length === 1 ? 'paragraph' : 'paragraphs'})
            </h2>
            <p className="analytics-sub">
              Computed from actual document character offsets and verified matching intervals.
            </p>
          </div>
        </div>

        {paragraphs.length === 0 ? (
          <p style={{ color: 'var(--text-secondary)', margin: 0, fontSize: '0.88rem' }}>
            No paragraphs detected in this document.
          </p>
        ) : (
          <>
            {/* Compact accessible SVG bar chart */}
            <div className="para-chart-scroll">
              <svg
                width={Math.max(460, paragraphs.length * 44)}
                height="150"
                role="img"
                aria-label={`Paragraph similarity bar chart across ${paragraphs.length} paragraphs`}
              >
                <title>Paragraph Similarity Percentage Bar Chart</title>
                {[0, 50, 100].map((tick) => {
                  const y = 118 - tick * 0.98;
                  return (
                    <g key={tick}>
                      <line
                        x1="34"
                        y1={y}
                        x2={Math.max(450, paragraphs.length * 44 - 8)}
                        y2={y}
                        stroke="#E8EAE9"
                        strokeDasharray={tick === 0 ? undefined : '3 3'}
                      />
                      <text x="28" y={y + 3} textAnchor="end" fontSize="10" fill="#666666">
                        {tick}%
                      </text>
                    </g>
                  );
                })}
                {paragraphs.map((p, idx) => {
                  const pct = Number(p.similarity_percent || 0);
                  const barH = Math.max(pct > 0 ? 3 : 0, (pct / 100) * 98);
                  const x = 44 + idx * 40;
                  const y = 118 - barH;
                  return (
                    <g
                      key={p.paragraph_number}
                      style={{ cursor: 'pointer' }}
                      onClick={() =>
                        onJumpToPassage?.({
                          passageId: p.primary_passage_id,
                          charStart: p.char_start,
                        })
                      }
                    >
                      <rect
                        x={x}
                        y={y}
                        width="24"
                        height={barH}
                        rx="2"
                        fill={pct > 0 ? getHeatmapColor(pct) : '#E5E7E6'}
                      >
                        <title>
                          Paragraph {p.paragraph_number}: {pct.toFixed(1)}% ({p.matched_words}/
                          {p.eligible_words} eligible words)
                        </title>
                      </rect>
                      <text
                        x={x + 12}
                        y="134"
                        textAnchor="middle"
                        fontSize="10"
                        fill="#555555"
                      >
                        P{p.paragraph_number}
                      </text>
                      {pct > 0 && (
                        <text
                          x={x + 12}
                          y={Math.max(12, y - 4)}
                          textAnchor="middle"
                          fontSize="9.5"
                          fill="#222222"
                        >
                          {Math.round(pct)}%
                        </text>
                      )}
                    </g>
                  );
                })}
              </svg>
            </div>

            <div className="table-wrap" style={{ marginTop: 14 }}>
              <table className="data-table" data-testid="paragraph-analysis-table">
                <thead>
                  <tr>
                    <th>Paragraph</th>
                    <th className="col-num">Page</th>
                    <th className="col-num">Eligible words</th>
                    <th className="col-num">Matching words</th>
                    <th className="col-num">Similarity</th>
                    <th>Excerpt</th>
                    <th className="col-action" />
                  </tr>
                </thead>
                <tbody>
                  {paragraphs.map((p) => (
                    <tr key={p.paragraph_number}>
                      <td style={{ fontWeight: 600, whiteSpace: 'nowrap' }}>
                        Paragraph {p.paragraph_number}
                      </td>
                      <td className="col-num">{p.page_start}</td>
                      <td className="col-num">{Number(p.eligible_words || 0).toLocaleString()}</td>
                      <td className="col-num">{Number(p.matched_words || 0).toLocaleString()}</td>
                      <td className="col-num" style={{ fontWeight: 600 }}>
                        {Number(p.similarity_percent || 0).toFixed(2)}%
                      </td>
                      <td style={{ fontSize: '0.82rem', color: 'var(--text-secondary)', maxWidth: 340 }}>
                        {p.preview || '—'}
                      </td>
                      <td className="col-action">
                        <button
                          type="button"
                          className="link-btn"
                          style={{ fontSize: '0.8rem' }}
                          onClick={() =>
                            onJumpToPassage?.({
                              passageId: p.primary_passage_id,
                              charStart: p.char_start,
                            })
                          }
                        >
                          {p.primary_passage_id ? 'Inspect' : 'View'}
                        </button>
                      </td>
                    </tr>
                  ))}
                </tbody>
              </table>
            </div>
          </>
        )}
      </section>

      {/* E. Document Content Analytics */}
      <section className="panel" aria-labelledby="doc-analytics-heading">
        <div className="section-header">
          <h2 id="doc-analytics-heading" className="section-heading">
            Document content analytics
          </h2>
        </div>

        <div className="kpi-grid" data-testid="document-content-kpis">
          <div className="kpi-card">
            <div className="kpi-label">Total words</div>
            <div className="kpi-value">
              {Number(docStats.total_word_count || 0).toLocaleString()}
            </div>
          </div>
          <div className="kpi-card">
            <div className="kpi-label">Eligible words</div>
            <div className="kpi-value">
              {Number(docStats.eligible_word_count || 0).toLocaleString()}
            </div>
          </div>
          <div className="kpi-card">
            <div className="kpi-label">Characters</div>
            <div className="kpi-value">
              {Number(docStats.character_count || 0).toLocaleString()}
            </div>
            <div className="kpi-sub">
              {Number(docStats.character_count_no_spaces || 0).toLocaleString()} excl. spaces
            </div>
          </div>
          <div className="kpi-card">
            <div className="kpi-label">Sentences</div>
            <div className="kpi-value">
              {Number(docStats.sentence_count || 0).toLocaleString()}
            </div>
          </div>
          <div className="kpi-card">
            <div className="kpi-label">Paragraphs</div>
            <div className="kpi-value">
              {Number(docStats.paragraph_count || 0).toLocaleString()}
            </div>
          </div>
          <div className="kpi-card">
            <div className="kpi-label">Unique words</div>
            <div className="kpi-value">
              {Number(docStats.unique_word_count || 0).toLocaleString()}
            </div>
          </div>
          <div className="kpi-card">
            <div className="kpi-label">Avg. sentence length</div>
            <div className="kpi-value">
              {Number(docStats.average_sentence_length || 0).toFixed(1)}
            </div>
            <div className="kpi-sub">words / sentence</div>
          </div>
          <div className="kpi-card">
            <div className="kpi-label">Vocabulary diversity</div>
            <div className="kpi-value">
              {(Number(docStats.vocabulary_diversity || 0) * 100).toFixed(1)}%
            </div>
            <div className="kpi-sub">
              TTR {Number(docStats.vocabulary_diversity || 0).toFixed(3)}
            </div>
          </div>
          <div className="kpi-card">
            <div className="kpi-label">Distinct matching sources</div>
            <div className="kpi-value">
              {Number(docStats.distinct_matching_sources || 0)}
            </div>
          </div>
        </div>

        {/* Longest Verified Matching Passage */}
        <div className="longest-passage-box">
          <div className="section-header" style={{ marginBottom: 6 }}>
            <h3 className="section-heading" style={{ fontSize: '0.9rem' }}>
              Longest verified matching passage
            </h3>
            {docStats.longest_verified_passage && (
              <button
                type="button"
                className="link-btn"
                style={{ fontSize: '0.82rem' }}
                onClick={() =>
                  onJumpToPassage?.({
                    passageId: docStats.longest_verified_passage.passage_id,
                  })
                }
              >
                Inspect passage
              </button>
            )}
          </div>
          {docStats.longest_verified_passage ? (
            <div>
              <div style={{ fontSize: '0.84rem', color: 'var(--text-secondary)', marginBottom: 6 }}>
                <strong>{docStats.longest_verified_passage.matched_words} matched words</strong> ·{' '}
                {docStats.longest_verified_passage.match_type === 'exact'
                  ? 'Exact match'
                  : 'Modified match (LCS)'}{' '}
                · {docStats.longest_verified_passage.paper_title} (p.{' '}
                {docStats.longest_verified_passage.query_page_start})
              </div>
              <blockquote className="longest-quote">
                “{docStats.longest_verified_passage.query_excerpt}”
              </blockquote>
            </div>
          ) : (
            <p style={{ margin: 0, fontSize: '0.85rem', color: 'var(--text-secondary)' }}>
              No qualifying matching passages were found in this document.
            </p>
          )}
        </div>

        {/* Top Keywords & Most Frequent Words */}
        <div className="analytics-grid-2" style={{ marginTop: 18 }}>
          <div>
            <h3 className="section-heading" style={{ fontSize: '0.9rem', marginBottom: 10 }}>
              Top keywords (stop-words filtered)
            </h3>
            {(docStats.top_keywords || []).length === 0 ? (
              <p style={{ color: 'var(--text-secondary)', fontSize: '0.85rem' }}>
                No keywords extracted.
              </p>
            ) : (
              <div className="table-wrap">
                <table className="data-table">
                  <thead>
                    <tr>
                      <th>Keyword</th>
                      <th>Frequency</th>
                      <th className="col-num">Count</th>
                    </tr>
                  </thead>
                  <tbody>
                    {(docStats.top_keywords || []).map((kw) => (
                      <tr key={kw.word}>
                        <td style={{ fontWeight: 500 }}>{kw.word}</td>
                        <td style={{ width: '48%', verticalAlign: 'middle' }}>
                          <div className="mini-bar-track">
                            <div
                              className="mini-bar-fill"
                              style={{
                                width: `${Math.max(4, (kw.count / maxKeywordCount) * 100)}%`,
                              }}
                            />
                          </div>
                        </td>
                        <td className="col-num">{kw.count}</td>
                      </tr>
                    ))}
                  </tbody>
                </table>
              </div>
            )}
          </div>

          <div>
            <h3 className="section-heading" style={{ fontSize: '0.9rem', marginBottom: 10 }}>
              Most frequent words
            </h3>
            {(docStats.most_frequent_words || []).length === 0 ? (
              <p style={{ color: 'var(--text-secondary)', fontSize: '0.85rem' }}>
                No words extracted.
              </p>
            ) : (
              <div className="table-wrap">
                <table className="data-table">
                  <thead>
                    <tr>
                      <th>Word</th>
                      <th>Frequency</th>
                      <th className="col-num">Count</th>
                      <th className="col-num">Share</th>
                    </tr>
                  </thead>
                  <tbody>
                    {(docStats.most_frequent_words || []).map((w) => (
                      <tr key={w.word}>
                        <td style={{ fontWeight: 500 }}>{w.word}</td>
                        <td style={{ width: '38%', verticalAlign: 'middle' }}>
                          <div className="mini-bar-track">
                            <div
                              className="mini-bar-fill muted"
                              style={{
                                width: `${Math.max(4, (w.count / maxFreqCount) * 100)}%`,
                              }}
                            />
                          </div>
                        </td>
                        <td className="col-num">{w.count}</td>
                        <td className="col-num">{Number(w.percent || 0).toFixed(1)}%</td>
                      </tr>
                    ))}
                  </tbody>
                </table>
              </div>
            )}
          </div>
        </div>
      </section>
    </div>
  );
}
