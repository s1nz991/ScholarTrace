"""End-to-end similarity engine combining all ScholarTrace DSA modules.

Pipeline:
1. Tokenization & normalization (with optional quote/bibliography exclusion).
2. Rabin-Karp polynomial rolling hash over k-grams (default k = 5).
3. Winnowing fingerprint selection via monotonic deque (default w = 4).
4. Hash-table inverted index candidate retrieval.
5. Verified anchor matching & bidirectional exact passage extension (default min = 8).
6. Bounded token-level LCS on candidate windows for lightly modified passages.
7. Interval sorting & merging on query token offsets (zero double-counting).
8. Explicit Merge Sort ranking of reference sources with deterministic tie-breaking.
"""

from __future__ import annotations

import time
from dataclasses import dataclass, field
from typing import Dict, List, Mapping, Optional, Sequence, Set, Tuple

from app.algorithms.intervals import (
    TokenInterval,
    compute_exact_and_additional_approx_coverage,
    merge_intervals,
    positions_to_intervals,
)
from app.algorithms.inverted_index import CandidateRetrievalResult, FingerprintInvertedIndex
from app.algorithms.lcs import (
    DEFAULT_MAX_WINDOW_TOKENS,
    DEFAULT_MIN_ALIGNMENT_RATIO,
    find_modified_passages_for_source,
)
from app.algorithms.merge_sort import merge_sort
from app.algorithms.passage_matcher import (
    DEFAULT_MIN_PASSAGE_LENGTH,
    MatchedPassage,
    match_exact_passages_for_source,
)
from app.algorithms.rolling_hash import DEFAULT_K, compute_rolling_hashes
from app.algorithms.tokenizer import TokenizedDocument
from app.algorithms.winnowing import DEFAULT_WINDOW_SIZE, winnow_with_trace


@dataclass
class AnalysisConfig:
    """Configurable parameters for the similarity detection pipeline."""

    k: int = DEFAULT_K
    w: int = DEFAULT_WINDOW_SIZE
    min_passage_length: int = DEFAULT_MIN_PASSAGE_LENGTH
    enable_lcs: bool = True
    max_lcs_window: int = DEFAULT_MAX_WINDOW_TOKENS
    min_lcs_alignment_ratio: float = DEFAULT_MIN_ALIGNMENT_RATIO
    exclude_bibliography: bool = False
    exclude_quotes: bool = False


@dataclass
class SourceSimilarityResult:
    """Per-source similarity metrics and matched passages for one reference paper."""

    doc_id: str
    exact_matched_tokens: int
    additional_approx_tokens: int
    total_matched_tokens: int
    exact_similarity_percent: float
    additional_approx_percent: float
    total_similarity_percent: float
    exact_passage_count: int
    modified_passage_count: int
    rejected_collisions: int
    passages: List[MatchedPassage] = field(default_factory=list)
    exact_intervals: List[TokenInterval] = field(default_factory=list)


@dataclass
class SimilarityAnalysisResult:
    """Complete similarity analysis output with global, per-source, and timing metrics."""

    overall_similarity_percent: float
    exact_similarity_percent: float
    additional_approx_similarity_percent: float
    total_query_tokens: int
    eligible_query_tokens: int
    excluded_bibliography_tokens: int
    excluded_quote_tokens: int
    unique_exact_matched_tokens: int
    unique_additional_approx_tokens: int
    unique_total_matched_tokens: int
    merged_exact_intervals: List[TokenInterval]
    additional_approx_intervals: List[TokenInterval]
    ranked_sources: List[SourceSimilarityResult]
    all_passages: List[MatchedPassage]
    query_fingerprint_count: int
    candidate_doc_count: int
    total_indexed_docs: int
    filtered_noisy_fingerprints: int
    total_rejected_collisions: int
    execution_time_ms: float
    config: AnalysisConfig


def _safe_percent(numerator: int, denominator: int) -> float:
    """Compute bounded percentage strictly in [0.0, 100.0]."""
    if denominator <= 0:
        return 0.0
    raw = (numerator / denominator) * 100.0
    bounded = max(0.0, min(100.0, raw))
    return round(bounded, 2)


