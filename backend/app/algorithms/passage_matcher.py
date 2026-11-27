"""Verified passage matching via anchor validation and bidirectional extension.

Algorithm:
1. Validate every candidate fingerprint anchor with exact k-gram token equality
   (eliminating hash collisions).
2. Group and sort verified anchors by compatible offset diagonal `d = query_pos - source_pos`
   using explicit Merge Sort.
3. For each uncovered anchor, extend left and right token-by-token while tokens remain
   eligible and normalized words match exactly.
4. Retain passages meeting `min_passage_length` (default 8 words).
5. Deduplicate overlapping matches within the same (query, source) document pair while
   preserving matches from distinct source papers.
"""

from __future__ import annotations

from dataclasses import dataclass, field
from typing import Dict, List, Sequence, Tuple

from app.algorithms.inverted_index import AnchorMatch
from app.algorithms.merge_sort import merge_sort
from app.algorithms.rolling_hash import DEFAULT_K, verify_kgram_match
from app.algorithms.tokenizer import Token

DEFAULT_MIN_PASSAGE_LENGTH: int = 8


@dataclass(frozen=True)
class MatchedPassage:
    """Verified matching passage between a submitted query document and a reference paper."""

    doc_id: str
    match_type: str  # "exact" or "potential_modified"
    query_start_token: int
    query_end_token: int  # exclusive
    source_start_token: int
    source_end_token: int  # exclusive
    query_char_start: int
    query_char_end: int
    source_char_start: int
    source_char_end: int
    query_page_start: int
    query_page_end: int
    source_page_start: int
    source_page_end: int
    matched_token_count: int
    aligned_query_positions: Tuple[int, ...] = ()
    aligned_source_positions: Tuple[int, ...] = ()
    alignment_ratio: float = 1.0
    query_excerpt: str = ""
    source_excerpt: str = ""

    def to_dict(self) -> dict:
        return {
            "doc_id": self.doc_id,
            "match_type": self.match_type,
            "query_start_token": self.query_start_token,
            "query_end_token": self.query_end_token,
            "source_start_token": self.source_start_token,
            "source_end_token": self.source_end_token,
            "query_char_start": self.query_char_start,
            "query_char_end": self.query_char_end,
            "source_char_start": self.source_char_start,
            "source_char_end": self.source_char_end,
            "query_page_start": self.query_page_start,
            "query_page_end": self.query_page_end,
            "source_page_start": self.source_page_start,
            "source_page_end": self.source_page_end,
            "matched_token_count": self.matched_token_count,
            "aligned_query_positions": list(self.aligned_query_positions),
            "aligned_source_positions": list(self.aligned_source_positions),
            "alignment_ratio": round(self.alignment_ratio, 4),
            "query_excerpt": self.query_excerpt,
            "source_excerpt": self.source_excerpt,
        }


@dataclass
class SourceMatchingOutcome:
    """Detailed exact-matching outcome for a single candidate reference document."""

    doc_id: str
    passages: List[MatchedPassage] = field(default_factory=list)
    verified_anchors: List[AnchorMatch] = field(default_factory=list)
    rejected_collisions: int = 0
    raw_extended_count: int = 0


def build_passage_object(
    doc_id: str,
    match_type: str,
    query_tokens: Sequence[Token],
    query_text: str,
    source_tokens: Sequence[Token],
    source_text: str,
    q_start: int,
    q_end: int,
    s_start: int,
    s_end: int,
    aligned_q: Sequence[int],
    aligned_s: Sequence[int],
    alignment_ratio: float,
) -> MatchedPassage:
    """Construct a MatchedPassage with accurate character offsets, pages, and excerpts."""
    q_first = query_tokens[q_start]
    q_last = query_tokens[q_end - 1]
    s_first = source_tokens[s_start]
    s_last = source_tokens[s_end - 1]

    q_char_start = q_first.char_start
    q_char_end = q_last.char_end
    s_char_start = s_first.char_start
    s_char_end = s_last.char_end

    q_excerpt = query_text[q_char_start:q_char_end] if query_text else " ".join(
        t.original for t in query_tokens[q_start:q_end]
    )
    s_excerpt = source_text[s_char_start:s_char_end] if source_text else " ".join(
        t.original for t in source_tokens[s_start:s_end]
    )

    return MatchedPassage(
        doc_id=doc_id,
        match_type=match_type,
        query_start_token=q_start,
        query_end_token=q_end,
        source_start_token=s_start,
        source_end_token=s_end,
        query_char_start=q_char_start,
        query_char_end=q_char_end,
        source_char_start=s_char_start,
        source_char_end=s_char_end,
        query_page_start=q_first.page,
        query_page_end=q_last.page,
        source_page_start=s_first.page,
        source_page_end=s_last.page,
        matched_token_count=len(aligned_q),
        aligned_query_positions=tuple(aligned_q),
        aligned_source_positions=tuple(aligned_s),
        alignment_ratio=alignment_ratio,
        query_excerpt=q_excerpt,
        source_excerpt=s_excerpt,
    )


