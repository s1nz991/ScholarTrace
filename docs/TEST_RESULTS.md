# ScholarTrace — Verified ISO C17 Test & Benchmark Results

All numbers below are **actual measured outputs** executed on the compiled ISO C17 binaries (`scholartrace`, `build/test_scholartrace`, `build/benchmark_c`) and React UI test suite (`vitest`).

---

## 1. Automated Test Results

### Native ISO C17 Test Suite (`make test` → `./build/test_scholartrace`) — **15 / 15 Test Groups PASSED**

Compiled with `-std=c17 -O2 -Wall -Wextra -Wpedantic` (zero warnings on all first-party C17 code).

| Mandatory Coverage | C17 Test Function (`tests/test_scholartrace.c`) | Status |
|---|---|---|
| 1. Identical documents (100%) | `test_01_identical_documents` | **PASS** |
| 2. Unrelated documents (0%) | `test_02_unrelated_documents` | **PASS** |
| 3. Partial copied paragraph | `test_03_partial_copied_paragraph` | **PASS** |
| 4. Multiple passages from different papers | `test_04_multiple_passages_different_papers` | **PASS** |
| 5. Repeated matching passages | `test_05_repeated_matching_passages` | **PASS** |
| 6. Overlapping matches & interval merging | `test_06_overlapping_matches_interval_merging` | **PASS** |
| 7. One passage in multiple sources + Merge Sort tie-break | `test_07_one_passage_multiple_sources_tie_break` | **PASS** |
| 8. Case, punctuation, UTF-8 ligatures & hyphenated breaks | `test_08_normalization_and_pdf_artifacts` | **PASS** |
| 9 & 10. Insertions/deletions & bounded LCS (aligned only) | `test_09_10_insertions_deletions_and_bounded_lcs` | **PASS** |
| 11. Hash collision rejection | `test_11_hash_collision_rejection` | **PASS** |
| 12 & 13. Empty & very short documents | `test_12_13_empty_and_short_documents` | **PASS** |
| 14, 15, 16. 3-page PDF extraction, SQLite delete & restart recovery | `test_14_15_16_pdf_pages_sqlite_and_restart_recovery` | **PASS** |
| 17. Monotonic deque Winnowing vs naive $O(n \cdot w)$ | `test_17_monotonic_deque_winnowing_correctness` | **PASS** |
| 18. Rolling hash == direct $O(k)$ hash recomputation | `test_18_rolling_hash_equals_direct_recomputation` | **PASS** |
| 19. Pure-C DOCX, SSRF blocking, sanitization, exclusions, Merge Sort & LCS DP | `test_19_docx_ssrf_security_exclusions_and_mergesort` | **PASS** |

### Frontend Source Attribution Test (`cd frontend && npm test`) — **1 / 1 PASSED**

| Mandatory Coverage | Test Suite (`frontend/src/test/ReportPage.test.jsx`) | Status |
|---|---|---|
| 20. Clickable highlight source attribution & multi-source switcher | `ReportPage frontend source attribution (Test #20)` | **PASS** |

---

## 2. Native ISO C17 Synthetic Benchmark (`make bench` → `./build/benchmark_c`)

Saved in [benchmark_c_results.json](file:///home/siddharthg/ScholarTrace/data/metadata/benchmark_c_results.json).

- **Ground Truth & Matching Criteria**: 40 synthetic reference documents (600 words each, 24,000 total tokens), 12 queries (8 with 2 exact copied passages, 2 with 1 exact + 1 lightly modified passage, 2 completely unrelated). True Positive requires matching `source_doc_id` AND token-span IoU $\ge 0.50$.

| Metric | Measured ISO C17 Value |
|---|---|
| Reference Corpus Size | 40 documents (24,000 tokens) |
| Indexed Fingerprints | 9,496 unique (9,496 postings) |
| Index Construction Time | **28.753 ms** |
| True Positives / False Positives / False Negatives | **20 / 0 / 0** |
| Passage Detection Precision / Recall / F1 | **1.0000 / 1.0000 / 1.0000** |
| Avg Query Time — C17 Inverted Index | **0.066 ms** (avg 1.67 candidates) |
| Avg Query Time — C17 Brute-Force Baseline | **52.920 ms** (40 docs scanned) |
| Measured Speedup (Index vs Brute Force) | **805.47×** |
| Exact-Interval Agreement | **12 / 12 queries (100%)** |

---

## 3. End-to-End Verification Against 15 Real Open-Access arXiv Papers

Re-indexed in pure C17 (`./scholartrace rebuild-index`):
- **15 real full-text arXiv PDFs** (`123,889` normalized tokens, `46,439` unique fingerprints, `49,583` postings).
- **Standalone CLI & HTTP `:8080` Multipart Analysis** of `data/fixtures/synthetic_demo_submission.txt`:
  - **Overall Similarity**: `37.41%` (`107 / 286` eligible words) in **`0.526 ms`**
  - **Exact Match Coverage**: `30.07%` (`86` unique words, 4 passages)
  - **Additional Modified (LCS)**: `+7.34%` (`21` aligned words, 1 passage)
  - **Ranked Sources**:
    1. *BERT: Pre-training of Deep Bidirectional Transformers for Language Understanding* (2018) — `13.99%` (`40` words)
    2. *Attention Is All You Need* (2017) — `12.24%` (`35` words)
    3. *Adam: A Method for Stochastic Optimization* (2014) — `11.19%` (`32` words)
- **Unified C17 CivetWeb Server (`http://127.0.0.1:8080`)**:
  - Verified `GET /` (bundled React UI HTTP 200), `GET /api/health`, `GET /api/stats`, `GET /api/references?search=Attention`, `POST /api/analyze` (multipart file upload), `GET /api/reports/{id}/export` (17,483 bytes), `POST /api/algorithms/trace` (100% live trace), `POST /api/references/import` SSRF rejection (HTTP 400), and `POST /api/references/upload` + `DELETE /api/references/{id}` round-trip.
