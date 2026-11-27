"""Comprehensive unit tests for all ScholarTrace core DSA algorithms.

Covers mandatory test requirements:
1. Identical documents (100% similarity)
2. Completely unrelated documents (0% similarity)
3. Partial copied paragraph
4. Multiple passages copied from different papers
5. Repeated matching passages
6. Overlapping matches (no double-counting)
7. One passage appearing in multiple source papers
8. Case, punctuation, ligature, and line-break hyphenation differences
9. Small insertions and deletions
10. Lightly modified candidate passages (bounded LCS)
11. Hash collision rejection
12. Empty documents
13. Very short documents
17. Monotonic deque correctness (vs naive O(n*w) Winnowing reference)
18. Rolling hash equivalence to full hash recomputation
Plus explicit Merge Sort stability/tie-breaking and optional exclusions.
"""

from __future__ import annotations

import random

import pytest

from app.algorithms.intervals import TokenInterval, merge_intervals
from app.algorithms.inverted_index import AnchorMatch, FingerprintInvertedIndex
from app.algorithms.lcs import compute_token_lcs
from app.algorithms.merge_sort import merge_sort
from app.algorithms.passage_matcher import match_exact_passages_for_source
from app.algorithms.rolling_hash import (
    DEFAULT_K,
    DEFAULT_KGRAM_BASE,
    DEFAULT_MOD,
    KGramHash,
    compute_kgram_hash_direct,
    compute_rolling_hashes,
)
from app.algorithms.similarity import AnalysisConfig, analyze_document_against_index
from app.algorithms.tokenizer import tokenize_pages, tokenize_text
from app.algorithms.winnowing import DEFAULT_WINDOW_SIZE, winnow


def _index_docs(docs_map: dict[str, str], k: int = DEFAULT_K, w: int = DEFAULT_WINDOW_SIZE):
    idx = FingerprintInvertedIndex()
    tok_docs = {}
    for doc_id, text in docs_map.items():
        td = tokenize_text(text, doc_id=doc_id)
        tok_docs[doc_id] = td
        kgrams = compute_rolling_hashes(td.tokens, k=k, eligible_only=True)
        fps = winnow(kgrams, window_size=w)
        idx.insert_document(doc_id, fps)
    return idx, tok_docs


# --- Test 1: Identical documents ---
def test_01_identical_documents_yield_100_percent():
    text = (
        "Transformer architectures rely entirely on self-attention mechanisms to model global "
        "dependencies between input and output sequences without recurrence or convolution layers. "
        "Multi-head attention projects queries, keys, and values into distinct representation subspaces "
        "so the model can jointly attend to information at different positions."
    )
    idx, refs = _index_docs({"ref_1": text})
    query = tokenize_text(text, doc_id="query")

    res = analyze_document_against_index(query, idx, refs)
    assert res.overall_similarity_percent == 100.0
    assert res.exact_similarity_percent == 100.0
    assert res.additional_approx_similarity_percent == 0.0
    assert len(res.ranked_sources) == 1
    assert res.ranked_sources[0].doc_id == "ref_1"
    assert res.unique_exact_matched_tokens == res.eligible_query_tokens


# --- Test 2: Completely unrelated documents ---
def test_02_unrelated_documents_yield_0_percent():
    ref_text = (
        "Photosynthetic cyanobacteria convert solar radiation into chemical energy inside aquatic "
        "ecosystems by splitting water molecules and fixing atmospheric carbon dioxide into sugars."
    )
    query_text = (
        "Distributed consensus protocols tolerate Byzantine hardware faults through cryptographic "
        "quorum certificates and deterministic state machine replication across asynchronous networks."
    )
    idx, refs = _index_docs({"bio_1": ref_text})
    query = tokenize_text(query_text, doc_id="query")

    res = analyze_document_against_index(query, idx, refs)
    assert res.overall_similarity_percent == 0.0
    assert res.exact_similarity_percent == 0.0
    assert res.additional_approx_similarity_percent == 0.0
    assert len(res.ranked_sources) == 0
    assert len(res.all_passages) == 0


