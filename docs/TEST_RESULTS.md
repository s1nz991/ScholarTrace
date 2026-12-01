# ScholarTrace V2 — Test Results, Benchmarks & Live Integration Verification

## 1. Pre-V2 Baseline Recorded Before Modification

- **Baseline Commit**: `d94586e` (preserving restrained academic UI baseline)
- **Local Repository**: 15 arXiv papers, 123,889 indexed tokens, 46,439 unique fingerprints (49,583 postings), 13 saved reports.
- **Baseline Submission (`data/fixtures/synthetic_demo_submission.txt`)**:
  - Overall Similarity: **37.41%** (107 / 286 eligible words)
  - Exact Match Coverage: **30.07%** (86 unique words, 4 passages)
  - Additional LCS (Modified): **+7.34%** (21 aligned words, 1 passage)
  - Matching Sources: 3 (BERT 13.99%, Attention Is All You Need 12.24%, Adam 11.19%)

---

## 2. ISO C17 Automated Test Suite (`make test`)

Compiled with `-std=c17 -O2 -Wall -Wextra -Wpedantic` (0 warnings): **23 / 23 passed**.

| # | Test Function | Coverage | Result |
|---|---|---|---|
| 1 | `test_01_identical_documents` | 100% exact similarity | PASS |
| 2 | `test_02_unrelated_documents` | 0% similarity | PASS |
| 3 | `test_03_partial_copied_paragraph` | Partial copied paragraph attribution | PASS |
| 4 | `test_04_multiple_passages_different_papers` | Multi-source passage attribution | PASS |
| 5 | `test_05_repeated_matching_passages` | Repeated passage handling | PASS |
| 6 | `test_06_overlapping_matches_interval_merging` | Interval merging & zero double-counting | PASS |
| 7 | `test_07_one_passage_multiple_sources_tie_break` | Deterministic multi-source tie-breaking | PASS |
| 8 | `test_08_normalization_and_pdf_artifacts` | Hyphenation, ligatures, normalization | PASS |
| 9 | `test_09_10_insertions_deletions_and_bounded_lcs` | Bounded LCS modified passage detection | PASS |
| 10 | `test_11_hash_collision_rejection` | Exact token verification rejecting collisions | PASS |
| 11 | `test_12_13_empty_and_short_documents` | Empty & short document edge cases | PASS |
| 12 | `test_14_15_16_pdf_pages_sqlite_and_restart_recovery` | Multi-page PDFs, SQLite persistence, restart recovery | PASS |
| 13 | `test_17_monotonic_deque_winnowing_correctness` | Monotonic deque vs naive $O(nw)$ reference | PASS |
| 14 | `test_18_rolling_hash_equals_direct_recomputation` | Rolling hash vs direct recomputation | PASS |
| 15 | `test_19_docx_ssrf_security_exclusions_and_mergesort` | DOCX miniz parser, arXiv SSRF, exclusions, Merge Sort stability | PASS |
| 16 | `test_20_analytics_accuracy_and_distribution` | 0%, 100%, empty docs, distribution = 100%, legacy hydration | PASS |
| 17 | `test_21_overlapping_sources_and_paragraph_boundaries` | Non-additive source overlap + exact P1(0%)/P2(100%)/P3(0%) | PASS |
| 18 | `test_22_keyword_frequency_and_query_generation` | C hash table frequency counting, stop words, bounded queries | PASS |
| 19 | `test_23_api_response_parsing_all_providers` | OpenAlex inverted-index, Crossref JATS, arXiv XML, S2, Unpaywall | PASS |
| 20 | `test_24_deduplication_and_duplicate_imports` | DOI/OpenAlex/arXiv/title+year dedupe & SHA-256 duplicate import | PASS |
| 21 | `test_25_security_ssrf_mime_and_unavailable_fulltext` | SSRF/IPv4/IPv6/injection blocks, paywall HTML rejection, no abstract indexing | PASS |
| 22 | `test_26_database_v1_to_v2_migration_and_history_analytics` | V1→V2 SQLite migration, backfill, search_cache, 0/1/multi history | PASS |
| 23 | `test_27_online_consent_cancellation_and_offline_regression` | Consent enforcement, cancellation, exact 37.41% offline baseline regression | PASS |