def analyze_document_against_index(
    query_doc: TokenizedDocument,
    inverted_index: FingerprintInvertedIndex,
    reference_docs: Mapping[str, TokenizedDocument],
    config: Optional[AnalysisConfig] = None,
    exclude_doc_ids: Optional[Set[str]] = None,
) -> SimilarityAnalysisResult:
    """Execute the full ScholarTrace DSA pipeline on a tokenized query document."""
    cfg = config or AnalysisConfig()
    start_time = time.perf_counter()

    eligible_positions = {t.index for t in query_doc.tokens if t.eligible}
    eligible_count = len(eligible_positions)
    total_count = len(query_doc.tokens)

    if eligible_count == 0:
        raise ValueError(
            "Document contains no eligible text tokens after normalization and exclusions."
        )

    # Step 1 & 2: Polynomial rolling hash over k-grams + Winnowing fingerprint selection
    query_kgrams = compute_rolling_hashes(query_doc.tokens, k=cfg.k, eligible_only=True)
    query_fingerprints, _ = winnow_with_trace(query_kgrams, window_size=cfg.w)

    # Step 3: Hash-table inverted index candidate retrieval
    retrieval: CandidateRetrievalResult = inverted_index.retrieve_candidates(
        query_fingerprints=query_fingerprints,
        exclude_doc_ids=exclude_doc_ids,
        record_trace=False,
    )

    global_exact_intervals: List[TokenInterval] = []
    global_approx_positions: Set[int] = set()
    all_passages: List[MatchedPassage] = []
    source_results: List[SourceSimilarityResult] = []
    total_rejected_collisions = 0

    # Step 4 & 5: Per-candidate exact anchor matching + bounded LCS modified matching
    for doc_id, anchors in retrieval.candidates_by_doc.items():
        ref_doc = reference_docs.get(doc_id)
        if ref_doc is None:
            continue

        exact_outcome = match_exact_passages_for_source(
            doc_id=doc_id,
            query_tokens=query_doc.tokens,
            query_text=query_doc.full_text,
            source_tokens=ref_doc.tokens,
            source_text=ref_doc.full_text,
            anchors=anchors,
            k=cfg.k,
            min_passage_length=cfg.min_passage_length,
        )
        total_rejected_collisions += exact_outcome.rejected_collisions

        modified_passages: List[MatchedPassage] = []
        if cfg.enable_lcs and exact_outcome.verified_anchors:
            modified_passages = find_modified_passages_for_source(
                doc_id=doc_id,
                query_tokens=query_doc.tokens,
                query_text=query_doc.full_text,
                source_tokens=ref_doc.tokens,
                source_text=ref_doc.full_text,
                verified_anchors=exact_outcome.verified_anchors,
                exact_passages=exact_outcome.passages,
                k=cfg.k,
                min_passage_length=cfg.min_passage_length,
                max_window_tokens=cfg.max_lcs_window,
                min_alignment_ratio=cfg.min_lcs_alignment_ratio,
            )

        if not exact_outcome.passages and not modified_passages:
            continue

        # Per-source interval merging (prevents double-counting within the same source)
        src_exact_ivs = [
            TokenInterval(start=p.query_start_token, end=p.query_end_token)
            for p in exact_outcome.passages
        ]
        src_approx_positions: Set[int] = set()
        for mp in modified_passages:
            src_approx_positions.update(mp.aligned_query_positions)

        (
            src_merged_exact,
            src_add_approx_pos,
            src_exact_cnt,
            src_add_approx_cnt,
        ) = compute_exact_and_additional_approx_coverage(
            exact_intervals=src_exact_ivs,
            approx_aligned_positions=src_approx_positions,
            eligible_positions=eligible_positions,
        )

        src_total_cnt = src_exact_cnt + src_add_approx_cnt
        if src_total_cnt == 0:
            continue

        global_exact_intervals.extend(src_merged_exact)
        global_approx_positions.update(src_approx_positions)

        combined_passages = merge_sort(
            [*exact_outcome.passages, *modified_passages],
            key=lambda p: (p.query_start_token, 0 if p.match_type == "exact" else 1, p.source_start_token),
        )
        all_passages.extend(combined_passages)

        source_results.append(
            SourceSimilarityResult(
                doc_id=doc_id,
                exact_matched_tokens=src_exact_cnt,
                additional_approx_tokens=src_add_approx_cnt,
                total_matched_tokens=src_total_cnt,
                exact_similarity_percent=_safe_percent(src_exact_cnt, eligible_count),
                additional_approx_percent=_safe_percent(src_add_approx_cnt, eligible_count),
                total_similarity_percent=_safe_percent(src_total_cnt, eligible_count),
                exact_passage_count=len(exact_outcome.passages),
                modified_passage_count=len(modified_passages),
                rejected_collisions=exact_outcome.rejected_collisions,
                passages=combined_passages,
                exact_intervals=src_merged_exact,
            )
        )

    # Step 6: Global interval merging across ALL matching sources (strictly prevents double-counting)
    (
        merged_global_exact,
        additional_approx_set,
        unique_exact_count,
        unique_add_approx_count,
    ) = compute_exact_and_additional_approx_coverage(
        exact_intervals=global_exact_intervals,
        approx_aligned_positions=global_approx_positions,
        eligible_positions=eligible_positions,
    )
    additional_approx_intervals = positions_to_intervals(additional_approx_set)
    unique_total_count = unique_exact_count + unique_add_approx_count

    # Step 7: Explicit Merge Sort ranking with deterministic tie-breaking by stable doc_id
    ranked_sources = merge_sort(
        source_results,
        key=lambda s: (-s.total_matched_tokens, -s.exact_matched_tokens, s.doc_id),
    )

    ordered_all_passages = merge_sort(
        all_passages,
        key=lambda p: (p.query_start_token, 0 if p.match_type == "exact" else 1, p.doc_id, p.source_start_token),
    )

    elapsed_ms = (time.perf_counter() - start_time) * 1000.0

    return SimilarityAnalysisResult(
        overall_similarity_percent=_safe_percent(unique_total_count, eligible_count),
        exact_similarity_percent=_safe_percent(unique_exact_count, eligible_count),
        additional_approx_similarity_percent=_safe_percent(unique_add_approx_count, eligible_count),
        total_query_tokens=total_count,
        eligible_query_tokens=eligible_count,
        excluded_bibliography_tokens=query_doc.excluded_bibliography_count,
        excluded_quote_tokens=query_doc.excluded_quote_count,
        unique_exact_matched_tokens=unique_exact_count,
        unique_additional_approx_tokens=unique_add_approx_count,
        unique_total_matched_tokens=unique_total_count,
        merged_exact_intervals=merged_global_exact,
        additional_approx_intervals=additional_approx_intervals,
        ranked_sources=ranked_sources,
        all_passages=ordered_all_passages,
        query_fingerprint_count=len(query_fingerprints),
        candidate_doc_count=len(retrieval.candidates_by_doc),
        total_indexed_docs=retrieval.total_indexed_docs,
        filtered_noisy_fingerprints=retrieval.filtered_noisy_fingerprints,
        total_rejected_collisions=total_rejected_collisions,
        execution_time_ms=round(elapsed_ms, 3),
        config=cfg,
    )


