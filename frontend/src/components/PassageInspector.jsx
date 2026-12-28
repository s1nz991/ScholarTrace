import React from 'react';
import { formatSourceTypeLabel, getSemanticColor, getSourceColor } from './HighlightPalette';

function formatPageRange(start, end) {
  if (!start) return 'p. 1';
  if (!end || start === end) return `p. ${start}`;
  return `pp. ${start}–${end}`;
}

export default function PassageInspector({
  matchingPassages = [],
  activePassageId,
  activeSemanticMatch = null,
  onSelectPassage,
  onClearSelection,
}) {
  if (activeSemanticMatch) {
    const color = getSemanticColor(activeSemanticMatch.semantic_color_index ?? 0);
    const isParaphrase = activeSemanticMatch.category === 'paraphrase_candidate';
    const isCited = activeSemanticMatch.citation_status === 'cited';
    const rankLabel = `S${activeSemanticMatch.semantic_source_rank || 1}`;

    return (
      <div className="inspector-panel semantic-inspector" data-testid="semantic-passage-inspector">
        <div className="inspector-header">
          <h3 className="section-heading" style={{ fontSize: '0.9rem' }}>
            Semantic passage comparison
          </h3>
          <div style={{ display: 'flex', alignItems: 'center', gap: 6, flexWrap: 'wrap' }}>
            <span className={`status-badge ${isParaphrase ? 'busy' : 'available'}`}>
              {isParaphrase ? 'Paraphrase candidate' : 'Semantically related'} · Cosine{' '}
              {Number(activeSemanticMatch.cosine_similarity || 0).toFixed(2)}
            </span>
            {activeSemanticMatch.citation_status && (
              <span
                className={`citation-badge ${isCited ? 'cited' : 'uncited'}`}
                data-testid="passage-citation-badge"
              >
                {isCited
                  ? `Cited${activeSemanticMatch.citation_marker ? ` (${activeSemanticMatch.citation_marker})` : ''}`
                  : 'Uncited'}
              </span>
            )}
            {onClearSelection && (
              <button
                type="button"
                className="link-btn"
                style={{ fontSize: '0.78rem', color: 'var(--text-secondary)' }}
                onClick={onClearSelection}
              >
                Close
              </button>
            )}
          </div>
        </div>

        <div className="inspector-source-meta" style={{ borderLeftColor: color.dot }}>
          <div style={{ fontWeight: 600, fontSize: '0.88rem', lineHeight: 1.35 }}>
            [{rankLabel}] {activeSemanticMatch.paper_title}
          </div>
          <div style={{ fontSize: '0.8rem', color: 'var(--text-secondary)', marginTop: 2 }}>
            {(activeSemanticMatch.authors || []).join(', ') || 'Unknown author'}
            {activeSemanticMatch.year ? ` (${activeSemanticMatch.year})` : ''}
          </div>
          <div
            style={{
              marginTop: 5,
              display: 'flex',
              flexWrap: 'wrap',
              gap: '4px 10px',
              fontSize: '0.78rem',
              color: 'var(--text-secondary)',
            }}
          >
            <span>{formatSourceTypeLabel(activeSemanticMatch.source_type)}</span>
            {activeSemanticMatch.granularity && (
              <span>
                {activeSemanticMatch.granularity === 'paragraph'
                  ? 'Paragraph-level match'
                  : 'Sentence-level match'}
              </span>
            )}
            {activeSemanticMatch.word_count ? (
              <span>{activeSemanticMatch.word_count} words</span>
            ) : null}
            {activeSemanticMatch.doi && <span className="mono">DOI: {activeSemanticMatch.doi}</span>}
            {activeSemanticMatch.source_url && (
              <a href={activeSemanticMatch.source_url} target="_blank" rel="noopener noreferrer">
                View source
              </a>
            )}
          </div>
        </div>

        <div className="excerpt-compare-grid">
          <div>
            <div className="excerpt-label">
              <span>Submitted passage</span>
              <span>
                {formatPageRange(
                  activeSemanticMatch.query_page_start,
                  activeSemanticMatch.query_page_end
                )}
              </span>
            </div>
            <div
              className="excerpt-box"
              style={{ background: color.bg, borderColor: color.border }}
              data-testid="submitted-passage-excerpt"
            >
              {activeSemanticMatch.query_excerpt}
            </div>
          </div>
          <div>
            <div className="excerpt-label">
              <span>Reference passage</span>
              <span>
                {formatPageRange(
                  activeSemanticMatch.source_page_start,
                  activeSemanticMatch.source_page_end
                )}
              </span>
            </div>
            <div className="excerpt-box" data-testid="source-passage-excerpt">
              {activeSemanticMatch.source_excerpt}
            </div>
          </div>
        </div>

        <p style={{ margin: '10px 0 0', fontSize: '0.75rem', color: 'var(--text-secondary)' }}>
          Semantic review match — reported separately from lexical textual similarity for human
          academic inspection.
        </p>
      </div>
    );
  }

  if (!matchingPassages.length) {
    return (
      <div className="inspector-panel" data-testid="passage-inspector-empty">
        <div className="inspector-header" style={{ marginBottom: 6 }}>
          <h3 className="section-heading" style={{ fontSize: '0.9rem' }}>
            Passage comparison
          </h3>
        </div>
        <p style={{ color: 'var(--text-secondary)', fontSize: '0.84rem', margin: 0 }}>
          Select any highlighted lexical or semantic passage in the document or choose a source
          below to compare the submitted text side-by-side with the matching reference excerpt.
        </p>
      </div>
    );
  }

  const activePassage =
    matchingPassages.find((p) => p.passage_id === activePassageId) || matchingPassages[0];
  const color = getSourceColor(activePassage.color_index);
  const isExact = activePassage.match_type === 'exact';
  const isCited = activePassage.citation_status === 'cited';

  return (
    <div className="inspector-panel" data-testid="passage-inspector">
      <div className="inspector-header">
        <h3 className="section-heading" style={{ fontSize: '0.9rem' }}>
          Passage comparison
        </h3>
        <div style={{ display: 'flex', alignItems: 'center', gap: 8, flexWrap: 'wrap' }}>
          <span className="inspector-type">
            {isExact
              ? 'Exact match'
              : `Modified (${Math.round((activePassage.alignment_ratio || 0) * 100)}% aligned)`}
          </span>
          {activePassage.citation_status && (
            <span
              className={`citation-badge ${isCited ? 'cited' : 'uncited'}`}
              data-testid="passage-citation-badge"
            >
              {isCited
                ? `Cited${activePassage.citation_marker ? ` (${activePassage.citation_marker})` : ''}`
                : 'Uncited'}
            </span>
          )}
          {onClearSelection && (
            <button
              type="button"
              className="link-btn"
              style={{ fontSize: '0.78rem', color: 'var(--text-secondary)' }}
              onClick={onClearSelection}
            >
              Close
            </button>
          )}
        </div>
      </div>

      {/* Multi-source switcher when more than one source matches the clicked passage */}
      {matchingPassages.length > 1 && (
        <div className="multi-source-bar" data-testid="multi-source-switcher">
          <div className="multi-source-label">
            {matchingPassages.length} sources match this passage
          </div>
          <div className="multi-source-buttons">
            {matchingPassages.map((p) => {
              const c = getSourceColor(p.color_index);
              const isSelected = p.passage_id === activePassage.passage_id;
              return (
                <button
                  key={p.passage_id}
                  type="button"
                  onClick={() => onSelectPassage(p.passage_id)}
                  className="btn btn-sm"
                  style={{
                    background: isSelected ? c.bg : '#FFFFFF',
                    color: isSelected ? c.text : 'var(--text)',
                    borderColor: isSelected ? c.border : 'var(--border-strong)',
                    fontWeight: isSelected ? 600 : 400,
                    padding: '4px 8px',
                    fontSize: '0.78rem',
                  }}
                >
                  #{p.source_rank} {p.paper_title.slice(0, 28)}
                  {p.paper_title.length > 28 ? '…' : ''}
                </button>
              );
            })}
          </div>
        </div>
      )}

      {/* Source Metadata */}
      <div className="inspector-source-meta" style={{ borderLeftColor: color.dot }}>
        <div style={{ fontWeight: 600, fontSize: '0.88rem', lineHeight: 1.35 }}>
          [{activePassage.source_rank}] {activePassage.paper_title}
        </div>
        <div style={{ fontSize: '0.8rem', color: 'var(--text-secondary)', marginTop: 2 }}>
          {(activePassage.authors || []).join(', ') || 'Unknown author'}
          {activePassage.year ? ` (${activePassage.year})` : ''}
        </div>
        <div
          style={{
            marginTop: 5,
            display: 'flex',
            flexWrap: 'wrap',
            gap: '4px 10px',
            fontSize: '0.78rem',
            color: 'var(--text-secondary)',
          }}
        >
          <span>{formatSourceTypeLabel(activePassage.source_type)}</span>
          <span>{activePassage.matched_token_count} matching words</span>
          {activePassage.doi && <span className="mono">DOI: {activePassage.doi}</span>}
          {activePassage.source_url && (
            <a href={activePassage.source_url} target="_blank" rel="noopener noreferrer">
              View source
            </a>
          )}
        </div>
      </div>

      {/* Side-by-side Submitted vs Reference Excerpts */}
      <div className="excerpt-compare-grid">
        <div>
          <div className="excerpt-label">
            <span>Submitted passage</span>
            <span>
              {formatPageRange(activePassage.query_page_start, activePassage.query_page_end)}
            </span>
          </div>
          <div
            className="excerpt-box"
            style={{ background: color.bg, borderColor: color.border }}
            data-testid="submitted-passage-excerpt"
          >
            {activePassage.query_excerpt}
          </div>
        </div>
        <div>
          <div className="excerpt-label">
            <span>Reference passage</span>
            <span>
              {formatPageRange(activePassage.source_page_start, activePassage.source_page_end)}
            </span>
          </div>
          <div className="excerpt-box" data-testid="source-passage-excerpt">
            {activePassage.source_excerpt}
          </div>
        </div>
      </div>
    </div>
  );
}