# --- Test 3: Partial copied paragraph ---
def test_03_partial_copied_paragraph():
    copied = (
        "Dynamic programming solves overlapping subproblems by tabulating intermediate optimal solutions "
        "so each subproblem is evaluated exactly once during execution."
    )
    ref_text = (
        "Graph traversal strategies explore vertices using queues or stacks. "
        + copied
        + " Asymptotic complexity bounds formalize worst-case resource growth."
    )
    query_text = (
        "Our empirical investigation studies memory hierarchy latency across cache associativity tiers. "
        + copied
        + " Experimental benchmarks were executed on isolated single-socket workstations."
    )
    idx, refs = _index_docs({"alg_paper": ref_text})
    query = tokenize_text(query_text, doc_id="query")

    res = analyze_document_against_index(query, idx, refs)
    assert 20.0 < res.exact_similarity_percent < 75.0
    assert res.overall_similarity_percent == res.exact_similarity_percent
    assert len(res.ranked_sources) == 1
    assert any(p.match_type == "exact" and p.matched_token_count >= 18 for p in res.all_passages)


# --- Test 4: Multiple passages copied from different papers ---
def test_04_multiple_passages_from_different_papers():
    p1 = (
        "Polynomial rolling hash functions update sliding window signatures in constant modular "
        "arithmetic time after computing the initial k-gram prefix."
    )
    p2 = (
        "Winnowing guarantees that any shared substring exceeding the noise threshold plus window "
        "length produces at least one identical selected fingerprint."
    )
    idx, refs = _index_docs(
        {
            "paper_a": "Introduction to string matching methods. " + p1 + " End of first reference.",
            "paper_b": "Document fingerprinting foundations. " + p2 + " End of second reference.",
        }
    )
    query_text = "Original thesis opening section. " + p1 + " Bridging discussion sentence here. " + p2
    query = tokenize_text(query_text, doc_id="query")

    res = analyze_document_against_index(query, idx, refs)
    assert len(res.ranked_sources) == 2
    found_ids = {s.doc_id for s in res.ranked_sources}
    assert found_ids == {"paper_a", "paper_b"}
    assert res.overall_similarity_percent <= 100.0
    # Combined unique tokens equals sum here because passages are disjoint
    assert res.unique_exact_matched_tokens == sum(s.exact_matched_tokens for s in res.ranked_sources)


# --- Test 5: Repeated matching passages ---
def test_05_repeated_matching_passages():
    phrase = (
        "Invertible hash tables accelerate candidate document retrieval without brute force pairwise "
        "comparisons across large archival repositories."
    )
    ref_text = "Section one explains retrieval. " + phrase + " Section two repeats it: " + phrase
    query_text = "First occurrence: " + phrase + " Unique middle text here. Second occurrence: " + phrase
    idx, refs = _index_docs({"ref_repeat": ref_text})
    query = tokenize_text(query_text, doc_id="query")

    res = analyze_document_against_index(query, idx, refs)
    assert 50.0 < res.overall_similarity_percent <= 100.0
    # Verify exact passages match both occurrences in query without exceeding eligible tokens
    assert res.unique_total_matched_tokens <= res.eligible_query_tokens


# --- Test 6: Overlapping matches & interval merging (no double counting) ---
def test_06_overlapping_matches_never_double_counted():
    merged = merge_intervals(
        [
            TokenInterval(10, 25),
            TokenInterval(0, 12),
            TokenInterval(20, 30),
            TokenInterval(40, 50),
            TokenInterval(42, 48),
        ]
    )
    assert merged == [TokenInterval(0, 30), TokenInterval(40, 50)]

    # End-to-end overlapping sources scenario
    shared_a = (
        "Convolutional neural networks extract hierarchical spatial features through weight sharing "
        "and local receptive fields across image channels."
    )
    shared_b = (
        "through weight sharing and local receptive fields across image channels while reducing "
        "parameter counts compared to fully connected architectures."
    )
    query_text = (
        "Convolutional neural networks extract hierarchical spatial features through weight sharing "
        "and local receptive fields across image channels while reducing parameter counts compared "
        "to fully connected architectures."
    )
    idx, refs = _index_docs({"cnn_1": shared_a, "cnn_2": shared_b})
    query = tokenize_text(query_text, doc_id="query")

    res = analyze_document_against_index(query, idx, refs)
    assert res.overall_similarity_percent == 100.0
    assert res.unique_exact_matched_tokens == res.eligible_query_tokens
    # Sum of per-source counts exceeds eligible_query_tokens due to overlap,
    # proving interval merging prevented double-counting.
    per_source_sum = sum(s.exact_matched_tokens for s in res.ranked_sources)
    assert per_source_sum > res.eligible_query_tokens


