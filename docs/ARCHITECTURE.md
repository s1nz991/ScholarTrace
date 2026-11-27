# ScholarTrace — ISO C17 System Architecture

## 1. Architectural Philosophy & Independence

ScholarTrace is an independently implemented **ISO C17** academic paper similarity detection system designed for natural-language research manuscripts (PDF, DOCX, TXT, and pasted text).

It draws high-level conceptual inspiration from **[JPlag](https://github.com/jplag/JPlag)** (token-based matching, anchor verification, non-overlapping coverage, and side-by-side match reporting), while being written completely from scratch in C17 with zero JPlag code, zero JPlag Git history, and zero Python or Node.js runtime dependencies.

## 2. Single-Binary Runtime Architecture

```mermaid
flowchart TB
    CLI["Standalone Terminal CLI (./scholartrace analyze|add|import|list|trace|stats)"]
    BROWSER["Browser UI (Bundled static HTML/CSS/JS in web/)"]
    HTTP["Embedded CivetWeb C HTTP Server (:8080)"]
    PARSER["C17 Document Parser (fork+execvp pdftotext PDF, miniz DOCX, TXT)"]
    REPO["Native SQLite C API Repository + SSRF-Protected arXiv Importer"]
    DSA["Pure ISO C17 DSA Engine (src/*.c)"]
    DB[("SQLite Database (data/scholartrace.db)")]

    BROWSER -->|HTTP :8080 Static + /api/*| HTTP
    HTTP --> PARSER
    HTTP --> REPO
    HTTP --> DSA
    CLI --> PARSER
    CLI --> REPO
    CLI --> DSA
    REPO --> DSA
    REPO --> DB
```

## 3. Core C17 DSA Detection Pipeline

```mermaid
flowchart LR
    T["1. tokenizer.c\n(offsets + pages)"] --> RH["2. rolling_hash.c\n(61-bit Rabin-Karp, k=5)"]
    RH --> W["3. winnowing.c\n(Circular Monotonic Deque, w=4)"]
    W --> IDX["4. inverted_index.c\n(Chained Hash Table + Rehash)"]
    IDX --> PM["5. passage_matcher.c\n(Verify + Diagonal Extend >=8)"]
    PM --> LCS["6. lcs.c\n(Bounded 2D DP <=120 tok)"]
    PM --> IM["7. intervals.c\n(Merge Sort + Union Mask)"]
    LCS --> IM
    IM --> MS["8. merge_sort.c\n(Stable Ranking + Tie-Break)"]
    MS --> REP["9. report.c\n(Sweep-Line Segments + CLI/JSON)"]
```

## 4. Module Breakdown

- **Core DSA Layer (`src/` & `include/`)**:
  - `tokenizer.c` — UTF-8 ligature expansion, line-break hyphen repair, page-span binary search, bibliography & quote exclusion.
  - `rolling_hash.c` — Pure ISO C17 61-bit Mersenne modular multiplication (`st_mulmod61`), deterministic word hash, $O(1)$ rolling k-gram hash, collision verification.
  - `winnowing.c` — Custom circular-buffer monotonic deque (`StIndexDeque`) achieving strict $O(N)$ sliding-window minimum with rightmost-minimum tie-breaking.
  - `inverted_index.c` — Custom separate-chaining hash table (`StInvertedIndex`) with SplitMix64 bucket hashing, automatic $2\times$ rehashing at 0.75 load factor, reverse document registry for $O(F_{\text{doc}})$ removal, and frequency caps.
  - `passage_matcher.c` — Collision rejection, diagonal Merge Sort, bidirectional exact extension, per-source deduplication.
  - `lcs.c` — Anchor clustering + explicit 2D DP table & traceback bounded to $W \le 120$ tokens with max-step-gap filtering.
  - `intervals.c` — Merge-Sort-backed interval merging and bitmask union coverage.
  - `merge_sort.c` — Generic stable top-down Merge Sort (`st_merge_sort`).
  - `similarity.c` — Unified similarity analysis & 7-stage `cJSON` trace serializer.
- **Infrastructure Layer (`src/`)**:
  - `doc_parser.c` — Secure `fork()+execvp()` Poppler `pdftotext` PDF parser, pure-C `miniz` DOCX ZIP+XML parser, TXT parser, filename sanitization.
  - `repository.c` — Native SQLite3 C API persistence (`papers`, `fingerprints`, `reports`), thread-safe `pthread_mutex_t`, startup index recovery, SSRF-hardened `curl` arXiv importer.
  - `report.c` — Sweep-line multi-source highlight segmentation, report SQLite persistence, terminal report/trace formatter.
  - `http_server.c` — Embedded CivetWeb 1.16 server on port `8080` serving `web/` static UI and all `/api/*` endpoints including RFC 7578 multipart file uploads.
  - `main.c` — Unified CLI + server entry point.

## 5. Security & Integrity Safeguards

- **Zero Shell Injection**: Both `pdftotext` and `curl` are invoked exclusively via POSIX `fork()` + `execvp()` with fixed argument vectors (never `system()` or `popen()`).
- **SSRF Protection**: `st_validate_arxiv_input()` enforces strict arXiv identifier grammar and restricts hosts strictly to `arxiv.org` / `export.arxiv.org` over HTTPS (`curl --proto =https --proto-redir =https`).
- **Safe File Handling**: Extension allowlist (`.pdf`, `.docx`, `.txt`), 25 MB upload cap, filename path-traversal stripping (`st_sanitize_filename`), binary NUL rejection, encrypted/scanned PDF detection.
- **Parameterized SQL**: All SQLite statements use `sqlite3_prepare_v2()` and `sqlite3_bind_*()` placeholders.
