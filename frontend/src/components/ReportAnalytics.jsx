import React, { useMemo, useState } from 'react';
import { getSemanticColor, getSourceColor } from './HighlightPalette';

const DONUT_COLORS = {
  exact: '#243E35',
  modified: '#9A7842',
  semanticOnly: '#5B4FA3',
  unmatched: '#E3E6E4',
};

const REF_COLORS = {
  local: '#243E35',
  retrieved: '#518771',
  paywalled: '#B68A45',
  failed: '#B42318',
  unresolved: '#9AA3A0',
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
  const semOnlyTok = Number(summary.unique_semantic_only_tokens || 0);
  const unmTok = Math.max(0, elig - exactTok - modTok - semOnlyTok);
  const exactPct = elig > 0 ? Number(((exactTok / elig) * 100).toFixed(2)) : 0;
  const modPct = elig > 0 ? Number(((modTok / elig) * 100).toFixed(2)) : 0;
  const semOnlyPct = elig > 0 ? Number(((semOnlyTok / elig) * 100).toFixed(2)) : 0;
  const unmPct = elig > 0 ? Number(Math.max(0, 100 - exactPct - modPct - semOnlyPct).toFixed(2)) : 0;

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
      semantic_only_tokens: semOnlyTok,
      unmatched_tokens: unmTok,
      eligible_tokens: elig,
      exact_percent: exactPct,
      modified_percent: modPct,
      semantic_only_percent: semOnlyPct,
      unmatched_percent: unmPct,
      total_percent: elig > 0 ? 100 : 0,
      unmatched_note:
        'Unmatched content showed no qualifying lexical or semantic match against the compared papers; it does not prove originality.',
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
    page_heatmap: [],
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
  const pageHeatmap = analytics.page_heatmap || [];
  const heatmap = analytics.heatmap_segments || [];
  const paragraphs = analytics.paragraphs || [];
  const docStats = analytics.document_analytics || {};
  const rawRefsCov = report?.references_coverage || null;
  const refsCov = rawRefsCov
    ? {
        total: Number(rawRefsCov.total_references ?? rawRefsCov.total_extracted ?? 0),
        local: Number(rawRefsCov.indexed_local_count ?? rawRefsCov.matched_local_count ?? 0),
        retrieved: Number(rawRefsCov.retrieved_full_text_count ?? 0),
        accessible: Number(rawRefsCov.accessible_total_count ?? rawRefsCov.full_text_available_count ?? 0),
        paywalled: Number(rawRefsCov.metadata_only_paywalled_count ?? 0),
        failed: Number(rawRefsCov.retrieval_failed_count ?? 0),
        unresolved: Number(rawRefsCov.unresolved_count ?? 0),
        coverage_percent: Number(rawRefsCov.coverage_percent ?? 0),
        coverage_note: rawRefsCov.coverage_note || '',
      }
    : null;
  const semReview = report?.semantic_review || null;
  const semMatches = report?.semantic_matches || [];
  const semanticSources = useMemo(() => {
    if (Array.isArray(semReview?.semantic_sources) && semReview.semantic_sources.length > 0) {
      return semReview.semantic_sources;
    }
    if (!semMatches.length) return [];
    const denom = Math.max(1, Number(report?.summary?.eligible_query_tokens || 1));
    const map = new Map();
    for (const m of semMatches) {
      const did = m.doc_id || m.paper_title;
      if (!map.has(did)) {
        map.set(did, {
          doc_id: did,
          title: m.paper_title || did,
          matched_words: 0,
          semantic_passage_count: 0,
          paraphrase_candidate_count: 0,
          semantic_related_count: 0,
          max_cosine_similarity: 0,
        });
      }
      const entry = map.get(did);
      const wc = Number(m.word_count || (m.query_excerpt || '').trim().split(/\s+/).filter(Boolean).length || 0);
      entry.matched_words += wc;
      entry.semantic_passage_count += 1;
      if (m.category === 'paraphrase_candidate') entry.paraphrase_candidate_count += 1;
      else entry.semantic_related_count += 1;
      entry.max_cosine_similarity = Math.max(entry.max_cosine_similarity, Number(m.cosine_similarity || 0));
    }
    return Array.from(map.values())
      .map((e) => ({
        ...e,
        semantic_share_percent: Number(Math.min(100, (e.matched_words / denom) * 100).toFixed(2)),
      }))
      .sort((a, b) => b.matched_words - a.matched_words || b.max_cosine_similarity - a.max_cosine_similarity)
      .map((e, idx) => ({ ...e, rank: idx + 1, color_index: idx % 6 }));
  }, [semReview, semMatches, report]);
  const maxSemanticWords = useMemo(
    () => Math.max(1, ...semanticSources.map((s) => Number(s.matched_words || 0))),
    [semanticSources]
  );

  const matchDist = useMemo(() => {
    if (analytics.match_type_distribution) {
      return analytics.match_type_distribution;
    }
    const passages = report?.passages || [];
    const exactP = passages.filter((p) => p.match_type === 'exact').length;
    const modP = passages.length - exactP;
    const citedP = passages.filter((p) => p.citation_status === 'cited').length;
    const uncitedP = passages.length - citedP;
    return {
      exact_passages: exactP,
      modified_passages: modP,
      cited_passages: citedP,
      uncited_passages: uncitedP,
      exact_words: Number(dist.exact_tokens || 0),
      modified_words: Number(dist.modified_tokens || 0),
    };
  }, [analytics, report, dist]);

  const exactPct = Number(dist.exact_percent || 0);
  const modPct = Number(dist.modified_percent || 0);
  const semOnlyPct = Number(dist.semantic_only_percent || 0);
  const unmPct = Number(dist.unmatched_percent || 0);
  const totalPct = Number(dist.total_percent || 0);
  const overallContentPct = Number(
    report?.summary?.overall_content_similarity_percent ?? (exactPct + modPct + semOnlyPct)
  );
  const verifiedTextualPct = exactPct + modPct;

  // SVG Donut math (4 mutually exclusive segments summing to 100%)
  const radius = 58;
  const circumference = 2 * Math.PI * radius;
  const exactDash = (exactPct / 100) * circumference;
  const modDash = (modPct / 100) * circumference;
  const semDash = (semOnlyPct / 100) * circumference;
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

  const semPassagesCount = Number(matchDist.semantic_passages ?? semMatches.length ?? 0);
  const semOnlyWordsCount = Number(matchDist.semantic_only_words ?? dist.semantic_only_tokens ?? 0);
  const totalLexicalPassages =
    Number(matchDist.exact_passages || 0) + Number(matchDist.modified_passages || 0);
  const totalMatchPassages = totalLexicalPassages + semPassagesCount;
  const totalMatchWords =
    Number(matchDist.exact_words || 0) + Number(matchDist.modified_words || 0) + semOnlyWordsCount;
  const exactPassageShare =
    totalMatchPassages > 0 ? (matchDist.exact_passages / totalMatchPassages) * 100 : 0;
  const modPassageShare =
    totalMatchPassages > 0 ? (matchDist.modified_passages / totalMatchPassages) * 100 : 0;
  const semPassageShare =
    totalMatchPassages > 0 ? (semPassagesCount / totalMatchPassages) * 100 : 0;
  const citedPassageShare =
    totalLexicalPassages > 0 ? (matchDist.cited_passages / totalLexicalPassages) * 100 : 0;
  const uncitedPassageShare =
    totalLexicalPassages > 0 ? (matchDist.uncited_passages / totalLexicalPassages) * 100 : 0;

  return (
    <div className="analytics-stack" data-testid="report-analytics-view">
      {/* Row 1: Similarity Breakdown Donut + Source Contribution Bar Chart */}
      <div className="analytics-grid-2">
        {/* 1. Similarity Breakdown Chart */}
        <section className="panel" aria-labelledby="dist-heading">
          <div className="section-header">
            <h2 id="dist-heading" className="section-heading">
              Similarity breakdown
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
                aria-label={`Overall content similarity breakdown: ${exactPct.toFixed(2)}% exact matching, ${modPct.toFixed(2)}% modified matching, ${semOnlyPct.toFixed(2)}% semantic-only review, ${unmPct.toFixed(2)}% unmatched content.`}
              >
                <title>Overall Content Similarity Breakdown Donut Chart</title>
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
                    <circle
                      cx="80"
                      cy="80"
                      r={radius}
                      fill="none"
                      stroke={DONUT_COLORS.unmatched}
                      strokeWidth="22"
                      strokeDasharray={`${unmDash} ${circumference}`}
                      strokeDashoffset={-(exactDash + modDash + semDash)}
                      transform="rotate(-90 80 80)"
                    />
                    {semOnlyPct > 0 && (
                      <circle
                        cx="80"
                        cy="80"
                        r={radius}
                        fill="none"
                        stroke={DONUT_COLORS.semanticOnly}
                        strokeWidth="22"
                        strokeDasharray={`${semDash} ${circumference}`}
                        strokeDashoffset={-(exactDash + modDash)}
                        transform="rotate(-90 80 80)"
                      />
                    )}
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
                  y="75"
                  textAnchor="middle"
                  style={{ fontSize: '19px', fontWeight: 700, fill: '#222222' }}
                >
                  {overallContentPct.toFixed(1)}%
                </text>
                <text
                  x="80"
                  y="93"
                  textAnchor="middle"
                  style={{ fontSize: '9.5px', fill: '#666666' }}
                >
                  overall content
                </text>
              </svg>
            </div>

            <div className="donut-legend">
              <div className="legend-row">
                <span className="legend-dot" style={{ background: DONUT_COLORS.exact }} />
                <div className="legend-text">
                  <div className="legend-label">Exact matching (verified)</div>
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
                  <div className="legend-label">Modified matching (verified)</div>
                  <div className="legend-sub">
                    {Number(dist.modified_tokens || 0).toLocaleString()} aligned words
                  </div>
                </div>
                <strong className="legend-val" data-testid="dist-modified-pct">
                  {modPct.toFixed(2)}%
                </strong>
              </div>

              <div className="legend-row">
                <span className="legend-dot" style={{ background: DONUT_COLORS.semanticOnly }} />
                <div className="legend-text">
                  <div className="legend-label">Semantic-only (review)</div>
                  <div className="legend-sub">
                    {Number(dist.semantic_only_tokens || 0).toLocaleString()} non-overlapping words
                  </div>
                </div>
                <strong className="legend-val" data-testid="dist-semantic-pct">
                  {semOnlyPct.toFixed(2)}%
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
                <span>
                  Verified textual: {verifiedTextualPct.toFixed(2)}% · Mutually exclusive total
                </span>
                <strong>{totalPct.toFixed(2)}%</strong>
              </div>
            </div>
          </div>

          <p className="analytics-note">
            {dist.unmatched_note ||
              'Unmatched content showed no qualifying lexical or semantic match against compared papers and does not prove originality.'}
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
                    <td>Exact matching content (verified textual)</td>
                    <td className="col-num">{Number(dist.exact_tokens || 0).toLocaleString()}</td>
                    <td className="col-num">{exactPct.toFixed(2)}%</td>
                  </tr>
                  <tr>
                    <td>Modified matching content (verified textual)</td>
                    <td className="col-num">{Number(dist.modified_tokens || 0).toLocaleString()}</td>
                    <td className="col-num">{modPct.toFixed(2)}%</td>
                  </tr>
                  <tr>
                    <td>Semantic-only content (review candidate)</td>
                    <td className="col-num">
                      {Number(dist.semantic_only_tokens || 0).toLocaleString()}
                    </td>
                    <td className="col-num">{semOnlyPct.toFixed(2)}%</td>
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

        {/* 2. Source Contribution Horizontal Bar Chart */}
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

      {/* Row 2: Exact vs Modified Match Distribution + Reference Retrieval Coverage Chart */}
      <div className="analytics-grid-2">
        {/* 3. Exact, Modified & Semantic Match Distribution */}
        <section className="panel" aria-labelledby="match-dist-heading" data-testid="match-distribution-chart">
          <div className="section-header">
            <h2 id="match-dist-heading" className="section-heading">
              Exact, modified &amp; semantic match distribution
            </h2>
          </div>

          {totalMatchPassages === 0 ? (
            <p style={{ color: 'var(--text-secondary)', margin: 0, fontSize: '0.88rem' }}>
              No exact, modified, or qualifying semantic passages were detected in this document.
            </p>
          ) : (
            <div className="match-dist-bars">
              <div>
                <div className="hbar-label-row">
                  <span>Passages by match type ({totalMatchPassages} total)</span>
                  <span className="hbar-meta">
                    {matchDist.exact_passages} exact · {matchDist.modified_passages} modified ·{' '}
                    {semPassagesCount} semantic
                  </span>
                </div>
                <div className="stacked-bar" role="img" aria-label="Exact, modified, and semantic passage ratio">
                  {exactPassageShare > 0 && (
                    <div
                      style={{
                        width: `${exactPassageShare}%`,
                        background: DONUT_COLORS.exact,
                      }}
                      title={`Exact (verified): ${matchDist.exact_passages} passages`}
                    />
                  )}
                  {modPassageShare > 0 && (
                    <div
                      style={{
                        width: `${modPassageShare}%`,
                        background: DONUT_COLORS.modified,
                      }}
                      title={`Modified (verified): ${matchDist.modified_passages} passages`}
                    />
                  )}
                  {semPassageShare > 0 && (
                    <div
                      style={{
                        width: `${semPassageShare}%`,
                        background: DONUT_COLORS.semanticOnly,
                      }}
                      title={`Semantic-only (review): ${semPassagesCount} passages`}
                    />
                  )}
                </div>
              </div>

              <div>
                <div className="hbar-label-row">
                  <span>Deduplicated matched words ({totalMatchWords.toLocaleString()} total)</span>
                  <span className="hbar-meta">
                    {Number(matchDist.exact_words || 0).toLocaleString()} exact ·{' '}
                    {Number(matchDist.modified_words || 0).toLocaleString()} modified ·{' '}
                    {semOnlyWordsCount.toLocaleString()} semantic-only
                  </span>
                </div>
                <div className="stacked-bar">
                  {totalMatchWords > 0 && matchDist.exact_words > 0 && (
                    <div
                      style={{
                        width: `${(matchDist.exact_words / totalMatchWords) * 100}%`,
                        background: DONUT_COLORS.exact,
                      }}
                    />
                  )}
                  {totalMatchWords > 0 && matchDist.modified_words > 0 && (
                    <div
                      style={{
                        width: `${(matchDist.modified_words / totalMatchWords) * 100}%`,
                        background: DONUT_COLORS.modified,
                      }}
                    />
                  )}
                  {totalMatchWords > 0 && semOnlyWordsCount > 0 && (
                    <div
                      style={{
                        width: `${(semOnlyWordsCount / totalMatchWords) * 100}%`,
                        background: DONUT_COLORS.semanticOnly,
                      }}
                    />
                  )}
                </div>
              </div>

              {totalLexicalPassages > 0 && (
                <div>
                  <div className="hbar-label-row">
                    <span>Citation attribution (verified textual passages)</span>
                    <span className="hbar-meta">
                      {matchDist.cited_passages} cited · {matchDist.uncited_passages} uncited
                    </span>
                  </div>
                  <div className="stacked-bar">
                    {citedPassageShare > 0 && (
                      <div
                        style={{ width: `${citedPassageShare}%`, background: '#518771' }}
                        title={`Cited: ${matchDist.cited_passages}`}
                      />
                    )}
                    {uncitedPassageShare > 0 && (
                      <div
                        style={{ width: `${uncitedPassageShare}%`, background: '#B42318' }}
                        title={`Uncited: ${matchDist.uncited_passages}`}
                      />
                    )}
                  </div>
                </div>
              )}
            </div>
          )}
        </section>

        {/* 4. Reference Retrieval Coverage Chart */}
        <section className="panel" aria-labelledby="ref-cov-heading" data-testid="reference-coverage-chart">
          <div className="section-header">
            <h2 id="ref-cov-heading" className="section-heading">
              Reference retrieval coverage
            </h2>
            {refsCov && refsCov.total > 0 && (
              <span className="hbar-meta">
                <strong>{refsCov.coverage_percent.toFixed(1)}%</strong> full-text
              </span>
            )}
          </div>

          {!refsCov || refsCov.total === 0 ? (
            <p style={{ color: 'var(--text-secondary)', margin: 0, fontSize: '0.88rem' }}>
              No structured bibliography entries were detected in this submission.
            </p>
          ) : (
            <div>
              <div
                className="stacked-bar"
                style={{ height: 16, marginBottom: 14 }}
                role="img"
                aria-label={`Reference coverage: ${refsCov.accessible} of ${refsCov.total} full text retrieved`}
              >
                {refsCov.local > 0 && (
                  <div
                    style={{
                      width: `${(refsCov.local / refsCov.total) * 100}%`,
                      background: REF_COLORS.local,
                    }}
                    title={`Local repository: ${refsCov.local}`}
                  />
                )}
                {refsCov.retrieved > 0 && (
                  <div
                    style={{
                      width: `${(refsCov.retrieved / refsCov.total) * 100}%`,
                      background: REF_COLORS.retrieved,
                    }}
                    title={`Retrieved OA full text: ${refsCov.retrieved}`}
                  />
                )}
                {refsCov.paywalled > 0 && (
                  <div
                    style={{
                      width: `${(refsCov.paywalled / refsCov.total) * 100}%`,
                      background: REF_COLORS.paywalled,
                    }}
                    title={`Paywalled / metadata only: ${refsCov.paywalled}`}
                  />
                )}
                {refsCov.failed > 0 && (
                  <div
                    style={{
                      width: `${(refsCov.failed / refsCov.total) * 100}%`,
                      background: REF_COLORS.failed,
                    }}
                    title={`Retrieval failed: ${refsCov.failed}`}
                  />
                )}
                {refsCov.unresolved > 0 && (
                  <div
                    style={{
                      width: `${(refsCov.unresolved / refsCov.total) * 100}%`,
                      background: REF_COLORS.unresolved,
                    }}
                    title={`Unresolved: ${refsCov.unresolved}`}
                  />
                )}
              </div>

              <div className="ref-cov-legend">
                <div>
                  <span className="legend-dot" style={{ background: REF_COLORS.local }} />
                  Indexed locally: <strong>{refsCov.local}</strong>
                </div>
                <div>
                  <span className="legend-dot" style={{ background: REF_COLORS.retrieved }} />
                  Retrieved full text: <strong>{refsCov.retrieved}</strong>
                </div>
                <div>
                  <span className="legend-dot" style={{ background: REF_COLORS.paywalled }} />
                  Paywalled / metadata only:{' '}
                  <strong>{refsCov.paywalled}</strong>
                </div>
                <div>
                  <span className="legend-dot" style={{ background: REF_COLORS.failed }} />
                  Retrieval failed: <strong>{refsCov.failed}</strong>
                </div>
                <div>
                  <span className="legend-dot" style={{ background: REF_COLORS.unresolved }} />
                  Unresolved: <strong>{refsCov.unresolved}</strong>
                </div>
              </div>

              {refsCov.coverage_note && (
                <p className="analytics-note">{refsCov.coverage_note}</p>
              )}
            </div>
          )}
        </section>
      </div>

      {/* 5. Page-Wise Similarity Heatmap + Positional Segment Heatmap */}
      <section className="panel" aria-labelledby="heatmap-heading">
        <div className="section-header">
          <div>
            <h2 id="heatmap-heading" className="section-heading">
              Page-wise &amp; positional similarity heatmap
            </h2>
            <p className="analytics-sub">
              Click any page or positional segment to inspect matching passages in the Detailed report.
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

        {pageHeatmap.length > 0 && (
          <div style={{ marginBottom: 16 }} data-testid="page-heatmap-grid">
            <div className="form-label" style={{ fontSize: '0.8rem', color: 'var(--text-secondary)' }}>
              Page-wise similarity ({pageHeatmap.length}{' '}
              {pageHeatmap.length === 1 ? 'page' : 'pages'})
            </div>
            <div className="page-heatmap-grid">
              {pageHeatmap.map((pg) => {
                const pct = Number(pg.similarity_percent || 0);
                return (
                  <button
                    key={pg.page}
                    type="button"
                    className="page-heatmap-tile"
                    style={{
                      backgroundColor: getHeatmapColor(pct),
                      color: getHeatmapTextColor(pct),
                    }}
                    title={`Page ${pg.page}: ${pct.toFixed(1)}% (${pg.matched_words}/${pg.eligible_words} eligible words)`}
                    onClick={() =>
                      onJumpToPassage?.({
                        passageId: pg.primary_passage_id,
                        charStart: pg.char_start,
                      })
                    }
                  >
                    <span className="page-tile-num">p. {pg.page}</span>
                    <span className="page-tile-pct">{pct.toFixed(1)}%</span>
                  </button>
                );
              })}
            </div>
          </div>
        )}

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

      {/* 6. Semantic Passage Review Panel */}
      <section className="panel" aria-labelledby="sem-review-heading" data-testid="analytics-semantic-review">
        <div className="section-header">
          <div>
            <h2 id="sem-review-heading" className="section-heading">
              Semantic passage review (separate from textual similarity)
            </h2>
            <p className="analytics-sub">
              Embedding-based paraphrase and semantic relatedness signals for reviewer inspection.
            </p>
          </div>
          {semReview?.embedding_backend && (
            <span className="status-badge">{semReview.embedding_backend}</span>
          )}
        </div>

        {!semReview ? (
          <p style={{ color: 'var(--text-secondary)', margin: 0, fontSize: '0.88rem' }}>
            Semantic review was not run for this report.
          </p>
        ) : (
          <>
            <div className="kpi-grid" style={{ marginBottom: 14 }}>
              <div className="kpi-card">
                <div className="kpi-label">Semantic review share</div>
                <div className="kpi-value">
                  {Number(semReview.semantic_similarity_percent || 0).toFixed(1)}%
                </div>
              </div>
              <div className="kpi-card">
                <div className="kpi-label">Paraphrase candidates</div>
                <div className="kpi-value">{semReview.paraphrase_candidate_count ?? 0}</div>
              </div>
              <div className="kpi-card">
                <div className="kpi-label">Semantically related</div>
                <div className="kpi-value">{semReview.semantic_related_count ?? 0}</div>
              </div>
              <div className="kpi-card">
                <div className="kpi-label">Max cosine similarity</div>
                <div className="kpi-value">
                  {Number(semReview.max_cosine_similarity || 0).toFixed(2)}
                </div>
              </div>
              <div className="kpi-card">
                <div className="kpi-label">Candidate papers checked</div>
                <div className="kpi-value">{semReview.candidate_papers_checked ?? 0}</div>
              </div>
            </div>

            {semanticSources.length > 0 && (
              <div style={{ marginBottom: 16 }} data-testid="semantic-source-contributions">
                <div className="section-header" style={{ marginBottom: 8 }}>
                  <h3 className="section-heading" style={{ fontSize: '0.9rem' }}>
                    Semantic source contributions (separate from textual similarity)
                  </h3>
                </div>
                <div
                  className="hbar-list"
                  role="list"
                  aria-label="Semantic sources ranked by semantic matched words"
                >
                  {semanticSources.map((src) => {
                    const color = getSemanticColor(src.color_index);
                    const widthPct = Math.max(
                      3,
                      (Number(src.matched_words || 0) / maxSemanticWords) * 100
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
                              S{src.rank}
                            </span>
                            {src.title}
                          </span>
                          <span className="hbar-meta">
                            <strong>{Number(src.semantic_share_percent || 0).toFixed(2)}%</strong> (
                            {Number(src.matched_words || 0).toLocaleString()} words ·{' '}
                            {src.semantic_passage_count}{' '}
                            {src.semantic_passage_count === 1 ? 'passage' : 'passages'} · max cos{' '}
                            {Number(src.max_cosine_similarity || 0).toFixed(2)})
                          </span>
                        </div>
                        <div className="hbar-track">
                          <div
                            className="hbar-fill"
                            style={{ width: `${widthPct}%`, backgroundColor: color.dot }}
                          />
                        </div>
                      </div>
                    );
                  })}
                </div>
              </div>
            )}

            {semMatches.length === 0 ? (
              <p style={{ color: 'var(--text-secondary)', margin: 0, fontSize: '0.86rem' }}>
                No semantic paraphrase candidates exceeded the review threshold across the compared
                papers.
              </p>
            ) : (
              <div className="table-wrap">
                <table className="data-table">
                  <thead>
                    <tr>
                      <th>Type</th>
                      <th className="col-num">Cosine</th>
                      <th>Citation</th>
                      <th>Submitted excerpt</th>
                      <th>Source paper</th>
                      <th className="col-action" />
                    </tr>
                  </thead>
                  <tbody>
                    {semMatches.map((sm) => (
                      <tr key={sm.semantic_id}>
                        <td style={{ whiteSpace: 'nowrap' }}>
                          <span
                            className={`status-badge ${
                              sm.category === 'paraphrase_candidate' ? 'busy' : 'available'
                            }`}
                          >
                            {sm.category === 'paraphrase_candidate'
                              ? 'Paraphrase'
                              : 'Semantic'}
                          </span>
                        </td>
                        <td className="col-num" style={{ fontWeight: 600 }}>
                          {Number(sm.cosine_similarity || 0).toFixed(2)}
                        </td>
                        <td>
                          <span
                            className={`citation-badge ${
                              sm.citation_status === 'cited' ? 'cited' : 'uncited'
                            }`}
                          >
                            {sm.citation_status === 'cited' ? 'Cited' : 'Uncited'}
                          </span>
                        </td>
                        <td style={{ fontSize: '0.82rem', maxWidth: 320 }}>
                          {(sm.query_excerpt || '').slice(0, 140)}
                          {(sm.query_excerpt || '').length > 140 ? '…' : ''}
                        </td>
                        <td style={{ fontSize: '0.82rem' }}>
                          <div style={{ fontWeight: 500 }}>{sm.paper_title}</div>
                          <div style={{ color: 'var(--text-secondary)', fontSize: '0.76rem' }}>
                            p. {sm.source_page_start || 1}
                            {sm.year ? ` · ${sm.year}` : ''}
                          </div>
                        </td>
                        <td className="col-action">
                          <button
                            type="button"
                            className="link-btn"
                            style={{ fontSize: '0.8rem' }}
                            onClick={() =>
                              onJumpToPassage?.({
                                semanticId: sm.semantic_id,
                                charStart: sm.query_char_start,
                              })
                            }
                          >
                            Inspect
                          </button>
                        </td>
                      </tr>
                    ))}
                  </tbody>
                </table>
              </div>
            )}

            {semReview.review_note && (
              <p className="analytics-note">{semReview.review_note}</p>
            )}
          </>
        )}
      </section>

      {/* Paragraph-Level Analysis */}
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

      {/* Document Content Analytics */}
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
                  : 'Modified match'}{' '}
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
