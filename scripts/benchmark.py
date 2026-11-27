#!/usr/bin/env python3
"""Deterministic synthetic benchmark & inverted-index vs brute-force baseline evaluation.

Measures actual runtime and accuracy metrics:
- Passage detection Precision, Recall, and F1 score against explicit ground truth.
- Index construction time (ms).
- Analysis execution time (ms): Inverted Index vs Brute-Force Pairwise Baseline
  under identical exact-matching rules (k=5, min_passage_length=8).
- Reference corpus size and number of indexed fingerprints.

Writes actual measured results to `data/metadata/benchmark_results.json`.
"""

from __future__ import annotations

import json
import random
import sys
import time
from dataclasses import dataclass
from pathlib import Path
from typing import Dict, List, Sequence, Tuple

PROJECT_ROOT = Path(__file__).resolve().parents[1]
BACKEND_DIR = PROJECT_ROOT / "backend"
if str(BACKEND_DIR) not in sys.path:
    sys.path.insert(0, str(BACKEND_DIR))

from app.algorithms.intervals import TokenInterval, merge_intervals
from app.algorithms.inverted_index import FingerprintInvertedIndex
from app.algorithms.rolling_hash import DEFAULT_K, compute_rolling_hashes
from app.algorithms.similarity import AnalysisConfig, analyze_document_against_index
from app.algorithms.tokenizer import TokenizedDocument, tokenize_text
from app.algorithms.winnowing import DEFAULT_WINDOW_SIZE, winnow
from app.database import DEFAULT_DATA_DIR

VOCAB_DOMAINS = [
    [
        "tensor", "gradient", "manifold", "eigenvalue", "kernel", "bayesian", "posterior",
        "variational", "stochastic", "convergence", "regularization", "convex", "optimization",
        "backpropagation", "embedding", "attention", "spectral", "laplacian", "simplex", "entropy",
        "hessian", "jacobian", "projection", "subspace", "orthogonality", "covariance", "estimator",
        "likelihood", "prior", "inference", "sampling", "markov", "ergodic", "stationary", "norm",
        "lipschitz", "differentiable", "surrogate", "duality", "lagrangian", "primal", "saddle",
    ],
    [
        "protocol", "quorum", "consensus", "replication", "partition", "latency", "throughput",
        "byzantine", "asynchronous", "snapshot", "linearizable", "serializable", "sharding", "epoch",
        "raft", "paxos", "gossip", "membership", "heartbeat", "failover", "durability", "checkpoint",
        "log", "commit", "proposal", "ballot", "coordinator", "replica", "lease", "barrier",
        "pipeline", "backpressure", "congestion", "multicast", "overlay", "routing", "scheduler",
        "preemption", "deadlock", "mutex", "semaphore", "atomic",
    ],
    [
        "genome", "transcript", "protein", "folding", "ribosome", "codon", "nucleotide", "chromatin",
        "methylation", "promoter", "enhancer", "splice", "exon", "intron", "pathway", "metabolic",
        "enzyme", "catalyst", "substrate", "binding", "affinity", "receptor", "ligand", "membrane",
        "cellular", "mitosis", "mutation", "allele", "phenotype", "genotype", "phylogeny", "clade",
        "sequence", "alignment", "homology", "motif", "domain", "peptide", "isoform", "kinetics",
        "expression", "assay",
    ],
    [
        "compiler", "bytecode", "register", "allocation", "liveness", "dominator", "cfg", "ssa",
        "inlining", "vectorization", "unrolling", "prefetch", "cache", "associativity", "tlb",
        "branch", "predictor", "pipeline", "superscalar", "speculative", "reorder", "buffer",
        "instruction", "decoder", "microop", "bandwidth", "dram", "coherence", "mesi", "numa",
        "page", "virtual", "syscall", "interrupt", "kernel", "allocator", "slab", "garbage",
        "collector", "compaction", "escape", "pointer",
    ],
]


def _generate_synthetic_document(rng: random.Random, domain_idx: int, word_count: int, doc_tag: str) -> str:
    vocab = VOCAB_DOMAINS[domain_idx % len(VOCAB_DOMAINS)]
    words: List[str] = []
    # Mix domain vocabulary with unique document-tagged technical terms so unrelated docs never accidentally collide
    for i in range(word_count):
        if i % 4 == 0:
            words.append(f"{doc_tag}term{i // 4}")
        else:
            words.append(rng.choice(vocab))
    # Insert sentence periods every 16 words for realistic academic prose structure
    sentences = [" ".join(words[i : i + 16]).capitalize() + "." for i in range(0, len(words), 16)]
    return " ".join(sentences)


