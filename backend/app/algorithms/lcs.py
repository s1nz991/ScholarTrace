"""Bounded token-level Longest Common Subsequence (LCS) for lightly modified passages.

Applies explicit dynamic programming (recurrence + traceback) strictly to bounded
candidate windows retrieved through verified fingerprint anchors.

Important scope disclaimer:
- Token-level LCS detects light edits (small insertions, deletions, and minor
  word substitutions) near verified anchors.
- It is NOT a semantic paraphrase detector and does not claim to detect full
  conceptual rewriting with entirely different vocabulary.
"""

from __future__ import annotations

from dataclasses import dataclass
from typing import List, Sequence, Set, Tuple

from app.algorithms.inverted_index import AnchorMatch
from app.algorithms.merge_sort import merge_sort
from app.algorithms.passage_matcher import MatchedPassage, build_passage_object
from app.algorithms.rolling_hash import DEFAULT_K
from app.algorithms.tokenizer import Token

DEFAULT_MAX_WINDOW_TOKENS: int = 120
DEFAULT_ANCHOR_PADDING: int = 24
DEFAULT_MAX_ANCHOR_GAP: int = 35
DEFAULT_MAX_DIAGONAL_DRIFT: int = 18
DEFAULT_MIN_ALIGNMENT_RATIO: float = 0.55
DEFAULT_MAX_WINDOWS_PER_SOURCE: int = 20


@dataclass(frozen=True)
class LCSResult:
    """Explicit DP output of token-level LCS on two bounded token sequences."""

    length: int
    aligned_pairs: Tuple[Tuple[int, int], ...]  # (local_idx_a, local_idx_b)
    aligned_tokens: Tuple[str, ...]

    def to_dict(self) -> dict:
        return {
            "length": self.length,
            "aligned_pairs": [list(p) for p in self.aligned_pairs],
            "aligned_tokens": list(self.aligned_tokens),
        }


def compute_token_lcs(seq_a: Sequence[str], seq_b: Sequence[str]) -> LCSResult:
    """Compute token-level Longest Common Subsequence via explicit 2D DP table and traceback.

    Recurrence:
        dp[i][j] = 0                                   if i == 0 or j == 0
        dp[i][j] = dp[i-1][j-1] + 1                    if seq_a[i-1] == seq_b[j-1]
        dp[i][j] = max(dp[i-1][j], dp[i][j-1])         otherwise

    Time complexity: O(|seq_a| * |seq_b|)
    Space complexity: O(|seq_a| * |seq_b|)
    """
    m = len(seq_a)
    n = len(seq_b)
    if m == 0 or n == 0:
        return LCSResult(length=0, aligned_pairs=(), aligned_tokens=())

    # Allocate (m + 1) x (n + 1) DP table
    dp: List[List[int]] = [[0] * (n + 1) for _ in range(m + 1)]

    # Bottom-up recurrence fill
    for i in range(1, m + 1):
        word_a = seq_a[i - 1]
        row_cur = dp[i]
        row_prev = dp[i - 1]
        for j in range(1, n + 1):
            if word_a == seq_b[j - 1]:
                row_cur[j] = row_prev[j - 1] + 1
            elif row_prev[j] >= row_cur[j - 1]:
                row_cur[j] = row_prev[j]
            else:
                row_cur[j] = row_cur[j - 1]

    # Explicit traceback from (m, n) to (0, 0)
    pairs: List[Tuple[int, int]] = []
    tokens: List[str] = []
    i, j = m, n
    while i > 0 and j > 0:
        if seq_a[i - 1] == seq_b[j - 1]:
            pairs.append((i - 1, j - 1))
            tokens.append(seq_a[i - 1])
            i -= 1
            j -= 1
        elif dp[i - 1][j] >= dp[i][j - 1]:
            i -= 1
        else:
            j -= 1

    pairs.reverse()
    tokens.reverse()
    return LCSResult(
        length=dp[m][n],
        aligned_pairs=tuple(pairs),
        aligned_tokens=tuple(tokens),
    )


