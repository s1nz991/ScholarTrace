# ScholarTrace — ISO C17 Academic Paper Similarity Detection System

**ScholarTrace** is a standalone **ISO C17** academic paper similarity detection engine, terminal CLI, and embedded web server engineered as a university **Data Structures and Algorithms (DSA)** semester project.

A single compiled C binary (`./scholartrace`) runs:
- **Standalone Terminal Mode** (no browser required): analyze PDF, DOCX, TXT, or pasted text, manage the SQLite paper repository, import open-access arXiv papers, and trace every DSA stage directly in the terminal.
- **Unified Web Server Mode** (`./scholartrace serve` on **`http://127.0.0.1:8080`**): serves both the bundled static frontend UI (`web/`) and all `/api/*` REST endpoints from a single C process with **zero Python or Node.js runtime dependencies**.

> **Academic Integrity Notice**: Similarity percentages measure lexical overlap against papers indexed in the local ScholarTrace repository. Textual overlap can include properly cited definitions, standard methodology phrasing, or quotations, and **must not** be interpreted as definitive evidence of plagiarism or proof that a matching reference is the original author of a passage.

---

## Algorithmic Reference & Third-Party Acknowledgements

- **[JPlag](https://github.com/jplag/JPlag)**: Referenced strictly for high-level conceptual architecture (token-based similarity detection, anchor matching, and side-by-side comparison reports). ScholarTrace is an **independent ISO C17 implementation** for natural-language academic manuscripts with zero JPlag code or Git history.
- **Foundational Algorithms**: Rabin & Karp (1987) polynomial rolling hash; Schleimer, Wilkerson, & Aiken (SIGMOD 2003) Winnowing document fingerprinting.
- **Bundled Third-Party C Libraries** (`third_party/`, licenses preserved):
  - **SQLite 3.49.1 Amalgamation** (`third_party/sqlite/`) — Public Domain
  - **cJSON 1.7.18** (`third_party/cjson/LICENSE`) — MIT License
  - **CivetWeb 1.16** (`third_party/civetweb/LICENSE.md`) — MIT License
  - **miniz 3.0.2** (`third_party/miniz/LICENSE`) — MIT License (pure-C DOCX ZIP extraction)
- **External Runtime Utilities** (invoked securely via POSIX `fork()` + `execvp()`, never via shell):
  - **Poppler `pdftotext`** — page-aware PDF text extraction preserving `\f` page breaks.
  - **`curl`** — optional SSRF-restricted open-access arXiv full-text PDF import.

---

## Core ISO C17 DSA Implementations (`include/` & `src/`)

| Module | Custom Data Structures & Algorithms | Complexity |
|---|---|---|
| `src/tokenizer.c` | Page-aware normalizer & tokenizer (preserves char offsets, 1-based pages, stop words; joins line-break hyphens; expands UTF-8 ligatures `ﬁ`/`ﬂ`; optional quote & bibliography exclusions) | $O(C + N \log P)$ |
| `src/rolling_hash.c` | Pure ISO C17 61-bit Mersenne prime (`2^61 - 1`) modular arithmetic (`st_mulmod61`), deterministic word hash, $O(1)$ Rabin–Karp rolling k-gram updates (`k=5`), collision verifier | $O(1)$ per step |
| `src/winnowing.c` | Custom circular-buffer **monotonic deque** (`StIndexDeque`) selecting rightmost window minimum (`w=4`) with position deduplication & step tracing | $O(N)$ strictly |
| `src/inverted_index.c` | Custom separate-chaining **hash table** with SplitMix64 mixing & dynamic $2\times$ rehashing, reverse doc posting table for $O(F_{\text{doc}})$ deletion, repetition & DF frequency caps | $O(F_q + A)$ lookup |
| `src/passage_matcher.c` | Exact collision rejection, diagonal grouping (`q - s`), bidirectional token extension (`min_passage_length=8`), per-source deduplication | $O(A \log A + T_{\text{ext}})$ |
| `src/lcs.c` | Bounded token-level **Longest Common Subsequence** explicit 2D DP table + traceback (`W <= 120` tokens) with dense step-gap filtering (`potential_modified`) | $O(W^2)$ bounded |
| `src/intervals.c` | Interval sorting (via `st_merge_sort`) & merging + bitmask union coverage preventing double-counting across overlapping/multi-source matches | $O(M \log M)$ |
| `src/merge_sort.c` | Explicit top-down stable **Merge Sort** (`st_merge_sort`) with auxiliary buffer and deterministic `doc_id` tie-breaking | $O(K \log K)$ worst-case |
| `src/similarity.c` | Unified exact + additional LCS similarity computation & live 7-stage pipeline tracer | End-to-end |

---

## Building & Running ScholarTrace (ISO C17)

### Prerequisites
- **GCC** (or Clang) supporting ISO C17 (`-std=c17`) and **GNU Make**
- **Poppler `pdftotext`** (for PDF text extraction)
- **No Python or Node.js required at runtime!**

### 1. Build the C17 Binary
```bash
make
```
*(Compiles all first-party C17 code with `-std=c17 -O2 -Wall -Wextra -Wpedantic` into `./scholartrace`.)*

### 2. Run the Unified Web Server (Port 8080)
```bash
./scholartrace serve --port 8080
```
Open **`http://127.0.0.1:8080`** in your browser. Both the compiled static frontend (`web/`) and all `/api/*` endpoints are served from this single C17 binary.

### 3. Run Standalone Terminal CLI (Without Browser)
```bash
# Inspect indexed repository stats
./scholartrace stats

# List or search indexed reference papers
./scholartrace list
./scholartrace list --search "Attention"

# Add a local PDF, DOCX, or TXT reference paper
./scholartrace add paper.pdf --title "My Reference Paper" --authors "A. Author, B. Author" --year 2024

# Import a real open-access full-text paper from arXiv (SSRF-restricted to arxiv.org)
./scholartrace import 1706.03762

# Analyze a submitted paper directly in the terminal
./scholartrace analyze data/fixtures/synthetic_demo_submission.txt --title "Demo Submission"

# Run live 7-stage DSA pipeline trace in the terminal
./scholartrace trace "The dominant sequence transduction models are based on complex recurrent or convolutional neural networks that include an encoder and a decoder."

# Rebuild SQLite inverted index in C17
./scholartrace rebuild-index
```

### 4. Run Automated C17 Tests & Benchmarks
```bash
make test    # Builds & runs build/test_scholartrace (15 C17 test groups covering all mandatory cases)
make bench   # Builds & runs build/benchmark_c (40-doc synthetic benchmark vs brute-force baseline)
```

---

## Project Structure

```text
ScholarTrace/
  Makefile                 # Builds scholartrace, build/test_scholartrace, build/benchmark_c
  include/                 # 14 C17 public headers (st_*.h)
  src/                     # 14 first-party ISO C17 source modules
  tests/test_scholartrace.c # Native C17 automated test suite
  bench/benchmark_c.c      # Native C17 deterministic benchmark (Index vs Brute Force)
  third_party/             # Official SQLite, cJSON, CivetWeb, miniz (+ LICENSE files)
  web/                     # Bundled compiled static frontend served on port 8080
  frontend/                # React + Vite frontend source & Vitest UI attribution test
  data/
    fixtures/              # Clearly labeled synthetic demo submission
    metadata/              # Seeded corpus manifest & verified benchmark JSONs
  docs/
    ARCHITECTURE.md
    DSA_CONCEPTS.md
    ALGORITHM_COMPLEXITY.md
    TEST_RESULTS.md
    VIVA_GUIDE.md
  PROJECT_PLAN.md
  README.md
```