# --- Test 7: One passage appearing in multiple source papers ---
def test_07_one_passage_in_multiple_sources():
    shared = (
        "Stochastic gradient descent updates model parameters iteratively using mini-batch estimates "
        "of the empirical loss gradient over training examples."
    )
    idx, refs = _index_docs(
        {
            "src_alpha": "Alpha introduction context. " + shared + " Alpha conclusions.",
            "src_beta": "Beta preliminary background. " + shared + " Beta appendix notes.",
            "src_gamma": "Gamma methodology overview. " + shared + " Gamma experiments.",
        }
    )
    query_text = "Independent framing paragraph before match. " + shared + " Independent closing remarks."
    query = tokenize_text(query_text, doc_id="query")

    res = analyze_document_against_index(query, idx, refs)
    assert len(res.ranked_sources) == 3
    # Deterministic tie-breaking by stable doc_id when token counts match
    assert [s.doc_id for s in res.ranked_sources] == ["src_alpha", "src_beta", "src_gamma"]
    # Global unique matched tokens equals a SINGLE copy of the shared passage, not 3x
    assert res.unique_exact_matched_tokens == res.ranked_sources[0].exact_matched_tokens
    assert res.overall_similarity_percent < 100.0


# --- Test 8: Case, punctuation, ligatures, and hyphenated line breaks ---
def test_08_case_punctuation_and_pdf_artifact_normalization():
    ref_text = (
        "Efficient algorithmic workflows unify fingerprinting, verification, and interval merging "
        "for academic similarity evaluation across scientific corpora."
    )
    noisy_query = (
        "EFFICIENT algo-\nrithmic workﬂows: unify ﬁngerprinting; verification, AND interval-merging "
        "for (academic) similarity evaluation across scientific corpora!!!"
    )
    idx, refs = _index_docs({"ref_norm": ref_text})
    query = tokenize_text(noisy_query, doc_id="query")

    # Verify hyphenated line break was joined while preserving exact char offsets in original text
    algo_tokens = [t for t in query.tokens if t.normalized == "algorithmic"]
    assert len(algo_tokens) == 1
    assert noisy_query[algo_tokens[0].char_start : algo_tokens[0].char_end] == "algo-\nrithmic"

    res = analyze_document_against_index(query, idx, refs)
    assert res.overall_similarity_percent == 100.0


# --- Test 9: Small insertions and deletions ---
def test_09_small_insertions_and_deletions():
    ref_text = (
        "Gradient boosted decision trees combine weak learners sequentially to minimize differentiable "
        "objective functions across structured tabular datasets with regularized leaf weights and "
        "second order Taylor approximations."
    )
    # Insert words and delete words in the middle so a single long exact run is broken
    edited_query = (
        "Gradient boosted decision trees combine weak learners sequentially to effectively minimize "
        "complex differentiable objective functions across structured tabular datasets with strongly "
        "regularized leaf weights and second order Taylor approximations."
    )
    idx, refs = _index_docs({"gbdt_ref": ref_text})
    query = tokenize_text(edited_query, doc_id="query")

    res = analyze_document_against_index(query, idx, refs)
    assert res.overall_similarity_percent >= 80.0
    assert len(res.ranked_sources) == 1