def brute_force_exact_match(
    query_doc: TokenizedDocument,
    reference_docs: Dict[str, TokenizedDocument],
    min_passage_length: int = 8,
) -> Tuple[List[TokenInterval], int]:
    """Simple brute-force pairwise exact-matching baseline across ALL reference documents.

    Scans every reference document sequentially using direct token-sequence matching
    for maximal exact substrings of length >= min_passage_length (equivalent exact-matching
    criteria to ScholarTrace without inverted-index candidate pruning).
    """
    q_words = [t.normalized for t in query_doc.tokens if t.eligible]
    n_q = len(q_words)
    all_intervals: List[TokenInterval] = []
    docs_scanned = 0

    for doc_id, ref_doc in reference_docs.items():
        docs_scanned += 1
        s_words = [t.normalized for t in ref_doc.tokens if t.eligible]
        n_s = len(s_words)

        # Pairwise brute-force position scan (O(n_q * n_s) worst case per reference paper)
        i = 0
        while i <= n_q - min_passage_length:
            q_first = q_words[i]
            best_len = 0
            for j in range(n_s - min_passage_length + 1):
                if s_words[j] != q_first:
                    continue
                # Check quick guard at end of min_passage_length
                if s_words[j + min_passage_length - 1] != q_words[i + min_passage_length - 1]:
                    continue
                length = 1
                while i + length < n_q and j + length < n_s and q_words[i + length] == s_words[j + length]:
                    length += 1
                if length >= min_passage_length and length > best_len:
                    best_len = length
            if best_len >= min_passage_length:
                all_intervals.append(TokenInterval(start=i, end=i + best_len))
                i += best_len
            else:
                i += 1

    return merge_intervals(all_intervals), docs_scanned


@dataclass
class GroundTruthPassage:
    source_doc_id: str
    query_start_token: int
    query_end_token: int
    kind: str  # "exact" | "modified"


def _iou(a_s: int, a_e: int, b_s: int, b_e: int) -> float:
    inter = max(0, min(a_e, b_e) - max(a_s, b_s))
    union = max(a_e, b_e) - min(a_s, b_s)
    return inter / union if union > 0 else 0.0


