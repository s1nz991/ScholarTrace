# ScholarTrace — Cross-Platform Academic Similarity & Hybrid NLP Engine

**ScholarTrace** is a standalone **ISO C17 + Hybrid NLP** academic research paper similarity and plagiarism review system that runs natively on **Ubuntu Linux** and **Windows 10/11** (no WSL required).

A single compiled C17 binary (`./scholartrace` on Ubuntu, `scholartrace.exe` on Windows) powers:
- **Unified Desktop-Style Web GUI** (`./launch.sh` on Ubuntu, double-click `launch.bat` on Windows): serves the compiled React interface (`web/`) and `/api/*` REST backend on `http://127.0.0.1:8080` in a standalone Chrome/Chromium/Edge application window.
- **One Unified Analyze Document Workflow**: searches the local SQLite repository, extracts and resolves the paper's bibliography references in parallel across OpenAlex, Crossref, arXiv, Europe PMC, Semantic Scholar, CORE, and Unpaywall, discovers additional uncited open-access sources using distinctive phrases, retrieves legally accessible full text, runs hybrid lexical + sequence-alignment + dense semantic comparison, and generates one consolidated report.
- **Two-Tab Report Interface**: **Detailed report** (with clickable exact, modified, and semantic highlights, side-by-side source inspector, and a collapsible cited-references/PDF-upload section) and **Analytics** (4-way similarity breakdown donut, verified textual & semantic source contributions, match distribution, page-wise & positional heatmaps, reference coverage chart, and paragraph/document analytics).
- **Overall Content Similarity**: union-deduplicated score combining exact, modified, and qualifying semantic-only matched regions without double-counting overlapping words, while explicitly retaining separate **Verified textual** (exact + modified), **Semantic-only (review)**, and **Unmatched** percentages summing to `100.00%`.

> **Academic Integrity & Coverage Notice**: Similarity scores reflect only full-text papers actually compared in the local repository plus legally accessible open-access papers retrieved during analysis. Finding metadata or an abstract never counts as full-text retrieval. Paywalled references are never bypassed; users can upload legally obtained PDFs directly inside Detailed report or the Repository page. Verified textual matches and semantic review candidates are clearly distinguished, and shared subject matter alone is never classified as plagiarism.

---

## Quick Start — Ubuntu Linux

### 1. Install Dependencies
```bash
sudo apt update
sudo apt install -y build-essential poppler-utils curl python3 python3-venv
```

### 2. Optional Local Dense Semantic Embeddings (Recommended)
Installs local ONNX `BAAI/bge-small-en-v1.5` (zero paid API keys; automatically detected):
```bash
python3 -m venv .semantic-venv
.semantic-venv/bin/pip install --upgrade pip
.semantic-venv/bin/pip install fastembed numpy pypdf
```
*(Without `.semantic-venv`, ScholarTrace automatically uses its zero-dependency pure-Python concept TF-IDF fallback.)*

### 3. Build & Launch
```bash
make all
./launch.sh
```
Useful launcher commands:
- `./launch.sh` — Start backend (or reuse running instance) and open standalone desktop window
- `./launch.sh --backend-only` — Start backend only on `http://127.0.0.1:8080`
- `./launch.sh --status` — Check `/api/health`
- `./launch.sh --stop` — Gracefully stop the managed backend (flushing SQLite WAL)

---

## Quick Start — Native Windows 10/11 (No WSL Required)

