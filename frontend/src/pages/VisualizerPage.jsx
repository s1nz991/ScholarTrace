import React, { useState } from 'react';
import { AlertCircle, Cpu, Play } from 'lucide-react';
import { traceAlgorithms } from '../services/api';

const DEFAULT_DEMO_TEXT =
  'The dominant sequence transduction models are based on complex recurrent or convolutional neural networks that include an encoder and a decoder.';

export default function VisualizerPage() {
  const [inputText, setInputText] = useState(DEFAULT_DEMO_TEXT);
  const [k, setK] = useState(5);
  const [w, setW] = useState(4);
  const [minPassageLength, setMinPassageLength] = useState(8);
  const [enableLcs, setEnableLcs] = useState(true);
  const [loading, setLoading] = useState(false);
  const [error, setError] = useState('');
  const [trace, setTrace] = useState(null);

  async function handleRunTrace(e) {
    e.preventDefault();
    setError('');
    if (!inputText.trim()) {
      setError('Enter a short passage to trace through the DSA pipeline.');
      return;
    }
    setLoading(true);
    try {
      const data = await traceAlgorithms({
        text: inputText,
        k: Number(k),
        w: Number(w),
        min_passage_length: Number(minPassageLength),
        enable_lcs: enableLcs,
      });
      setTrace(data);
    } catch (err) {
      setError(err.message || 'Trace failed.');
    } finally {
      setLoading(false);
    }
  }

  return (
    <div>
      <div className="page-header">
        <div>
          <h1 className="page-title">DSA Algorithm Pipeline Visualizer</h1>
          <p className="page-subtitle">
            Live inspection of every core algorithm stage — real backend outputs from{' '}
            <code>POST /api/algorithms/trace</code> (no static mock data). Built for DSA lab
            demonstration and viva walkthroughs.
          </p>
        </div>
      </div>

      <div className="card" style={{ marginBottom: 20 }}>
        <form onSubmit={handleRunTrace}>
          <div className="form-group">
            <label className="form-label" htmlFor="trace-text">
              Short Academic Input Text (recommended: 15–120 words)
            </label>
            <textarea
              id="trace-text"
              className="textarea"
              style={{ minHeight: 110 }}
              value={inputText}
              onChange={(e) => setInputText(e.target.value)}
            />
          </div>

          <div className="grid-4" style={{ marginBottom: 14 }}>
            <div>
              <label className="form-label" htmlFor="vis-k">
                k-gram Size (k)
              </label>
              <input
                id="vis-k"
                type="number"
                min={2}
                max={12}
                className="input"
                value={k}
                onChange={(e) => setK(e.target.value)}
              />
            </div>
            <div>
              <label className="form-label" htmlFor="vis-w">
                Winnowing Window (w)
              </label>
              <input
                id="vis-w"
                type="number"
                min={1}
                max={12}
                className="input"
                value={w}
                onChange={(e) => setW(e.target.value)}
              />
            </div>
            <div>
              <label className="form-label" htmlFor="vis-min">
                Min Passage Length
              </label>
              <input
                id="vis-min"
                type="number"
                min={3}
                max={50}
                className="input"
                value={minPassageLength}
                onChange={(e) => setMinPassageLength(e.target.value)}
              />
            </div>
            <div style={{ display: 'flex', alignItems: 'flex-end' }}>
              <label className="checkbox-label" style={{ paddingBottom: 10 }}>
                <input
                  type="checkbox"
                  checked={enableLcs}
                  onChange={(e) => setEnableLcs(e.target.checked)}
                />
                Enable bounded LCS
              </label>
            </div>
          </div>

          {error && (
            <div className="alert alert-error">
              <AlertCircle size={18} /> <span>{error}</span>
            </div>
          )}

          <button type="submit" className="btn btn-primary" disabled={loading}>
            {loading ? (
              <>
                <span className="spinner" /> Tracing Algorithms…
              </>
            ) : (
              <>
                <Play size={16} /> Run Live Pipeline Trace
              </>
            )}
          </button>
        </form>
      </div>

      {trace && (
        <div style={{ display: 'flex', flexDirection: 'column', gap: 18 }}>
          {/* Stage 1: Tokenization */}
          <div className="card">
            <h2 className="card-title">
              <Cpu size={18} /> Stage 1: Text Normalization & Tokenization (
              {trace.stage_1_tokenization.total_tokens} tokens,{' '}
              {trace.stage_1_tokenization.eligible_tokens} eligible)
            </h2>
            <div>
              {trace.stage_1_tokenization.tokens.slice(0, 120).map((t) => (
                <span
                  key={t.index}
                  className={`token-chip ${!t.eligible ? 'excluded' : ''}`}
                  title={`Page ${t.page} · chars [${t.char_start}, ${t.char_end})`}
                >
                  <strong>
                    [{t.index}] {t.normalized}
                  </strong>
                  <span style={{ fontSize: '0.7rem', color: 'var(--ink-muted)' }}>
                    raw: "{t.original}" · {t.char_start}..{t.char_end}
                  </span>
                </span>
              ))}
            </div>
          </div>

          {/* Stage 2: Rolling Hash */}
          <div className="card">
            <h2 className="card-title">
              Stage 2: Word-Level k-grams & Rabin–Karp Polynomial Rolling Hash (k=
              {trace.stage_2_rolling_hash.k}, {trace.stage_2_rolling_hash.kgram_count} k-grams)
            </h2>
            <div className="table-wrap" style={{ maxHeight: 280, overflowY: 'auto' }}>
              <table className="data-table">
                <thead>
                  <tr>
                    <th>Token Pos</th>
                    <th>k-gram Sequence</th>
                    <th>61-bit Rolling Hash (Hex)</th>
                    <th>Decimal Value</th>
                  </tr>
                </thead>
                <tbody>
                  {trace.stage_2_rolling_hash.kgrams.slice(0, 100).map((g) => (
                    <tr key={g.position}>
                      <td className="mono">{g.position}</td>
                      <td>{g.kgram_text}</td>
                      <td className="mono">{g.hash_hex}</td>
                      <td className="mono">{g.hash_value}</td>
                    </tr>
                  ))}
                </tbody>
              </table>
            </div>
          </div>

          {/* Stage 3: Winnowing */}
          <div className="card">
            <h2 className="card-title">
              Stage 3: Winnowing Fingerprint Selection — Monotonic Deque (w=
              {trace.stage_3_winnowing.window_size},{' '}
              {trace.stage_3_winnowing.fingerprint_count} fingerprints,{' '}
              {trace.stage_3_winnowing.compression_ratio}× compression)
            </h2>
            <div className="grid-2">
              <div>
                <h4 style={{ margin: '0 0 8px 0' }}>Selected Fingerprints (Deduplicated)</h4>
                <div className="table-wrap" style={{ maxHeight: 260, overflowY: 'auto' }}>
                  <table className="data-table">
                    <thead>
                      <tr>
                        <th>Pos</th>
                        <th>Fingerprint Hex</th>
                        <th>k-gram</th>
                      </tr>
                    </thead>
                    <tbody>
                      {trace.stage_3_winnowing.fingerprints.map((fp) => (
                        <tr key={`${fp.position}-${fp.hash_value}`}>
                          <td className="mono">{fp.position}</td>
                          <td className="mono">{fp.hash_hex}</td>
                          <td>{fp.kgram_text}</td>
                        </tr>
                      ))}
                    </tbody>
                  </table>
                </div>
              </div>
              <div>
                <h4 style={{ margin: '0 0 8px 0' }}>
                  Sliding Window Trace (Rightmost-Minimum Tie-Breaking)
                </h4>
                <div className="table-wrap" style={{ maxHeight: 260, overflowY: 'auto' }}>
                  <table className="data-table">
                    <thead>
                      <tr>
                        <th>Window</th>
                        <th>k-gram Range</th>
                        <th>Chosen Pos</th>
                        <th>Emitted?</th>
                      </tr>
                    </thead>
                    <tbody>
                      {trace.stage_3_winnowing.window_steps.slice(0, 80).map((step) => (
                        <tr key={step.window_index}>
                          <td className="mono">W{step.window_index}</td>
                          <td className="mono">
                            [{step.start_kgram_pos}..{step.end_kgram_pos}]
                          </td>
                          <td className="mono">{step.selected_position}</td>
                          <td>
                            <span
                              className={
                                step.newly_emitted ? 'badge badge-indexed' : 'badge badge-uploaded'
                              }
                            >
                              {step.newly_emitted ? 'Selected' : 'Deduped'}
                            </span>
                          </td>
                        </tr>
                      ))}
                    </tbody>
                  </table>
                </div>
              </div>
            </div>
          </div>

          {/* Stage 4: Inverted Index Lookup */}
          <div className="card">
            <h2 className="card-title">
              Stage 4: Hash-Table Inverted Index Lookup (
              {trace.stage_4_inverted_index.candidate_docs_found} candidate docs out of{' '}
              {trace.stage_4_inverted_index.total_indexed_docs} indexed)
            </h2>
            <p style={{ fontSize: '0.84rem', color: 'var(--ink-secondary)', marginTop: 0 }}>
              Matched query fingerprints: {trace.stage_4_inverted_index.matched_query_fingerprints}{' '}
              · Total candidate anchors: {trace.stage_4_inverted_index.total_candidate_anchors} ·
              Frequency-filtered noisy fingerprints:{' '}
              {trace.stage_4_inverted_index.filtered_noisy_fingerprints}
            </p>
            <div className="table-wrap" style={{ maxHeight: 260, overflowY: 'auto' }}>
              <table className="data-table">
                <thead>
                  <tr>
                    <th>Query Pos</th>
                    <th>Fingerprint</th>
                    <th>k-gram</th>
                    <th>Index Postings Found</th>
                  </tr>
                </thead>
                <tbody>
                  {trace.stage_4_inverted_index.lookup_trace.map((row) => (
                    <tr key={`${row.query_pos}-${row.hash_hex}`}>
                      <td className="mono">{row.query_pos}</td>
                      <td className="mono">{row.hash_hex}</td>
                      <td>{row.kgram_text}</td>
                      <td>
                        {row.filtered ? (
                          <span className="badge badge-modified">Filtered (high frequency)</span>
                        ) : row.hit_count === 0 ? (
                          <span style={{ color: 'var(--ink-muted)' }}>0 hits</span>
                        ) : (
                          row.hits.map((h, idx) => (
                            <div key={idx} style={{ fontSize: '0.8rem' }}>
                              <strong>{h.paper_title}</strong> @ token {h.source_pos}
                            </div>
                          ))
                        )}
                      </td>
                    </tr>
                  ))}
                </tbody>
              </table>
            </div>
          </div>

          {/* Stage 5: Passage Matching */}
          <div className="card">
            <h2 className="card-title">
              Stage 5: Verified Anchor Extension & Bounded LCS (
              {trace.stage_5_passage_matching.verified_anchors} verified anchors,{' '}
              {trace.stage_5_passage_matching.rejected_collisions} collisions rejected)
            </h2>
            {trace.stage_5_passage_matching.exact_matches.length === 0 &&
            trace.stage_5_passage_matching.modified_matches.length === 0 ? (
              <p style={{ color: 'var(--ink-secondary)', margin: 0 }}>
                No passages met the minimum length of {trace.parameters.min_passage_length} tokens
                against the currently indexed corpus.
              </p>
            ) : (
              <div className="table-wrap">
                <table className="data-table">
                  <thead>
                    <tr>
                      <th>Type</th>
                      <th>Reference Paper</th>
                      <th>Query Tokens</th>
                      <th>Source Tokens</th>
                      <th>Matched Excerpt</th>
                    </tr>
                  </thead>
                  <tbody>
                    {[
                      ...trace.stage_5_passage_matching.exact_matches,
                      ...trace.stage_5_passage_matching.modified_matches,
                    ].map((m, i) => (
                      <tr key={i}>
                        <td>
                          <span
                            className={
                              m.match_type === 'exact'
                                ? 'badge badge-exact'
                                : 'badge badge-modified'
                            }
                          >
                            {m.match_type === 'exact' ? 'Exact' : 'LCS Modified'}
                          </span>
                        </td>
                        <td style={{ fontWeight: 600 }}>{m.paper_title}</td>
                        <td className="mono">
                          [{m.query_start_token}, {m.query_end_token}) ({m.matched_token_count} tok)
                        </td>
                        <td className="mono">
                          [{m.source_start_token}, {m.source_end_token})
                        </td>
                        <td style={{ maxWidth: 380 }}>{m.query_excerpt}</td>
                      </tr>
                    ))}
                  </tbody>
                </table>
              </div>
            )}
          </div>

          {/* Stage 6 & 7: Interval Merging & Similarity */}
          <div className="grid-2">
            <div className="card">
              <h2 className="card-title">Stage 6: Interval Sorting & Merging</h2>
              <div style={{ marginBottom: 10 }}>
                <strong>Raw Exact Intervals ({trace.stage_6_interval_merging.raw_exact_intervals.length}):</strong>
                <div className="mono" style={{ marginTop: 4 }}>
                  {trace.stage_6_interval_merging.raw_exact_intervals.length
                    ? trace.stage_6_interval_merging.raw_exact_intervals
                        .map((iv) => `[${iv.start}, ${iv.end})`)
                        .join(', ')
                    : 'None'}
                </div>
              </div>
              <div style={{ marginBottom: 10 }}>
                <strong>
                  Merged Disjoint Exact Intervals (
                  {trace.stage_6_interval_merging.merged_exact_intervals.length}):
                </strong>
                <div className="mono" style={{ marginTop: 4, color: 'var(--brand)' }}>
                  {trace.stage_6_interval_merging.merged_exact_intervals.length
                    ? trace.stage_6_interval_merging.merged_exact_intervals
                        .map((iv) => `[${iv.start}, ${iv.end})`)
                        .join(', ')
                    : 'None'}
                </div>
              </div>
              <div>
                <strong>Additional Non-Overlapping LCS Intervals:</strong>
                <div className="mono" style={{ marginTop: 4, color: 'var(--accent-amber)' }}>
                  {trace.stage_6_interval_merging.additional_approx_intervals.length
                    ? trace.stage_6_interval_merging.additional_approx_intervals
                        .map((iv) => `[${iv.start}, ${iv.end})`)
                        .join(', ')
                    : 'None'}
                </div>
              </div>
            </div>

            <div className="card">
              <h2 className="card-title">Stage 7: Similarity Calculation</h2>
              <div className="mono" style={{ fontSize: '0.84rem', marginBottom: 10 }}>
                {trace.stage_7_similarity.formula}
              </div>
              <ul style={{ margin: 0, paddingLeft: 18, fontSize: '0.9rem' }}>
                <li>
                  Eligible query tokens: <strong>{trace.stage_7_similarity.eligible_query_tokens}</strong>
                </li>
                <li>
                  Unique exact matched tokens:{' '}
                  <strong>{trace.stage_7_similarity.unique_exact_matched_tokens}</strong> (
                  {trace.stage_7_similarity.exact_similarity_percent.toFixed(2)}%)
                </li>
                <li>
                  Additional aligned LCS tokens:{' '}
                  <strong>{trace.stage_7_similarity.unique_additional_approx_tokens}</strong> (+
                  {trace.stage_7_similarity.additional_approx_similarity_percent.toFixed(2)}%)
                </li>
                <li>
                  Overall Similarity:{' '}
                  <strong style={{ color: 'var(--brand)', fontSize: '1.05rem' }}>
                    {trace.stage_7_similarity.overall_similarity_percent.toFixed(2)}%
                  </strong>
                </li>
              </ul>
            </div>
          </div>
        </div>
      )}
    </div>
  );
}
