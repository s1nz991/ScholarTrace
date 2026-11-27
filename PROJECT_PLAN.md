# ScholarTrace — Project Plan & Progress Tracker

Single source of truth for the **ISO C17** ScholarTrace implementation, verified test/benchmark results, corpus statistics, and known limitations.

## Migration & Implementation Status

- [x] **Core C17 DSA Engine (`src/*.c`, `include/*.h`)**: Pure ISO C17 implementations compiled with `-std=c17 -O2 -Wall -Wextra -Wpedantic` (zero warnings):
  - `tokenizer.c`, `rolling_hash.c`, `winnowing.c`, `merge_sort.c`, `intervals.c`, `inverted_index.c`, `passage_matcher.c`, `lcs.c`, `similarity.c`.
- [x] **Document Parsing (`src/doc_parser.c`)**:
  - PDF extraction via securely `fork()`+`execvp()`-invoked Poppler `pdftotext` preserving `\f` page breaks, detecting encrypted/malformed/scanned PDFs.
  - Pure-C DOCX extraction via bundled `miniz` ZIP reader + XML parser.
  - Plain-text & pasted-text parsing with filename traversal sanitization and 25 MB limit.
- [x] **Native SQLite Repository & arXiv Importer (`src/repository.c`)**:
  - Uses official SQLite 3.49.1 native C API (`sqlite3.c`) with WAL mode, foreign keys, startup index recovery, and SSRF-restricted open-access arXiv full-text PDF import.
- [x] **Standalone Terminal CLI (`src/main.c`, `src/report.c`)**:
  - Full terminal operation without a browser (`analyze`, `add`, `import`, `list`, `remove`, `rebuild-index`, `trace`, `stats`, `serve`).
- [x] **Unified Embedded HTTP Server (`src/http_server.c`)**:
  - CivetWeb 1.16 serving both compiled static frontend assets (`web/`) and all `/api/*` REST endpoints on **`http://127.0.0.1:8080`** with zero Python or Node.js runtime dependencies.
- [x] **Automated C17 Tests & Benchmarks**:
  - `make test`: **15 / 15 C17 test groups PASSED** (covering all mandatory scenarios 1–19).
  - Frontend Vitest (`ReportPage.test.jsx`): **1 / 1 PASSED** (Test #20 clickable source attribution & multi-source switcher).
  - `make bench`: **Precision = 1.0000, Recall = 1.0000, F1 = 1.0000**, **0.066 ms/query**, **805.47× speedup** over C17 brute-force baseline.
- [x] **Real Academic Corpus Verification**:
  - Rebuilt C17 inverted index on all **15 real full-text open-access arXiv papers** in `data/scholartrace.db`: **123,889 tokens**, **46,439 unique fingerprints**, **49,583 postings**.

## Verified C17 Results (Actual Measured Values)

| Verification Item | Verified C17 Result |
|---|---|
| Compiler Strictness | `-std=c17 -O2 -Wall -Wextra -Wpedantic` — **0 warnings, 0 errors** on all first-party C17 modules |
| Native C17 Test Suite (`build/test_scholartrace`) | **15 / 15 test groups PASSED** (0 failed) |
| Frontend Attribution Test (`vitest run`) | **1 / 1 PASSED** |
| C17 Synthetic Benchmark (`build/benchmark_c`) | 40 docs (24,000 tokens), 9,496 unique fingerprints, index build **28.753 ms** |
| C17 Benchmark Accuracy | **Precision = 1.0000, Recall = 1.0000, F1 = 1.0000** (`TP=20, FP=0, FN=0`) |
| C17 Benchmark Speedup | **0.066 ms/query** (indexed) vs **52.920 ms/query** (brute force) → **805.47× speedup**, `12/12` exact agreement |
| Real Open-Access Corpus (re-indexed in C17) | **15 real full-text arXiv PDFs**, **123,889 tokens**, **46,439 unique fingerprints**, **49,583 postings** |
| Live CLI & HTTP `:8080` Analysis (`synthetic_demo_submission.txt`) | **37.41% overall** (`30.07%` exact + `7.34%` LCS) across 3 real arXiv sources (*BERT* 13.99%, *Attention Is All You Need* 12.24%, *Adam* 11.19%) in **0.526 ms** |

## Known Limitations

- Lexical and structural similarity engine (Rabin–Karp + Winnowing + bounded token-level LCS); does not claim deep semantic paraphrase detection across completely rewritten vocabulary.
- Similarity scores measure textual overlap against papers indexed in the local SQLite repository and are never definitive evidence of plagiarism or original authorship.
- UI highlights map onto extracted document text with tracked character offsets and page dividers rather than PDF canvas coordinate overlays.
- Scanned image-only PDFs without an embedded text layer cannot be extracted without OCR and return a clear error.
- External open-access paper imports are strictly limited to `arxiv.org` / `export.arxiv.org` over HTTPS to prevent SSRF.
- *Build environment note*: In this snap-sandboxed workspace where system `/usr/bin/gcc` and `/usr/include` are absent, binaries were compiled and verified using a portable Clang/Zig C17 compiler targeting `x86_64-linux`; the `Makefile` defaults to standard `CC ?= gcc` with strict `-std=c17` for standard Linux/GCC university machines.