def _cluster_anchors_into_windows(
    verified_anchors: Sequence[AnchorMatch],
    n_q: int,
    n_s: int,
    k: int,
    max_gap: int,
    max_drift: int,
    padding: int,
    max_window_tokens: int,
) -> List[Tuple[int, int, int, int]]:
    """Group nearby monotonically consistent verified anchors into bounded (q_s, q_e, s_s, s_e) windows."""
    if not verified_anchors:
        return []

    ordered = merge_sort(verified_anchors, key=lambda a: (a.query_pos, a.source_pos))

    clusters: List[List[AnchorMatch]] = []
    for anchor in ordered:
        placed = False
        for cluster in reversed(clusters):
            last = cluster[-1]
            dq = anchor.query_pos - last.query_pos
            ds = anchor.source_pos - last.source_pos
            if 0 <= dq <= max_gap and 0 <= ds <= max_gap and abs(dq - ds) <= max_drift:
                # Ensure expanding this cluster won't exceed max_window_tokens
                span_q = (anchor.query_pos + k) - cluster[0].query_pos
                span_s = (anchor.source_pos + k) - cluster[0].source_pos
                if span_q <= max_window_tokens and span_s <= max_window_tokens:
                    cluster.append(anchor)
                    placed = True
                    break
        if not placed:
            clusters.append([anchor])

    windows: List[Tuple[int, int, int, int]] = []
    for cluster in clusters:
        q_min = min(a.query_pos for a in cluster)
        q_max = max(a.query_pos + k for a in cluster)
        s_min = min(a.source_pos for a in cluster)
        s_max = max(a.source_pos + k for a in cluster)

        # Apply symmetric padding up to max_window_tokens so edits flanking anchors can be aligned
        rem_q = max(0, max_window_tokens - (q_max - q_min))
        rem_s = max(0, max_window_tokens - (s_max - s_min))
        pad_q = min(padding, rem_q // 2)
        pad_s = min(padding, rem_s // 2)

        q_start = max(0, q_min - pad_q)
        q_end = min(n_q, q_max + pad_q)
        s_start = max(0, s_min - pad_s)
        s_end = min(n_s, s_max + pad_s)

        # Hard cap window bounds to guarantee bounded O(W^2) complexity
        if q_end - q_start > max_window_tokens:
            q_end = q_start + max_window_tokens
        if s_end - s_start > max_window_tokens:
            s_end = s_start + max_window_tokens

        windows.append((q_start, q_end, s_start, s_end))

    return windows


def _trim_unmatched_edges_and_find_dense_subregion(
    aligned_pairs: Sequence[Tuple[int, int]],
    min_aligned_tokens: int,
    min_ratio: float,
    max_step_gap: int = 6,
) -> Tuple[int, int] | None:
    """Find the longest dense, locally contiguous aligned subsequence inside aligned_pairs.

    Splits on gaps exceeding `max_step_gap` tokens between consecutive aligned pairs so a
    single stray common word far out in the padding cannot stretch a modified passage span
    across unrelated prose.
    """
    m = len(aligned_pairs)
    if m < min_aligned_tokens:
        return None

    # Partition aligned_pairs into locally contiguous runs with step gap <= max_step_gap
    runs: List[Tuple[int, int]] = []
    run_start = 0
    for idx in range(1, m):
        dq = aligned_pairs[idx][0] - aligned_pairs[idx - 1][0]
        ds = aligned_pairs[idx][1] - aligned_pairs[idx - 1][1]
        if dq > max_step_gap or ds > max_step_gap:
            runs.append((run_start, idx - 1))
            run_start = idx
    runs.append((run_start, m - 1))

    best_span: Tuple[int, int] | None = None
    best_count = 0

    for r_start, r_end in runs:
        if r_end - r_start + 1 < min_aligned_tokens:
            continue
        for left in range(r_start, r_end - min_aligned_tokens + 2):
            for right in range(r_end, left + min_aligned_tokens - 2, -1):
                aligned_count = right - left + 1
                if aligned_count <= best_count:
                    break
                q_span = aligned_pairs[right][0] - aligned_pairs[left][0] + 1
                s_span = aligned_pairs[right][1] - aligned_pairs[left][1] + 1
                denom = max(q_span, s_span)
                if denom > 0 and (aligned_count / denom) >= min_ratio:
                    best_count = aligned_count
                    best_span = (left, right)
                    break

    return best_span


def find_modified_passages_for_source(
    doc_id: str,
    query_tokens: Sequence[Token],
    query_text: str,
    source_tokens: Sequence[Token],
    source_text: str,
    verified_anchors: Sequence[AnchorMatch],
    exact_passages: Sequence[MatchedPassage],
    k: int = DEFAULT_K,
    min_passage_length: int = 8,
    max_window_tokens: int = DEFAULT_MAX_WINDOW_TOKENS,
    min_alignment_ratio: float = DEFAULT_MIN_ALIGNMENT_RATIO,
    max_windows: int = DEFAULT_MAX_WINDOWS_PER_SOURCE,
) -> List[MatchedPassage]:
    """Identify lightly modified candidate passages using bounded token-level LCS."""
    if not verified_anchors or not query_tokens or not source_tokens:
        return []

    # Collect query token indices already covered by exact matches from this source
    exact_q_positions: Set[int] = set()
    for p in exact_passages:
        exact_q_positions.update(range(p.query_start_token, p.query_end_token))

    windows = _cluster_anchors_into_windows(
        verified_anchors=verified_anchors,
        n_q=len(query_tokens),
        n_s=len(source_tokens),
        k=k,
        max_gap=DEFAULT_MAX_ANCHOR_GAP,
        max_drift=DEFAULT_MAX_DIAGONAL_DRIFT,
        padding=DEFAULT_ANCHOR_PADDING,
        max_window_tokens=max_window_tokens,
    )

    if not windows:
        return []

    # Prioritize windows with the most uncovered tokens and cap count to keep runtime bounded
    scored_windows = merge_sort(
        windows,
        key=lambda w: -(
            sum(1 for pos in range(w[0], w[1]) if pos not in exact_q_positions)
        ),
    )[:max_windows]

    modified_passages: List[MatchedPassage] = []
    seen_q_spans: List[Tuple[int, int]] = []

    for q_w_start, q_w_end, s_w_start, s_w_end in scored_windows:
        # Build eligible token lists with original document indices
        q_slice_indices = [
            idx for idx in range(q_w_start, q_w_end) if query_tokens[idx].eligible
        ]
        s_slice_indices = [
            idx for idx in range(s_w_start, s_w_end) if source_tokens[idx].eligible
        ]
        if len(q_slice_indices) < min_passage_length or len(s_slice_indices) < min_passage_length:
            continue

        # Skip windows that are already 100% covered by exact matches for this source
        if all(idx in exact_q_positions for idx in q_slice_indices):
            continue

        q_words = [query_tokens[idx].normalized for idx in q_slice_indices]
        s_words = [source_tokens[idx].normalized for idx in s_slice_indices]

        lcs_res = compute_token_lcs(q_words, s_words)
        if lcs_res.length < min_passage_length:
            continue

        # Map local LCS alignment pairs back to document token indices
        doc_pairs = [
            (q_slice_indices[li], s_slice_indices[lj])
            for li, lj in lcs_res.aligned_pairs
        ]

        dense_bounds = _trim_unmatched_edges_and_find_dense_subregion(
            aligned_pairs=doc_pairs,
            min_aligned_tokens=min_passage_length,
            min_ratio=min_alignment_ratio,
        )
        if dense_bounds is None:
            continue

        left_i, right_i = dense_bounds
        sub_pairs = doc_pairs[left_i : right_i + 1]
        q_start = sub_pairs[0][0]
        q_end = sub_pairs[-1][0] + 1
        s_start = sub_pairs[0][1]
        s_end = sub_pairs[-1][1] + 1

        aligned_q = [p[0] for p in sub_pairs]
        aligned_s = [p[1] for p in sub_pairs]

        # Must actually represent a modified passage (not 100% exact) AND add genuinely new aligned tokens
        q_span_len = q_end - q_start
        s_span_len = s_end - s_start
        denom = max(q_span_len, s_span_len)
        ratio = len(aligned_q) / denom if denom > 0 else 0.0

        is_purely_exact = (len(aligned_q) == q_span_len == s_span_len)
        if is_purely_exact:
            continue

        new_aligned_tokens = [pos for pos in aligned_q if pos not in exact_q_positions]
        # Require at least 3 newly aligned tokens not already covered by an exact match from this source
        if len(new_aligned_tokens) < 3:
            continue

        # Deduplicate overlapping modified spans within this source
        overlaps_existing = False
        for prev_s, prev_e in seen_q_spans:
            ov = min(q_end, prev_e) - max(q_start, prev_s)
            if ov > 0 and ov / max(1, q_span_len) >= 0.6:
                overlaps_existing = True
                break
        if overlaps_existing:
            continue

        seen_q_spans.append((q_start, q_end))
        modified_passages.append(
            build_passage_object(
                doc_id=doc_id,
                match_type="potential_modified",
                query_tokens=query_tokens,
                query_text=query_text,
                source_tokens=source_tokens,
                source_text=source_text,
                q_start=q_start,
                q_end=q_end,
                s_start=s_start,
                s_end=s_end,
                aligned_q=aligned_q,
                aligned_s=aligned_s,
                alignment_ratio=ratio,
            )
        )

    return merge_sort(modified_passages, key=lambda p: (p.query_start_token, p.source_start_token))