---

## 3. Frontend Automated Test Suite (`npm --prefix frontend test`)

**3 test files, 6 / 6 tests passed**:
- `src/test/ReportPage.test.jsx` (1 test): Highlighted segment click, actual source passage inspection, multi-source switcher.
- `src/test/AppRedesign.test.jsx` (1 test): Clean restrained navigation, Check a document form, live word count, collapsed settings, 5 recent reports, Repository, History.
- `src/test/V2Features.test.jsx` (4 tests):
  1. ReportPage Detailed report & Analytics tab switching, coverage panel, 100% distribution, overlap notice, heatmap segment jump back to Detailed report.
  2. HistoryPage empty-history state & single-report state.
  3. RepositoryPage Indexed papers vs Discover papers tabs, global search, and status badges.
  4. DashboardPage Local vs Online-assisted mode and explicit external search consent validation.

---

## 4. Performance Benchmarks

### Native C17 Synthetic Benchmark (`make bench`)
- **Corpus**: 40 documents (24,000 tokens, 9,496 unique fingerprints)
- **Index Construction Time**: `6.548 ms`
- **Avg Query Time (C17 Inverted Index)**: `0.015 ms` (avg 1.67 candidates)
- **Avg Query Time (Brute Force)**: `12.194 ms` (40 docs scanned)
- **Measured Speedup**: **788.83×**
- **Accuracy**: Precision = `1.0000`, Recall = `1.0000`, F1 = `1.0000` (TP=20, FP=0, FN=0), Exact-interval agreement `12/12`.

### Live Local & Online Timings
- **Local analysis** (`synthetic_demo_submission.txt` vs 15 arXiv papers, 123,889 tokens): `~0.12 ms` similarity engine time.
- **HTTP `/api/analyze/online` job dispatch (non-blocking)**: `0.4 ms` (HTTP `202 Accepted`; concurrent `/api/health` responds immediately).
- **Live cooperative job cancellation (`POST /api/analyze/jobs/{id}/cancel`)**: `178 ms` end-to-end termination.

---

## 5. Live End-to-End Integration Demonstration (Real External APIs, No Mocks)

- **Target Paper**: *FlashAttention: Fast and Memory-Efficient Exact Attention with IO-Awareness* (Tri Dao et al., 2022, arXiv `2205.14135`).
- **Pre-condition Verified**: `GET /api/references?search=FlashAttention` returned `total = 0` on a fresh copy of the 15-paper baseline repository.
- **Submission**: 3-paragraph manuscript containing original Paragraph 1 (33 words), a deliberately copied verbatim excerpt from the open-access FlashAttention paper in Paragraph 2 (50 words), and original Paragraph 3 (21 words).
- **Live Pipeline Execution** (`POST /api/analyze/online` with `consent_external_search=true`, `max_queries=3`, `max_downloads=3`):
  - **Providers Searched**: `openalex`, `arxiv`, `crossref` (`provider_search_incomplete: false`)
  - **Queries Generated & Sent**:
    1. `memory attention bandwidth complexity long sequence`
    2. `independent experimental methodology evaluates throughput scaling variable batch`
    3. `long context neural architectures modern accelerators exhibit pronounced`
  - **Coverage Metrics**:
    - Candidates discovered: `42`
    - Unique candidates (after hash-table deduplication): `40`
    - Papers retrieved & newly indexed: `3` (incrementally added without full index rebuild; `papers_compared` rose from `15` → `18`)
    - Inaccessible or failed: `0`
  - **Verified Similarity & Attribution Output**:
    - Overall Similarity: **48.08%** (Exact: **48.08%**, Modified LCS: **0.00%**, Unmatched: **51.92%**, Sum: **100.00%**)
    - Ranked Source #1: **FlashAttention: Fast and Memory-Efficient Exact Attention with IO-Awareness (2022)** — **48.08% | 50 words** (`https://doi.org/10.52202/068431-1189`)
    - Paragraph-Level Analysis: Paragraph 1 = **0%** (`0/33`), Paragraph 2 = **100%** (`50/50`), Paragraph 3 = **0%** (`0/21`)
  - **Elapsed Time**: `24.16 s` (cold run downloading & indexing 3 full PDFs); `7.60 s` (subsequent cached run).