# --- Test 10: Lightly modified candidate passages (bounded LCS separate from exact) ---
def test_10_lightly_modified_passage_detected_by_lcs():
    ref_text = (
        "Recurrent neural networks process sequential observations step by step while maintaining "
        "hidden state vectors that summarize historical context across arbitrary temporal horizons "
        "during language modeling and acoustic speech recognition tasks."
    )
    # Keep 5-word anchors intact while editing every ~6-7 words so no 8-word exact span survives,
    # forcing bounded LCS to detect the lightly modified passage!
    lightly_modified = (
        "Recurrent neural networks process sequential inputs step by step while preserving "
        "hidden state vectors that summarize prior context across arbitrary temporal horizons "
        "during language modeling and spoken speech recognition benchmarks."
    )
    idx, refs = _index_docs({"rnn_ref": ref_text})
    query = tokenize_text(lightly_modified, doc_id="query")

    cfg = AnalysisConfig(k=5, w=4, min_passage_length=8, enable_lcs=True)
    res = analyze_document_against_index(query, idx, refs, config=cfg)

    mod_passages = [p for p in res.all_passages if p.match_type == "potential_modified"]
    assert len(mod_passages) >= 1
    assert res.additional_approx_similarity_percent > 0.0
    assert res.overall_similarity_percent == round(
        res.exact_similarity_percent + res.additional_approx_similarity_percent, 2
    )
    # Ensure approximate matching counts ONLY aligned tokens, never unaligned substituted tokens
    for mp in mod_passages:
        span_len = mp.query_end_token - mp.query_start_token
        assert mp.matched_token_count < span_len
        assert len(mp.aligned_query_positions) == mp.matched_token_count


# --- Test 11: Hash collision rejection ---
def test_11_hash_collision_is_rejected():
    q_doc = tokenize_text(
        "alpha beta gamma delta epsilon zeta eta theta iota kappa", doc_id="q"
    )
    s_doc = tokenize_text(
        "one two three four five six seven eight nine ten", doc_id="s"
    )
    # Inject a forged anchor claiming hash equality between totally different k-grams
    forged_anchors = [
        AnchorMatch(doc_id="s", query_pos=0, source_pos=0, hash_value=123456789),
        AnchorMatch(doc_id="s", query_pos=2, source_pos=2, hash_value=987654321),
    ]
    outcome = match_exact_passages_for_source(
        doc_id="s",
        query_tokens=q_doc.tokens,
        query_text=q_doc.full_text,
        source_tokens=s_doc.tokens,
        source_text=s_doc.full_text,
        anchors=forged_anchors,
        k=5,
        min_passage_length=8,
    )
    assert outcome.rejected_collisions == 2
    assert len(outcome.verified_anchors) == 0
    assert len(outcome.passages) == 0


# --- Test 12: Empty documents ---
def test_12_empty_document_raises_clear_error():
    idx, refs = _index_docs({"ref": "One two three four five six seven eight nine ten."})
    empty_query = tokenize_text("   ... !!! \n\t ", doc_id="empty")
    with pytest.raises(ValueError, match="no eligible text tokens"):
        analyze_document_against_index(empty_query, idx, refs)


# --- Test 13: Very short documents ---
def test_13_very_short_document_handled_safely():
    idx, refs = _index_docs(
        {"ref": "Attention is all you need for sequence transduction tasks in neural machine translation."}
    )
    short_query = tokenize_text("Attention is all", doc_id="short")  # 3 tokens < k=5
    res = analyze_document_against_index(short_query, idx, refs)
    assert res.overall_similarity_percent == 0.0
    assert res.query_fingerprint_count == 0
    assert res.ranked_sources == []


# --- Test 17: Monotonic deque Winnowing correctness ---
def test_17_monotonic_deque_winnowing_matches_naive_reference():
    def naive_winnow(kgrams: list[KGramHash], w: int) -> list[tuple[int, int]]:
        selected: list[tuple[int, int]] = []
        last_pos = None
        for start in range(len(kgrams) - w + 1):
            window = kgrams[start : start + w]
            # Rightmost minimum tie-breaking
            best = window[0]
            for item in window[1:]:
                if item.hash_value <= best.hash_value:
                    best = item
            if best.position != last_pos:
                selected.append((best.hash_value, best.position))
                last_pos = best.position
        return selected

    rng = random.Random(42)
    test_sequences = [
        [5, 2, 2, 7, 2, 2, 2, 1, 1, 9, 3, 3],  # heavy ties
        list(range(1, 30)),                     # strictly increasing
        list(range(30, 0, -1)),                 # strictly decreasing
        [7] * 25,                               # all identical
        [rng.randint(0, 8) for _ in range(120)],  # random with frequent equal minimums
    ]

    for w in (2, 4, 7):
        for seq in test_sequences:
            kgrams = [KGramHash(position=i, hash_value=v, words=(str(v),)) for i, v in enumerate(seq)]
            fast = [(fp.hash_value, fp.position) for fp in winnow(kgrams, window_size=w)]
            expected = naive_winnow(kgrams, w=w)
            assert fast == expected, f"Mismatch for w={w}, seq={seq[:10]}"
            # Verify no duplicate fingerprint positions
            positions = [pos for _, pos in fast]
            assert len(positions) == len(set(positions))


