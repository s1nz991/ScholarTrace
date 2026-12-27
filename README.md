# ScholarTrace V2 — ISO C17 Academic Search, Similarity Detection & Report Analytics

**ScholarTrace V2** is a standalone **ISO C17** academic paper similarity detection engine, global open-access research discovery catalog, report analytics system, terminal CLI, and embedded web server engineered around classic **Data Structures and Algorithms (DSA)**.

A single compiled C17 binary (`./scholartrace`) powers:
- **Unified Web Server Mode** (`./scholartrace serve --port 8080` at **`http://127.0.0.1:8080`**): serves both the compiled static React UI (`web/`) and all `/api/*` REST endpoints from a single C process with **zero Python or Node.js runtime dependencies**.
- **Standalone Terminal CLI Mode** (no browser required): analyze PDF, DOCX, TXT, or pasted text in local-only or online-assisted mode, discover papers across OpenAlex/arXiv/Crossref, manage the SQLite paper repository, and trace the DSA pipeline.

> **Academic Integrity & Coverage Notice**: Similarity percentages measure lexical overlap strictly against full-text papers actually compared in the local repository (plus any legally accessible open-access papers retrieved and indexed during online-assisted analysis). Unmatched content does **not** prove originality, a paper existing in an external catalog does **not** mean its full text was analyzed, and ScholarTrace does **not** claim exhaustive internet-wide coverage or guaranteed plagiarism detection.

---

## Windows 10/11