def trace_algorithm_pipeline(
    query_doc: TokenizedDocument,
    inverted_index: FingerprintInvertedIndex,
    reference_docs: Mapping[str, TokenizedDocument],
    paper_titles: Mapping[str, str],
    config: Optional[AnalysisConfig] = None,
) -> dict:
    """Run every DSA stage on a short input and return real intermediate outputs for visualization."""
    cfg = config or AnalysisConfig()
    eligible_positions = {t.index for t in query_doc.tokens if t.eligible}
    eligible_count = len(eligible_positions)

    # 1. Tokenization
    tokens_out = [t.to_dict() for t in query_doc.tokens]

    # 2. Rolling hash k-grams
    kgrams = compute_rolling_hashes(query_doc.tokens, k=cfg.k, eligible_only=True)
    kgrams_out = [g.to_dict() for g in kgrams]

    # 3. Winnowing with sliding window trace
    fingerprints, winnow_steps = winnow_with_trace(kgrams, window_size=cfg.w)
    fingerprints_out = [f.to_dict() for f in fingerprints]
    winnow_steps_out = [s.to_dict() for s in winnow_steps]

    # 4. Inverted index lookup
    retrieval = inverted_index.retrieve_candidates(
        query_fingerprints=fingerprints,
        record_trace=True,
        trace_limit=120,
    )
    for item in retrieval.lookup_trace:
        for hit in item["hits"]:
            hit["paper_title"] = paper_titles.get(hit["doc_id"], hit["doc_id"])

    # 5. Anchor verification, exact extension, and bounded LCS
    exact_matches_out: List[dict] = []
    modified_matches_out: List[dict] = []
    raw_intervals: List[TokenInterval] = []
    approx_positions: Set[int] = set()
    total_verified_anchors = 0
    total_rejected_collisions = 0

    for doc_id, anchors in retrieval.candidates_by_doc.items():
        ref_doc = reference_docs.get(doc_id)
        if ref_doc is None:
            continue
        exact_outcome = match_exact_passages_for_source(
            doc_id=doc_id,
            query_tokens=query_doc.tokens,
            query_text=query_doc.full_text,
            source_tokens=ref_doc.tokens,
            source_text=ref_doc.full_text,
            anchors=anchors,
            k=cfg.k,
            min_passage_length=cfg.min_passage_length,
        )
        total_verified_anchors += len(exact_outcome.verified_anchors)
        total_rejected_collisions += exact_outcome.rejected_collisions

        for p in exact_outcome.passages:
            raw_intervals.append(TokenInterval(start=p.query_start_token, end=p.query_end_token))
            d = p.to_dict()
            d["paper_title"] = paper_titles.get(doc_id, doc_id)
            exact_matches_out.append(d)

        if cfg.enable_lcs and exact_outcome.verified_anchors:
            mod_list = find_modified_passages_for_source(
                doc_id=doc_id,
                query_tokens=query_doc.tokens,
                query_text=query_doc.full_text,
                source_tokens=ref_doc.tokens,
                source_text=ref_doc.full_text,
                verified_anchors=exact_outcome.verified_anchors,
                exact_passages=exact_outcome.passages,
                k=cfg.k,
                min_passage_length=cfg.min_passage_length,
                max_window_tokens=cfg.max_lcs_window,
                min_alignment_ratio=cfg.min_lcs_alignment_ratio,
            )
            for mp in mod_list:
                approx_positions.update(mp.aligned_query_positions)
                d = mp.to_dict()
                d["paper_title"] = paper_titles.get(doc_id, doc_id)
                modified_matches_out.append(d)

    # 6. Interval merging
    merged_exact, add_approx_pos, exact_cnt, add_approx_cnt = compute_exact_and_additional_approx_coverage(
        exact_intervals=raw_intervals,
        approx_aligned_positions=approx_positions,
        eligible_positions=eligible_positions,
    )
    add_approx_ivs = positions_to_intervals(add_approx_pos)
    total_matched = exact_cnt + add_approx_cnt

    return {
        "parameters": {
            "k": cfg.k,
            "w": cfg.w,
            "min_passage_length": cfg.min_passage_length,
            "enable_lcs": cfg.enable_lcs,
            "exclude_bibliography": cfg.exclude_bibliography,
            "exclude_quotes": cfg.exclude_quotes,
        },
        "stage_1_tokenization": {
            "total_tokens": len(tokens_out),
            "eligible_tokens": eligible_count,
            "tokens": tokens_out,
        },
        "stage_2_rolling_hash": {
            "k": cfg.k,
            "kgram_count": len(kgrams_out),
            "kgrams": kgrams_out,
        },
        "stage_3_winnowing": {
            "window_size": cfg.w,
            "fingerprint_count": len(fingerprints_out),
            "compression_ratio": round(len(kgrams_out) / max(1, len(fingerprints_out)), 2) if kgrams_out else 0.0,
            "fingerprints": fingerprints_out,
            "window_steps": winnow_steps_out,
        },
        "stage_4_inverted_index": {
            "total_indexed_docs": retrieval.total_indexed_docs,
            "candidate_docs_found": len(retrieval.candidates_by_doc),
            "matched_query_fingerprints": retrieval.matched_query_fingerprints,
            "filtered_noisy_fingerprints": retrieval.filtered_noisy_fingerprints,
            "total_candidate_anchors": retrieval.total_candidate_anchors,
            "lookup_trace": retrieval.lookup_trace,
        },
        "stage_5_passage_matching": {
            "verified_anchors": total_verified_anchors,
            "rejected_collisions": total_rejected_collisions,
            "exact_matches": exact_matches_out,
            "modified_matches": modified_matches_out,
        },
        "stage_6_interval_merging": {
            "raw_exact_intervals": [iv.to_dict() for iv in raw_intervals],
            "merged_exact_intervals": [iv.to_dict() for iv in merged_exact],
            "additional_approx_intervals": [iv.to_dict() for iv in add_approx_ivs],
        },
        "stage_7_similarity": {
            "eligible_query_tokens": eligible_count,
            "unique_exact_matched_tokens": exact_cnt,
            "unique_additional_approx_tokens": add_approx_cnt,
            "unique_total_matched_tokens": total_matched,
            "exact_similarity_percent": _safe_percent(exact_cnt, eligible_count),
            "additional_approx_similarity_percent": _safe_percent(add_approx_cnt, eligible_count),
            "overall_similarity_percent": _safe_percent(total_matched, eligible_count),
            "formula": "unique_matched_eligible_query_tokens / total_eligible_query_tokens * 100",
        },
    }