# --- Test 18: Rolling hash equivalence to full recomputation ---
def test_18_rolling_hash_equals_direct_recomputation():
    text = (
        "Schleimer Wilkerson and Aiken introduced the Winnowing local document fingerprinting "
        "algorithm to guarantee detection of all copied substrings exceeding a configurable noise "
        "threshold while keeping index sizes compact across massive document collections."
    )
    doc = tokenize_text(text, doc_id="hash_test")
    for k in (3, 5, 8):
        rolling = compute_rolling_hashes(doc.tokens, k=k, base=DEFAULT_KGRAM_BASE, mod=DEFAULT_MOD)
        assert len(rolling) == len(doc.tokens) - k + 1
        for item in rolling:
            words = [doc.tokens[item.position + j].normalized for j in range(k)]
            direct_hash = compute_kgram_hash_direct(words, base=DEFAULT_KGRAM_BASE, mod=DEFAULT_MOD)
            assert item.hash_value == direct_hash


# --- Additional unit verification: Explicit LCS DP + Merge Sort stability + Exclusions ---
def test_explicit_lcs_dp_and_traceback():
    a = ["the", "quick", "brown", "fox", "jumps", "over", "lazy", "dog"]
    b = ["the", "fast", "brown", "fox", "leaps", "over", "very", "lazy", "dog"]
    res = compute_token_lcs(a, b)
    assert res.length == 6
    assert list(res.aligned_tokens) == ["the", "brown", "fox", "over", "lazy", "dog"]
    for ia, ib in res.aligned_pairs:
        assert a[ia] == b[ib]


def test_explicit_merge_sort_stability():
    items = [("b", 2), ("a", 1), ("c", 2), ("d", 1), ("e", 3)]
    sorted_asc = merge_sort(items, key=lambda x: x[1])
    assert sorted_asc == [("a", 1), ("d", 1), ("b", 2), ("c", 2), ("e", 3)]
    sorted_desc = merge_sort(items, key=lambda x: x[1], reverse=True)
    assert sorted_desc == [("e", 3), ("b", 2), ("c", 2), ("a", 1), ("d", 1)]


def test_optional_bibliography_and_quote_exclusions():
    shared_quote = "Attention mechanisms align source and target representations dynamically across long sequences."
    shared_bib = "Vaswani Ashish Shazeer Noam Parmar Niki Attention Is All You Need Advances in Neural Information Processing Systems 2017."
    ref_text = f"Main theory: {shared_quote}\n\nReferences\n{shared_bib}"
    query_text = (
        f'Our review examines neural sequence modeling and quotes prior work: "{shared_quote}" '
        f"Original empirical results follow in this section without external copying.\n\n"
        f"References\n{shared_bib}"
    )

    idx, refs = _index_docs({"ref_ex": ref_text})
    q_default = tokenize_text(query_text, doc_id="q", exclude_bibliography=False, exclude_quotes=False)
    q_excluded = tokenize_text(query_text, doc_id="q", exclude_bibliography=True, exclude_quotes=True)

    res_default = analyze_document_against_index(q_default, idx, refs)
    res_excluded = analyze_document_against_index(
        q_excluded,
        idx,
        refs,
        config=AnalysisConfig(exclude_bibliography=True, exclude_quotes=True),
    )
    assert res_default.overall_similarity_percent > 30.0
    assert res_excluded.excluded_quote_tokens > 0
    assert res_excluded.excluded_bibliography_tokens > 0
    assert res_excluded.overall_similarity_percent == 0.0