ScholarTrace can be built for Windows using the MSYS2 MSYS runtime (no WSL, Python or Node.js required). Install [MSYS2](https://www.msys2.org/), update it, then run `setup-windows.bat` once and `launch.bat` to open the existing GUI in Edge or Chrome. See [Windows setup and database transfer](docs/WINDOWS.md). Ubuntu continues to use `make` and `./launch.sh`. On Windows, run `launch.bat "C:\path\to\scholartrace.db"` to use a transferred database directly; the launcher prints the database path and loaded paper count.

---

## Similarity coverage
Bibliography is excluded by default (toggle in advanced settings, or use `--include-bib`). Online analysis uses eligible body keywords, distinctive phrases and up to two citation DOIs within the query budget. Automatic provider selection starts with OpenAlex and may use Europe PMC, Crossref or arXiv when appropriate. Only lawfully accessible extracted full text is indexed; DOIs themselves are not matches. The report shows the local corpus at start, newly indexed papers, total compared, and coverage warnings. A low score against a small corpus is not an originality verdict.

## What's New in ScholarTrace V2

### 1. Comprehensive Report & Document Content Analytics
Each similarity report includes two tabs — **Detailed report** and **Analytics** — plus aggregate **Report History Analytics** on the History page:
- **Similarity Distribution (Donut Chart + Table)**: Mutually exclusive breakdown of **Exact matching content**, **Modified matching content**, and **Unmatched content** summing to exactly `100.00%` (computed via largest-remainder basis-point normalization; unmatched content is never labeled original).
- **Source Contribution (Horizontal Bar Chart + Overlap Accounting)**: Ranks matching papers by matching word count and similarity percentage, separates words unique to each source vs. shared across sources, and explicitly warns when overlapping matches make individual source percentages non-additive.
- **Document Similarity Heatmap**: Divides the submitted document into positional segments with color intensity encoding similarity concentration; clicking any segment navigates directly to the corresponding passage in the Detailed report tab.
- **Paragraph-Level Analysis (Bar Chart + Table)**: Detects real paragraph boundaries from tracked character offsets and verified matching intervals, reporting paragraph number, page, eligible words, matching words, and similarity percentage.
- **Document Content Analytics**: Total words, eligible words, UTF-8 character counts (with/without spaces), sentences, paragraphs, unique words, average sentence length, vocabulary diversity (type-token ratio), most frequent words, top 15 stop-word-filtered keywords (counted via C separate-chaining hash table and sorted with explicit Merge Sort), longest verified matching passage, and distinct matching sources.
- **Report History Analytics** (`GET /api/reports/analytics`): Chronological similarity trend over time, total analyzed documents, average/highest/lowest similarity percentages, and frequently matched sources (handles empty and single-report histories cleanly). Older V1 saved reports automatically hydrate analytics on read and JSON export.

### 2. Hybrid Global Academic Paper Discovery & Incremental Indexing
The **Repository** page provides two sections — **Indexed papers** and **Discover papers**:
- **Multi-Provider Search** (`src/academic_search.c`):
  - **OpenAlex** (primary multidisciplinary catalog, with full `abstract_inverted_index` reconstruction via dynamic array + `st_merge_sort`)
  - **arXiv** (Atom XML search + direct open-access PDF retrieval)
  - **Crossref** (DOI lookup and publication metadata with JATS tag stripping)
  - **Unpaywall** (optional DOI open-access full-text resolver when contact email is configured)
  - **Semantic Scholar** (optional Academic Graph search when API key is configured)
- **Search & Filters**: Keyword, paper title, author, and DOI lookup; publication year range; open-access filter; provider filter; relevance/year sorting; pagination; persistent SQLite response caching (`search_cache` table).
- **Clear Indexing Statuses**: `Metadata only`, `Full text available`, `Downloading`, `Extracting text`, `Indexed`, `Full text unavailable`, and `Import failed`.
- **Incremental Indexing & Deduplication** (`src/fulltext_retriever.c`, `src/repository.c`): Deduplicates across DOI, OpenAlex ID, arXiv ID, and pure-C SHA-256 content checksum (with normalized title + year as secondary candidate matching). Newly imported papers insert only their own fingerprints into SQLite and the live inverted index without rebuilding the corpus index.

### 3. Automatic Online-Assisted Similarity Detection
The **New analysis** page supports two modes:
- **Local analysis** (default): Preserves exact offline local-only similarity detection behavior.
- **Online-assisted analysis** (`src/online_analysis.c`):
  - Requires explicit user consent before sending any extracted keywords, phrases or citation DOI identifiers externally; **never transmits the full submitted document**.
  - Runs asynchronously in a background `pthread` (`POST /api/analyze/online` -> HTTP `202 Accepted`), keeping the CivetWeb HTTP server completely non-blocking.
  - Extracts bounded informative keywords and distinctive multiword passage phrases, searches integrated providers, deduplicates and ranks candidates, downloads a bounded number of legally accessible OA PDFs, extracts real text via `pdftotext`, incrementally indexes them, compares using the exact C17 DSA engine, and outputs a full **Coverage & Transparency** report.
  - Supports 6 live progress stages, cooperative job cancellation (`POST /api/analyze/jobs/{id}/cancel`), bounded timeouts, disk quotas, and graceful fallback on network/provider failures.

---

## Core ISO C17 Architecture & DSA Implementations (`include/` & `src/`)

| Module | Custom Data Structures & Algorithms | Complexity |
|---|---|---|
| `src/tokenizer.c` | Page-aware normalizer & tokenizer preserving char offsets, 1-based pages, line-break hyphenation, UTF-8 ligatures, optional quote/bibliography exclusions | $O(C + N \log P)$ |
| `src/rolling_hash.c` | 61-bit Mersenne prime (`2^61 - 1`) Rabin–Karp polynomial rolling hash (`k=5`) + exact collision verifier | $O(1)$ per step |
| `src/winnowing.c` | Circular-buffer **monotonic deque** (`StIndexDeque`) selecting rightmost window minimum (`w=4`) | $O(N)$ strictly |
| `src/inverted_index.c` | Separate-chaining **hash table** with SplitMix64 mixing, dynamic $2\times$ rehashing, reverse doc posting table for incremental insert/delete | $O(F_q + A)$ lookup |
| `src/passage_matcher.c` | Exact anchor verification, diagonal grouping (`q - s`), bidirectional extension (`min_passage_length=8`), per-source deduplication | $O(A \log A + T_{\text{ext}})$ |
| `src/lcs.c` | Bounded token-level **Longest Common Subsequence** explicit 2D DP table + traceback (`W <= 120`) | $O(W^2)$ bounded |
| `src/intervals.c` | Interval sorting (via `st_merge_sort`) & merging + bitmask union coverage preventing multi-source double-counting | $O(M \log M)$ |
| `src/merge_sort.c` | Explicit top-down stable **Merge Sort** (`st_merge_sort`) with deterministic tie-breaking | $O(K \log K)$ worst-case |
| `src/analytics.c` | Custom separate-chaining **word-frequency hash table**, binary-search stop-word filter, Merge Sort ranking, paragraph offset & heatmap interval processing | $O(N + U \log U)$ |
| `src/http_client.c` | Pure-C FIPS 180-4 **SHA-256**, SSRF/DNS URL & hop-by-hop redirect validator, per-provider throttling, retry/backoff, cancellable `fork`+`execvp` curl wrapper | Bounded |
| `src/academic_search.c` | Multi-provider parsers (OpenAlex inverted-index reconstruction, Crossref, arXiv Atom XML, Semantic Scholar, Unpaywall), **hash-table candidate deduplication**, Merge Sort ranking | $O(C \log C)$ |
| `src/fulltext_retriever.c` | Legal OA URL resolution, MIME & `%PDF-` magic-byte validation (rejects HTML paywalls), disk quota enforcement, incremental indexing | Per paper |
| `src/online_analysis.c` | Informative keyword + distinctive passage-phrase query extraction, non-blocking `pthread` job queue, live progress/cancellation, coverage accounting | Bounded |

### Bundled Third-Party C Libraries (`third_party/`)
- **SQLite 3.49.1 Amalgamation** (`third_party/sqlite/`) — Public Domain
- **cJSON 1.7.18** (`third_party/cjson/LICENSE`) — MIT License
- **CivetWeb 1.16** (`third_party/civetweb/LICENSE.md`) — MIT License
- **miniz 3.0.2** (`third_party/miniz/LICENSE`) — MIT License
- External CLI utilities invoked strictly via POSIX `fork()` + `execvp()` (never via shell): Poppler `pdftotext` and `curl`.

---

## Exact Build & Launch Commands

### Prerequisites
- C17 compiler (`gcc` or bundled `.tools/zig/zig cc` auto-detected by `Makefile`) and GNU `make`
- `pdftotext` (Poppler) for PDF extraction and `curl` for external open-access search/import
- **No Python or Node.js required at runtime.** (Node.js is only needed if rebuilding frontend sources in `frontend/`.)

### 1. Build the C17 Binary
```bash
make
```
Compiles all first-party C17 sources with `-std=c17 -O2 -Wall -Wextra -Wpedantic` into `./scholartrace`.

### 2. Launch the Web Application (Port 8080)
```bash
./scholartrace serve --port 8080
```
Open **`http://127.0.0.1:8080`** in your browser. Both the compiled static UI (`web/`) and all `/api/*` endpoints run from this single C17 process.

### 3. Rebuild Frontend Assets (Optional — Only After Editing `frontend/`)
```bash
npm --prefix frontend run build
rm -rf web/* && cp -r frontend/dist/* web/
```

### 4. Standalone Terminal CLI Commands
```bash
# Repository statistics and indexed papers
./scholartrace stats
./scholartrace list
./scholartrace list --search "Attention"

# Discover academic papers across OpenAlex, arXiv, and Crossref
./scholartrace discover "flashattention memory efficient" --open-access

# Local-only similarity analysis (offline-capable)
./scholartrace analyze data/fixtures/synthetic_demo_submission.txt --title "Demo Submission"

# Online-assisted similarity analysis (explicit --consent required)
./scholartrace analyze submission.txt --title "Online Review" --online --consent --max-queries 4 --max-downloads 5 --timeout 60

# Add a local PDF/DOCX/TXT reference paper or import directly from arXiv
./scholartrace add paper.pdf --title "Reference Paper" --authors "A. Author" --year 2024
./scholartrace import 1706.03762

# Run automated C17 test suite (23 test groups) and synthetic benchmark
make test
make bench
```

---

## API Configuration Instructions

ScholarTrace works out of the box with **OpenAlex**, **arXiv**, and **Crossref** without mandatory paid credentials. However, configuring optional environment variables improves rate limits and unlocks additional open-access resolution:

1. Copy `.env.example` for reference (do not commit secrets or `.env` files):
   ```bash
   cp .env.example .env
   ```
2. Export any optional credentials before starting `./scholartrace serve`:
   ```bash
   export OPENALEX_API_KEY="your_free_openalex_key"           # Free $1/day personal quota: https://openalex.org/settings/api
   export SCHOLARTRACE_CONTACT_EMAIL="you@university.edu"     # Crossref Polite Pool + OpenAlex + Unpaywall email
   export UNPAYWALL_EMAIL="you@university.edu"                # Optional override for Unpaywall OA PDF lookup
   export CROSSREF_MAILTO="you@university.edu"                # Optional override for Crossref Polite Pool
   export SEMANTIC_SCHOLAR_API_KEY="your_s2_api_key"          # Optional: enables Semantic Scholar (1 req/sec pacing)
   ```
3. Optional conservative resource limit overrides (student-laptop defaults shown):
   - `SCHOLARTRACE_MAX_QUERIES=6` (range `1..8`)
   - `SCHOLARTRACE_MAX_CANDIDATES_PER_QUERY=10` (range `1..15`)
   - `SCHOLARTRACE_MAX_DOWNLOADS=12` (range `1..12`)
   - `SCHOLARTRACE_MAX_DISK_MB=250` (range `20..2048`)
   - `SCHOLARTRACE_ONLINE_TIMEOUT_SEC=120` (range `10..180`)
   - `SCHOLARTRACE_REQUEST_TIMEOUT_SEC=18` (range `5..45`)
   - `SCHOLARTRACE_MAX_PDF_MB=15` (range `2..25`)

---

## Database Schema & Backward-Compatible Migrations

On startup, `st_repo_open()` automatically runs idempotent V1 → V2 migrations documented in [001_v2_academic_catalog.sql](docs/migrations/001_v2_academic_catalog.sql):
- Preserves all existing `papers`, `fingerprints`, and `reports` rows untouched.
- Extends `papers` with `openalex_id`, `arxiv_id`, `semantic_scholar_id`, `provider`, `venue`, `abstract`, `open_access`, `oa_url`, `pdf_url`, `indexing_status`, `import_timestamp`, `content_checksum` (SHA-256), and `extracted_text_path`, backfilling existing rows automatically.
- Extends `reports` with `analysis_mode` and `coverage_json`.
- Adds `search_cache` (TTL-based persistent provider response cache) and `schema_migrations`.

---

## Security & Privacy Safeguards

- **Explicit Consent & Data Minimization**: Online-assisted analysis requires explicit opt-in consent (`consent_external_search=true` / `--consent`) and sends only short extracted keyword and distinctive passage queries (`<= 120` chars) — never the full submitted document.
- **SSRF & Redirect Hardening**: External requests enforce strict `https://`, reject credentials/non-443 ports/local hostnames/private IPv4 & IPv6 ranges, resolve DNS via `getaddrinfo()` before connecting, and validate every HTTP redirect hop manually (`--max-redirs 0`, max 5 hops).
- **No Shell Execution**: External `curl` and `pdftotext` utilities are invoked strictly via POSIX `fork()` + `execvp()`.
- **No Paywall Bypass**: Full-text downloads require legal OA URLs and validate `%PDF-` magic bytes / MIME types, rejecting HTML paywall/login pages as `full_text_unavailable` and never indexing abstracts as full-text evidence.

---

## Documented Limitations

- **Coverage Scope**: Online-assisted analysis inspects only a bounded number of top-ranked open-access papers per run (default 6 queries, up to 12 downloads) plus locally indexed papers. Closed-access/paywalled articles remain metadata-only and are never scraped or bypassed.
- **Lexical Overlap vs. Plagiarism**: Unmatched content does not prove originality, and matched text may represent legitimate citations, definitions, equations, or common technical phrasing.
- **PDF Extraction**: Text extraction relies on Poppler `pdftotext`; image-only scanned PDFs without an embedded text layer cannot be indexed without OCR.
- **API Rate Limits**: Without an `OPENALEX_API_KEY`, OpenAlex shares an IP-based daily pool; Semantic Scholar requires an API key for predictable 1 req/sec throughput; Unpaywall requires a valid contact email.
- **Browser Screenshots**: The automated verification environment used during V2 development is headless without Chromium/WebKit GUI libraries; UI behavior is verified via automated Vitest + Testing Library suites, and visual verification should be performed directly in a desktop browser at `http://127.0.0.1:8080`.

---

## Verification & Performance Summary

See [docs/TEST_RESULTS.md](docs/TEST_RESULTS.md) for complete test outputs, benchmark metrics, and live end-to-end integration results:
- **C17 Automated Test Suite (`make test`)**: **23 / 23 passed** (0 warnings under `-std=c17 -O2 -Wall -Wextra -Wpedantic`).
- **Frontend Automated Test Suite (`npm --prefix frontend test`)**: **6 / 6 passed** across 3 Vitest suites.
- **C17 Synthetic Benchmark (`make bench`)**: **788.83× speedup** over brute-force baseline (`0.015 ms` vs `12.194 ms`), **Precision = 1.0000, Recall = 1.0000, F1 = 1.0000**.
- **Local Baseline Regression**: `data/fixtures/synthetic_demo_submission.txt` produces the exact pre-V2 score (**37.41%** overall = **30.07%** exact + **+7.34%** LCS).
- **Live Online-Assisted Integration Demo**: Using an unindexed open-access paper (*FlashAttention*, arXiv `2205.14135`), ScholarTrace discovered 42 raw / 40 unique candidates across OpenAlex, arXiv, and Crossref, downloaded and incrementally indexed 3 OA PDFs in 24.16 s (7.60 s cached), and attributed the copied paragraph accurately (**48.08%** overall, **100%** on Paragraph 2, **0%** on Paragraphs 1 & 3).