def run_benchmark(
    num_reference_docs: int = 40,
    words_per_ref_doc: int = 600,
    num_queries: int = 12,
    seed: int = 2026,
) -> dict:
    rng = random.Random(seed)
    k = DEFAULT_K
    w = DEFAULT_WINDOW_SIZE
    min_len = 8

    # 1. Build deterministic synthetic reference corpus
    raw_ref_texts: Dict[str, str] = {}
    ref_docs: Dict[str, TokenizedDocument] = {}
    for d in range(num_reference_docs):
        doc_id = f"synth_ref_{d:03d}"
        text = _generate_synthetic_document(rng, d, words_per_ref_doc, doc_tag=f"r{d}")
        raw_ref_texts[doc_id] = text

    # Measure index construction time (tokenization + rolling hash + winnowing + inverted index insertion)
    t_idx_start = time.perf_counter()
    index = FingerprintInvertedIndex()
    for doc_id, text in raw_ref_texts.items():
        td = tokenize_text(text, doc_id=doc_id)
        ref_docs[doc_id] = td
        kgrams = compute_rolling_hashes(td.tokens, k=k, eligible_only=True)
        fps = winnow(kgrams, window_size=w)
        index.insert_document(doc_id, fps)
    index_build_ms = (time.perf_counter() - t_idx_start) * 1000.0

    # 2. Construct deterministic benchmark queries with known ground-truth copied passages
    #    - 8 queries contain 2 exact copied passages (20–35 words each) from different source papers
    #    - 2 queries contain 1 exact copied passage + 1 lightly modified passage (25 words with 2 single-word edits)
    #    - 2 queries are completely unrelated (0 ground-truth passages -> tests false positives)
    tp = 0
    fp = 0
    fn = 0

    indexed_times_ms: List[float] = []
    brute_times_ms: List[float] = []
    candidate_counts: List[int] = []
    exact_token_agreement_count = 0
    per_query_details: List[dict] = []

    for q_idx in range(num_queries):
        gt_passages: List[GroundTruthPassage] = []
        parts: List[str] = []
        cursor_tokens = 0

        def append_original(n_words: int, tag: str) -> None:
            nonlocal cursor_tokens
            seg = _generate_synthetic_document(rng, q_idx + 1, n_words, doc_tag=tag)
            seg_toks = tokenize_text(seg, doc_id="tmp").total_tokens
            parts.append(seg)
            cursor_tokens += seg_toks

        def append_copied_from(ref_id: str, span_len: int, lightly_modify: bool = False) -> None:
            nonlocal cursor_tokens
            ref_toks = ref_docs[ref_id].tokens
            start_pos = rng.randint(20, len(ref_toks) - span_len - 20)
            slice_words = [t.normalized for t in ref_toks[start_pos : start_pos + span_len]]
            if lightly_modify and span_len >= 22:
                # Replace two words at positions 7 and 15 (keeping 5-gram anchors intact around edits)
                slice_words[7] = f"modworda{q_idx}"
                slice_words[15] = f"modwordb{q_idx}"
            copied_str = " ".join(slice_words) + "."
            seg_toks = tokenize_text(copied_str, doc_id="tmp").total_tokens
            gt_passages.append(
                GroundTruthPassage(
                    source_doc_id=ref_id,
                    query_start_token=cursor_tokens,
                    query_end_token=cursor_tokens + seg_toks,
                    kind="modified" if lightly_modify else "exact",
                )
            )
            parts.append(copied_str)
            cursor_tokens += seg_toks

        if q_idx < 8:
            # 2 exact passages from 2 distinct reference docs
            append_original(60, f"q{q_idx}a")
            r1 = f"synth_ref_{(q_idx * 3) % num_reference_docs:03d}"
            r2 = f"synth_ref_{(q_idx * 3 + 5) % num_reference_docs:03d}"
            append_copied_from(r1, rng.randint(20, 32), lightly_modify=False)
            append_original(55, f"q{q_idx}b")
            append_copied_from(r2, rng.randint(20, 32), lightly_modify=False)
            append_original(45, f"q{q_idx}c")
        elif q_idx < 10:
            # 1 exact + 1 lightly modified passage
            append_original(55, f"q{q_idx}a")
            r1 = f"synth_ref_{(q_idx * 4) % num_reference_docs:03d}"
            r2 = f"synth_ref_{(q_idx * 4 + 7) % num_reference_docs:03d}"
            append_copied_from(r1, 24, lightly_modify=False)
            append_original(55, f"q{q_idx}b")
            append_copied_from(r2, 26, lightly_modify=True)
            append_original(45, f"q{q_idx}c")
        else:
            # Completely unrelated document
            append_original(220, f"qunrel{q_idx}")

        query_text = " ".join(parts)
        query_doc = tokenize_text(query_text, doc_id=f"bench_q_{q_idx}")

        # Run ScholarTrace indexed retrieval (exact + bounded LCS)
        cfg_full = AnalysisConfig(k=k, w=w, min_passage_length=min_len, enable_lcs=True)
        res_full = analyze_document_against_index(query_doc, index, ref_docs, config=cfg_full)

        # Also time exact-only indexed retrieval vs exact-only brute-force baseline for fair apples-to-apples comparison
        t_idx_q = time.perf_counter()
        res_exact = analyze_document_against_index(
            query_doc,
            index,
            ref_docs,
            config=AnalysisConfig(k=k, w=w, min_passage_length=min_len, enable_lcs=False),
        )
        indexed_ms = (time.perf_counter() - t_idx_q) * 1000.0
        indexed_times_ms.append(indexed_ms)
        candidate_counts.append(res_exact.candidate_doc_count)

        t_bf_q = time.perf_counter()
        bf_intervals, bf_docs_scanned = brute_force_exact_match(query_doc, ref_docs, min_passage_length=min_len)
        brute_ms = (time.perf_counter() - t_bf_q) * 1000.0
        brute_times_ms.append(brute_ms)

        if res_exact.merged_exact_intervals == bf_intervals:
            exact_token_agreement_count += 1

        # Evaluate Passage Detection Precision / Recall / F1
        # Matching criterion: a predicted passage matches a ground-truth passage if they share
        # the same `source_doc_id` AND have token-span IoU >= 0.50.
        matched_gt_indices = set()
        query_tp = 0
        query_fp = 0

        # Deduplicate overlapping predictions from the same source (e.g., if exact + LCS both fire on same GT)
        # Group predicted spans per source into merged intervals for passage-level evaluation
        pred_by_src: Dict[str, List[TokenInterval]] = {}
        for p in res_full.all_passages:
            pred_by_src.setdefault(p.doc_id, []).append(
                TokenInterval(start=p.query_start_token, end=p.query_end_token)
            )
        merged_preds: List[Tuple[str, int, int]] = []
        for src_id, ivs in pred_by_src.items():
            for iv in merge_intervals(ivs):
                merged_preds.append((src_id, iv.start, iv.end))

        for pred_src, pred_s, pred_e in merged_preds:
            found_match = False
            for gi, gt in enumerate(gt_passages):
                if gi in matched_gt_indices:
                    continue
                if pred_src == gt.source_doc_id and _iou(pred_s, pred_e, gt.query_start_token, gt.query_end_token) >= 0.50:
                    matched_gt_indices.add(gi)
                    found_match = True
                    break
            if found_match:
                query_tp += 1
            else:
                query_fp += 1

        query_fn = len(gt_passages) - len(matched_gt_indices)
        tp += query_tp
        fp += query_fp
        fn += query_fn

        per_query_details.append(
            {
                "query_id": f"bench_q_{q_idx}",
                "ground_truth_passages": len(gt_passages),
                "predicted_passages": len(merged_preds),
                "tp": query_tp,
                "fp": query_fp,
                "fn": query_fn,
                "indexed_exact_ms": round(indexed_ms, 3),
                "brute_force_exact_ms": round(brute_ms, 3),
                "candidates_retrieved": res_exact.candidate_doc_count,
                "brute_force_docs_scanned": bf_docs_scanned,
            }
        )

    precision = tp / (tp + fp) if (tp + fp) > 0 else 1.0
    recall = tp / (tp + fn) if (tp + fn) > 0 else 1.0
    f1 = (2 * precision * recall / (precision + recall)) if (precision + recall) > 0 else 0.0

    avg_indexed_ms = sum(indexed_times_ms) / len(indexed_times_ms)
    avg_brute_ms = sum(brute_times_ms) / len(brute_times_ms)
    speedup = avg_brute_ms / avg_indexed_ms if avg_indexed_ms > 0 else 0.0

    results = {
        "benchmark_config": {
            "seed": seed,
            "k": k,
            "w": w,
            "min_passage_length": min_len,
            "reference_corpus_size": num_reference_docs,
            "words_per_reference_doc": words_per_ref_doc,
            "total_reference_tokens": sum(d.total_tokens for d in ref_docs.values()),
            "num_queries": num_queries,
            "ground_truth_criterion": "Same source_doc_id AND token-interval IoU >= 0.50",
        },
        "index_metrics": {
            "index_construction_time_ms": round(index_build_ms, 3),
            "unique_fingerprints_indexed": index.unique_fingerprint_count,
            "total_fingerprint_postings": index.total_posting_count,
        },
        "detection_accuracy": {
            "true_positives": tp,
            "false_positives": fp,
            "false_negatives": fn,
            "precision": round(precision, 4),
            "recall": round(recall, 4),
            "f1_score": round(f1, 4),
        },
        "indexed_vs_brute_force": {
            "avg_indexed_analysis_ms": round(avg_indexed_ms, 3),
            "avg_brute_force_analysis_ms": round(avg_brute_ms, 3),
            "speedup_factor": round(speedup, 2),
            "avg_candidates_retrieved": round(sum(candidate_counts) / len(candidate_counts), 2),
            "brute_force_docs_scanned_per_query": num_reference_docs,
            "exact_interval_agreement_queries": f"{exact_token_agreement_count}/{num_queries}",
        },
        "per_query": per_query_details,
    }

    out_path = DEFAULT_DATA_DIR / "metadata" / "benchmark_results.json"
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text(json.dumps(results, indent=2), encoding="utf-8")

    print("=== ScholarTrace Deterministic Synthetic Benchmark ===")
    print(f"Reference Corpus: {num_reference_docs} docs ({results['benchmark_config']['total_reference_tokens']:,} tokens)")
    print(f"Indexed Fingerprints: {index.unique_fingerprint_count:,} unique ({index.total_posting_count:,} postings)")
    print(f"Index Construction Time: {index_build_ms:.2f} ms")
    print(f"Passage Detection: Precision={precision:.4f}, Recall={recall:.4f}, F1={f1:.4f} (TP={tp}, FP={fp}, FN={fn})")
    print(f"Avg Query Time (Inverted Index): {avg_indexed_ms:.3f} ms (avg {results['indexed_vs_brute_force']['avg_candidates_retrieved']} candidates)")
    print(f"Avg Query Time (Brute-Force Baseline): {avg_brute_ms:.3f} ms ({num_reference_docs} docs scanned)")
    print(f"Measured Speedup: {speedup:.2f}x | Exact-interval agreement: {exact_token_agreement_count}/{num_queries}")
    print(f"Saved detailed benchmark results to {out_path}")
    return results


if __name__ == "__main__":
    run_benchmark()