### Option A: Pre-Built Windows Release ZIP (Fastest)
1. Download `ScholarTrace-Windows-x64.zip` from **GitHub Releases** (or the latest **GitHub Actions** artifact) and extract it to a folder such as `C:\ScholarTrace`.
2. *(Optional, recommended for dense semantic embeddings)* Install [Python 3.11+](https://www.python.org/downloads/windows/) (check **"Add Python to PATH"**) and double-click **`setup-windows.bat`** to set up `.semantic-venv` (`fastembed` + `BAAI/bge-small-en-v1.5` + `pypdf` PDF fallback).
3. Double-click **`launch.bat`** to open ScholarTrace in a standalone Microsoft Edge / Chrome desktop window.

### Option B: Build From Source on Windows 10/11
1. Install a C17 compiler (either [MSYS2 UCRT64](https://www.msys2.org/) with `pacman -S mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-poppler make`, or Zig via `winget install zig.zig`) and Python 3.10+.
2. Double-click **`setup-windows.bat`** (or run `setup-windows.bat` from Command Prompt). It compiles `scholartrace.exe` natively (zero `libwinpthread` DLL dependencies), verifies Windows built-in `curl.exe`, checks Poppler `pdftotext.exe` / installs Python `pypdf` fallback, configures `.semantic-venv` with `fastembed` (`BAAI/bge-small-en-v1.5`), and preserves any existing `data\scholartrace.db`.
3. Double-click **`launch.bat`** to start ScholarTrace.

Useful Windows launcher commands:
- `launch.bat` — Start backend + open standalone Edge/Chrome desktop window (automatically selects a free port if `8080` is occupied by another app)
- `launch.bat --backend-only` — Start backend only and exit when ready
- `launch.bat --status` — Print `/api/health` JSON
- `launch.bat --stop` — Gracefully stop the managed backend

---

## Transferring Your Database Between Ubuntu and Windows

ScholarTrace stores all indexed papers, inverted-index fingerprints, and saved reports in a single portable SQLite database: `data/scholartrace.db`.

1. Stop ScholarTrace cleanly on the source machine (`./launch.sh --stop` on Ubuntu or `launch.bat --stop` on Windows). Clean shutdown runs `PRAGMA wal_checkpoint(TRUNCATE)` so all data is flushed into `data/scholartrace.db`.
2. Copy `data/scholartrace.db` into the `data/` folder on the destination machine. *(Do not copy `*.db-wal` / `*.db-shm` files if cleanly stopped; optionally copy `data/embedding_cache.db` to keep warm semantic embeddings.)*
3. Launch ScholarTrace on the destination machine. An existing `data/scholartrace.db` is **never overwritten**, and if a schema upgrade is ever needed, ScholarTrace automatically saves a timestamped `*.pre_migration_*.bak` backup before applying idempotent migrations.

---

## Performance Architecture

- **Parallel Bounded Worker Pools** (`src/online_analysis.c`, `include/st_platform.h`): Uses native POSIX `pthread` on Ubuntu and native Win32 `SRWLOCK` + `_beginthreadex` + `CreateProcessA (CREATE_NO_WINDOW)` on Windows for parallel reference metadata resolution (4 workers), OA full-text retrieval (3 workers), Europe PMC OA rescue (4 workers), and uncited database search/retrieval (3 workers).
- **Multi-Layer Persistent Caches**:
  - `ref_resolution_cache` (SQLite): caches resolved paywalled metadata (7-day TTL) and failing/403 URLs (24-hour TTL) while always prioritizing newly uploaded local PDFs first.
  - `search_cache` (SQLite): caches academic search API responses.
  - `data/embedding_cache.db` (SQLite): caches zlib-compressed `float16` dense embeddings keyed by `(doc_id, content_checksum, model_version, preproc_version)` with lazy ONNX model loading so warm-cache runs avoid loading ONNX Runtime when all units hit cache.

---

## Optional API Configuration (`.env`)

ScholarTrace works out of the box with **OpenAlex**, **arXiv**, **Crossref**, and **Europe PMC**. To raise rate limits or enable Unpaywall/Semantic Scholar/CORE, copy `.env.example` to `.env` (git-ignored) and set any optional keys:
```bash
OPENALEX_API_KEY="your_free_openalex_key"
SCHOLARTRACE_CONTACT_EMAIL="you@university.edu"
UNPAYWALL_EMAIL="you@university.edu"
CROSSREF_MAILTO="you@university.edu"
SEMANTIC_SCHOLAR_API_KEY="your_s2_key"
CORE_API_KEY="your_core_key"
```

---

## Testing & Verification

### Automated Test Suites (Run on Both Ubuntu & Windows in GitHub Actions)
```bash
# 1. C17 core engine, SQLite, security & migration tests (27/27)
make test

# 2. Controlled hybrid regression suite — precision, recall, F1 (9/9)
python3 tests/test_hybrid_regression.py

# 3. Cross-platform parity & live HTTP server end-to-end suite
python3 tests/test_cross_platform_parity.py

# 4. Frontend unit tests & static bundle build (8/8)
npm --prefix frontend test
npm --prefix frontend run build
```

### Standalone CLI Examples
```bash
# Repository statistics
./scholartrace stats

# Unified analysis (local + bibliography resolution + OA discovery + hybrid semantic)
./scholartrace analyze paper.pdf --title "My Paper" --unified --json report.json

# Offline analysis (local repository + hybrid lexical/semantic, zero external network calls)
./scholartrace analyze paper.pdf --title "My Paper" --unified --offline --json report.json

# Add a legally obtained PDF/DOCX/TXT reference paper
./scholartrace add reference.pdf --title "Reference Paper" --authors "A. Author" --year 2024
```

---

## Core Architecture & Bundled Third-Party Libraries

| Layer | Implementation |
|---|---|
| Core DSA Engine (`src/`) | Page-aware tokenizer, 61-bit Rabin–Karp rolling hash (`k=5`), $O(N)$ monotonic-deque Winnowing (`w=4`), SplitMix64 inverted index, diagonal passage extension, bounded 2D DP LCS, interval union deduplication, explicit Merge Sort |
| Cross-Platform OS Layer (`include/st_platform.h`) | Unified POSIX + Win32 (`SRWLOCK`, `_beginthreadex`, `CreateProcessA` with `CREATE_NO_WINDOW`, `Winsock2`, `GetTempFileNameA`) — zero shell invocation, zero `libwinpthread` dependency |
| Hybrid NLP (`scripts/hybrid_nlp_engine.py`) | Sentence & paragraph segmentation, stem-aware sequence alignment, local ONNX `BAAI/bge-small-en-v1.5` (`fastembed`) with persistent SQLite `float16` embedding cache and pure-Python concept TF-IDF fallback |
| Third-Party C Libraries (`third_party/`) | SQLite 3.49.1 (Public Domain), cJSON 1.7.18 (MIT), CivetWeb 1.16 (MIT), miniz 3.0.2 (MIT) |
| Compiled Frontend (`web/`) | React + Vite single-page app served with `Cache-Control: no-cache, must-revalidate` so stale bundles are never loaded |

---

## Documented Limitations

- **Paywalled Content**: ScholarTrace never scrapes or bypasses publisher paywalls. Unavailable references are clearly reported with inline legal PDF upload buttons.
- **Scanned Image PDFs**: PDF text extraction uses Poppler `pdftotext` (with `pypdf` fallback on Windows); image-only scanned PDFs without an embedded text layer require OCR prior to submission.
- **External API Latency**: Cold-cache online analysis speed depends on remote OpenAlex, Crossref, Europe PMC, and publisher response times; warm-cache re-analysis completes in ~20–25 seconds.
- **Academic Judgment**: High similarity can reflect legitimate quotations, definitions, or properly cited methodology; unmatched content does not prove originality.
