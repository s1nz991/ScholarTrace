import React from 'react';
import { ExternalLink, FileText, Layers } from 'lucide-react';
import {
  formatSourceTypeLabel,
  getSourceColor,
  getSourceTypeBadgeClass,
} from './HighlightPalette';

function formatPageRange(start, end) {
  if (!start) return 'p. 1';
  if (!end || start === end) return `p. ${start}`;
  return `pp. ${start}–${end}`;
}

export default function PassageInspector({
  matchingPassages = [],
  activePassageId,
  onSelectPassage,
}) {
  if (!matchingPassages.length) {
    return (
      <div className="card" data-testid="passage-inspector-empty">
        <h3 className="card-title">
          <FileText size={18} /> Passage Source Comparison
        </h3>
        <p style={{ color: 'var(--ink-secondary)', fontSize: '0.9rem', margin: 0 }}>
          Click any highlighted passage in the submitted document (or choose a source card below) to
          inspect the exact side-by-side reference passage, page numbers, and bibliographic metadata.
        </p>
      </div>
    );
  }

  const activePassage =
    matchingPassages.find((p) => p.passage_id === activePassageId) || matchingPassages[0];
  const color = getSourceColor(activePassage.color_index);

  return (
    <div className="card" data-testid="passage-inspector">
      <div
        style={{
          display: 'flex',
          justifyContent: 'space-between',
          alignItems: 'flex-start',
          gap: 10,
          marginBottom: 12,
        }}
      >
        <h3 className="card-title" style={{ margin: 0 }}>
          <FileText size={18} /> Side-by-Side Passage Comparison
        </h3>
        <span
          className={
            activePassage.match_type === 'exact' ? 'badge badge-exact' : 'badge badge-modified'
          }
        >
          {activePassage.match_type === 'exact'
            ? 'Exact Match'
            : `Potential Modified (LCS · ${Math.round((activePassage.alignment_ratio || 0) * 100)}% aligned)`}
        </span>
      </div>

      {/* Multi-source switcher when more than one source matches the clicked passage */}
      {matchingPassages.length > 1 && (
        <div
          style={{
            marginBottom: 14,
            padding: 10,
            borderRadius: 8,
            background: 'var(--surface-muted)',
            border: '1px solid var(--border)',
          }}
          data-testid="multi-source-switcher"
        >
          <div
            style={{
              fontSize: '0.76rem',
              fontWeight: 700,
              textTransform: 'uppercase',
              color: 'var(--ink-secondary)',
              marginBottom: 6,
              display: 'flex',
              alignItems: 'center',
              gap: 6,
            }}
          >
            <Layers size={14} /> {matchingPassages.length} matching source passages cover this segment
          </div>
          <div style={{ display: 'flex', flexWrap: 'wrap', gap: 6 }}>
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
                    background: isSelected ? c.dot : '#ffffff',
                    color: isSelected ? '#ffffff' : 'var(--ink)',
                    borderColor: c.border,
                  }}
                >
                  #{p.source_rank} {p.paper_title.slice(0, 32)}
                  {p.paper_title.length > 32 ? '…' : ''}
                </button>
              );
            })}
          </div>
        </div>
      )}

      {/* Source Metadata Block */}
      <div
        style={{
          padding: 12,
          borderRadius: 8,
          borderLeft: `4px solid ${color.dot}`,
          background: '#f8fafc',
          marginBottom: 14,
        }}
      >
        <div style={{ fontWeight: 700, fontSize: '0.96rem', marginBottom: 4 }}>
          {activePassage.paper_title}
        </div>
        <div style={{ fontSize: '0.84rem', color: 'var(--ink-secondary)', marginBottom: 6 }}>
          {(activePassage.authors || []).join(', ') || 'Unknown Author'}
          {activePassage.year ? ` (${activePassage.year})` : ''}
        </div>
        <div style={{ display: 'flex', flexWrap: 'wrap', gap: 8, alignItems: 'center' }}>
          <span className={getSourceTypeBadgeClass(activePassage.source_type)}>
            {formatSourceTypeLabel(activePassage.source_type)}
          </span>
          <span className="badge badge-uploaded">
            {activePassage.matched_token_count} aligned tokens
          </span>
          {activePassage.doi && (
            <span className="mono" style={{ fontSize: '0.76rem', color: 'var(--ink-secondary)' }}>
              DOI: {activePassage.doi}
            </span>
          )}
          {activePassage.source_url && (
            <a
              href={activePassage.source_url}
              target="_blank"
              rel="noopener noreferrer"
              style={{
                display: 'inline-flex',
                alignItems: 'center',
                gap: 4,
                fontSize: '0.8rem',
                fontWeight: 600,
              }}
            >
              Original Paper <ExternalLink size={12} />
            </a>
          )}
        </div>
      </div>

      {/* Side-by-side Submitted vs Reference Excerpts */}
      <div className="comparison-grid">
        <div>
          <div className="excerpt-header">
            <span>Submitted Passage</span>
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
          <div className="excerpt-header">
            <span>Reference Source Passage</span>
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
