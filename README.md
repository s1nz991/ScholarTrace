# ScholarTrace V3 — Unified Academic Similarity, Source Discovery & Hybrid NLP Engine

**ScholarTrace** is a standalone **ISO C17 + Hybrid NLP** academic research paper similarity and plagiarism review system, global open-access source discovery engine, report analytics dashboard, terminal CLI, and embedded web server.

A single compiled C17 binary (`./scholartrace`) powers:
- **Unified Web Application** (`./launch.sh` on Ubuntu or `./scholartrace serve --port 8080` at **`http://127.0.0.1:8080`**): serves the compiled static React UI (`web/`) and all `/api/*` REST endpoints from a single C process with an optional local Python semantic embedding helper (`scripts/hybrid_nlp_engine.py`).
- **One Unified Analyze Document Workflow**: Automatically searches the local SQLite repository, extracts and resolves the submitted paper's bibliography references (OpenAlex, Crossref, arXiv, Europe PMC, Semantic Scholar, CORE, Unpaywall), discovers additional uncited open-access sources using distinctive phrases, retrieves legally accessible full text, runs hybrid lexical + sequence-alignment + semantic comparison, and generates one consolidated report.
- **Standalone Terminal CLI Mode** (no browser required): run unified or offline analysis on PDF, DOCX, TXT, or pasted text, manage the SQLite paper repository, and run automated benchmarks.

> **Academic Integrity & Coverage Notice**: Textual similarity percentages measure deduplicated lexical overlap strictly against full-text papers actually compared in the local repository plus legally accessible open-access papers retrieved during analysis. Finding metadata or an abstract never counts as full-text retrieval. Paywalled references are never bypassed; users may upload legally obtained PDFs directly into the Repository. Semantic relatedness is reported separately for human review and shared subject matter alone is not classified as plagiarism.

---

## Key Capabilities

### 1. Unified Analyze Document Workflow (`POST /api/analyze/unified`)
All legacy separate modes (Local Analysis, Online-Assisted Analysis, Manual Literature Review, Automatic Reference Check) are merged into a single **Analyze Document** flow:
- **Bibliography Extraction & 3-Pass Resolution** (`src/reference_extractor.c`, `src/online_analysis.c`): Parses IEEE `[1]`, numbered `1.`, and author-year citations (handling wrapped PDF lines, DOIs, arXiv IDs, years, and author surnames), matches against the local SQLite repository first, resolves remaining entries across OpenAlex/Crossref/arXiv/Europe PMC, retrieves legal OA full texts (arXiv PDFs, Europe PMC JATS XML, OpenAlex multi-location OA PDFs, institutional repository `citation_pdf_url` links, Unpaywall), and explicitly flags paywalled or unavailable references with an inline **Upload PDF** button.
- **Hybrid Lexical + Semantic Detection** (`src/passage_matcher.c`, `src/lcs.c`, `src/hybrid_engine.c`, `scripts/hybrid_nlp_engine.py`):
  - Exact phrase matching + 61-bit Rabin–Karp rolling hash & monotonic-deque Winnowing inverted index for fast candidate discovery.
  - Bounded DP sequence alignment + sentence-level stem-aware alignment for modified passages.
  - Local dense semantic embeddings (`fastembed` with `BAAI/bge-small-en-v1.5` or `sentence-transformers` with `all-MiniLM-L6-v2`, with a zero-dependency pure-Python TF-IDF concept fallback — no paid APIs).
  - Union-based deduplication (`src/intervals.c`) ensuring overlapping matches across multiple sources are never double-counted.
  - Excludes bibliography sections (while preserving trailing **Appendix** sections), common academic boilerplate phrases, and isolated stopwords from plagiarism scoring.
  - Distinguishes **Cited** vs. **Uncited** matches via in-text citation proximity detection (`[8]`, `[6-10]`, `Author (2012)`, `Author et al.`).