def _deduplicate_source_exact_passages(
    raw_spans: List[Tuple[int, int, int, int]],
) -> List[Tuple[int, int, int, int]]:
    """Deduplicate exact spans (q_start, q_end, s_start, s_end) for a single source document.

    Removes exact duplicates and spans fully subsumed by a longer match on the query side.
    When two spans partially overlap on the query side (e.g., repeated phrase in the source
    matching the same query segment), trims or prefers the longer match to keep attribution clean.
    """
    if not raw_spans:
        return []

    # Sort by longest span first, then earliest query_start, then earliest source_start
    ordered = merge_sort(
        raw_spans,
        key=lambda sp: (-(sp[1] - sp[0]), sp[0], sp[2]),
    )

    accepted: List[Tuple[int, int, int, int]] = []
    for cand in ordered:
        cq_s, cq_e, cs_s, cs_e = cand
        subsumed = False
        for aq_s, aq_e, as_s, as_e in accepted:
            # Fully contained in an already accepted longer match on query side
            if aq_s <= cq_s and cq_e <= aq_e:
                subsumed = True
                break
            # Substantial overlap (>= 70% of candidate) on query side within the SAME source doc
            overlap = min(cq_e, aq_e) - max(cq_s, aq_s)
            if overlap > 0 and overlap / max(1, cq_e - cq_s) >= 0.7:
                subsumed = True
                break
        if not subsumed:
            accepted.append(cand)

    return merge_sort(accepted, key=lambda sp: (sp[0], sp[2]))


def match_exact_passages_for_source(
    doc_id: str,
    query_tokens: Sequence[Token],
    query_text: str,
    source_tokens: Sequence[Token],
    source_text: str,
    anchors: Sequence[AnchorMatch],
    k: int = DEFAULT_K,
    min_passage_length: int = DEFAULT_MIN_PASSAGE_LENGTH,
) -> SourceMatchingOutcome:
    """Verify candidate anchors and bidirectionally extend them into exact matching passages."""
    outcome = SourceMatchingOutcome(doc_id=doc_id)
    if not anchors or not query_tokens or not source_tokens:
        return outcome

    # 1. Verify exact k-gram equality to reject hash collisions
    verified: List[AnchorMatch] = []
    seen_pairs = set()
    for anchor in anchors:
        pair = (anchor.query_pos, anchor.source_pos)
        if pair in seen_pairs:
            continue
        seen_pairs.add(pair)
        if verify_kgram_match(query_tokens, anchor.query_pos, source_tokens, anchor.source_pos, k=k):
            verified.append(anchor)
        else:
            outcome.rejected_collisions += 1

    outcome.verified_anchors = verified
    if not verified:
        return outcome

    # 2. Group anchors by diagonal d = query_pos - source_pos and sort by query_pos
    sorted_anchors = merge_sort(
        verified,
        key=lambda a: (a.query_pos - a.source_pos, a.query_pos),
    )

    # Track already-extended spans per diagonal so redundant anchors on the same match are skipped in O(1)
    diagonal_last_end: Dict[int, int] = {}
    raw_spans: List[Tuple[int, int, int, int]] = []
    n_q = len(query_tokens)
    n_s = len(source_tokens)

    for anchor in sorted_anchors:
        diag = anchor.query_pos - anchor.source_pos
        if diag in diagonal_last_end and anchor.query_pos < diagonal_last_end[diag]:
            continue

        q_left = anchor.query_pos
        s_left = anchor.source_pos
        q_right = anchor.query_pos + k
        s_right = anchor.source_pos + k

        # Extend left
        while (
            q_left > 0
            and s_left > 0
            and query_tokens[q_left - 1].eligible
            and source_tokens[s_left - 1].eligible
            and query_tokens[q_left - 1].normalized == source_tokens[s_left - 1].normalized
        ):
            q_left -= 1
            s_left -= 1

        # Extend right
        while (
            q_right < n_q
            and s_right < n_s
            and query_tokens[q_right].eligible
            and source_tokens[s_right].eligible
            and query_tokens[q_right].normalized == source_tokens[s_right].normalized
        ):
            q_right += 1
            s_right += 1

        diagonal_last_end[diag] = q_right
        outcome.raw_extended_count += 1

        match_len = q_right - q_left
        if match_len >= min_passage_length:
            raw_spans.append((q_left, q_right, s_left, s_right))

    # 3. Deduplicate overlapping matches within this source paper
    deduped = _deduplicate_source_exact_passages(raw_spans)

    for q_s, q_e, s_s, s_e in deduped:
        aligned_q = list(range(q_s, q_e))
        aligned_s = list(range(s_s, s_e))
        outcome.passages.append(
            build_passage_object(
                doc_id=doc_id,
                match_type="exact",
                query_tokens=query_tokens,
                query_text=query_text,
                source_tokens=source_tokens,
                source_text=source_text,
                q_start=q_s,
                q_end=q_e,
                s_start=s_s,
                s_end=s_e,
                aligned_q=aligned_q,
                aligned_s=aligned_s,
                alignment_ratio=1.0,
            )
        )

    return outcome