### 2. Consolidated Report & Analytics Dashboard
Each report provides **Detailed report**, **References**, and **Analytics** views:
- **Summary Metrics**: Overall deduplicated textual similarity %, exact vs. modified %, separate semantic relatedness % and passage count, total matched words / eligible words, matching sources, and reference retrieval coverage (`X / Y` full text).
- **Passage Comparison Inspector**: Side-by-side submitted vs. reference excerpts, page numbers, exact/modified badge, cited/uncited attribution badge, source authors/year/DOI/link, and multi-source switcher.
- **Analytics Dashboard**:
  1. Similarity breakdown donut chart (exact / modified / unmatched)
  2. Source contribution horizontal bar chart with overlap accounting
  3. Page-wise similarity heatmap & positional segment heatmap
  4. Exact vs. modified & cited vs. uncited match distribution
  5. Reference retrieval coverage stacked chart
  6. Semantic passage review summary & table
  - Plus paragraph-level analysis, document content KPIs, and report history trends.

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

## Simple Dependency Installation & Launch Instructions

### Ubuntu / Debian Linux
1. **System packages** (Poppler for PDF extraction, `curl` for OA academic APIs, `make` & C17 compiler — or use bundled `.tools/zig/zig cc`):
   ```bash
   sudo apt update
   sudo apt install -y build-essential poppler-utils curl python3 python3-venv
   ```
2. **Optional local dense semantic embeddings** (recommended — 100% local ONNX `BAAI/bge-small-en-v1.5`, zero paid APIs; automatically detected by ScholarTrace):
   ```bash
   python3 -m venv .semantic-venv
   .semantic-venv/bin/pip install --upgrade pip
   .semantic-venv/bin/pip install fastembed
   ```
   *(If `.semantic-venv` is not installed, ScholarTrace automatically falls back to its built-in zero-dependency pure-Python concept TF-IDF semantic review.)*
3. **Build & launch**:
   ```bash
   make all
   ./launch.sh              # Launches backend + standalone Chrome/Chromium window at http://127.0.0.1:8080
   # or backend-only:
   ./launch.sh --backend-only
   ```

### Windows (MSYS2 / MinGW-w64 or WSL2)
- **Recommended (WSL2 Ubuntu)**: Follow the Ubuntu instructions above and open `http://127.0.0.1:8080` in your Windows browser.
- **Native Windows (MSYS2 MinGW-w64)**:
  1. Install `mingw-w64-x86_64-gcc`, `make`, `mingw-w64-x86_64-poppler`, `curl`, and Python 3.10+.
  2. Optionally create `.semantic-venv` (`python -m venv .semantic-venv && .semantic-venv\Scripts\pip install fastembed`).
  3. Build (`make all`) and run (`scholartrace.exe serve --port 8080`).

### Rebuild Frontend Assets (Only After Editing `frontend/`)
```bash
npm --prefix frontend install
npm --prefix frontend test
npm --prefix frontend run build   # Outputs compiled static bundle directly into web/
```

### Standalone Terminal CLI Commands
```bash
# Repository statistics and indexed papers
./scholartrace stats
./scholartrace list --search "Sensor"

# Unified analysis (local + bibliography resolution + OA discovery + hybrid semantic)
./scholartrace analyze paper.pdf --title "My Paper" --unified --json report.json

# Offline unified analysis (local repository + hybrid lexical/semantic, no external API calls)
./scholartrace analyze paper.pdf --title "My Paper" --unified --offline --json report.json

# Add a legally obtained PDF/DOCX/TXT reference paper
./scholartrace add reference.pdf --title "Reference Paper" --authors "A. Author" --year 2024

# Run all automated test suites (27 C17 unit tests + 8 controlled hybrid regression tests + 7 frontend tests)
make test
python3 tests/test_hybrid_regression.py
npm --prefix frontend test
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
   - `SCHOLARTRACE_MAX_QUERIES=4` (range `1..8`)
   - `SCHOLARTRACE_MAX_CANDIDATES_PER_QUERY=6` (range `1..15`)
   - `SCHOLARTRACE_MAX_DOWNLOADS=5` (range `1..12`)
   - `SCHOLARTRACE_MAX_DISK_MB=250` (range `20..2048`)
   - `SCHOLARTRACE_ONLINE_TIMEOUT_SEC=60` (range `10..180`)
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

- **Coverage Scope**: Online-assisted analysis inspects only a bounded number of top-ranked open-access papers per run (default 4 queries, 5 downloads) plus locally indexed papers. Closed-access/paywalled articles remain metadata-only and are never scraped or bypassed.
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
