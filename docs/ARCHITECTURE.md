# ScholarTrace — System Architecture

## 1. Architectural Philosophy & Independence

ScholarTrace is an independently engineered academic paper similarity detection system designed for natural-language scientific manuscripts (PDF, DOCX, TXT, and pasted academic prose).

It draws architectural and algorithmic inspiration from **[JPlag](https://github.com/jplag/JPlag)** — specifically token-based normalization, anchor-based match detection, non-overlapping coverage accounting, and side-by-side passage attribution — while being implemented completely from scratch for natural-language academic documents with zero upstream JPlag code, git history, or dependencies.

## 2. High-Level System Architecture

```mermaid
flowchart TB
    UI["React + Vite Frontend (Dashboard, Repository, Similarity Report, DSA Visualizer)"]
    API["FastAPI REST Layer (/api/*)"]
    PARSER["Document Parser (PyMuPDF PDF, python-docx DOCX, TXT)"]
    IMPORTER["Open-Access Importer (arXiv Atom API + Full-Text PDF, SSRF Allowlist)"]
    REPO["Paper Repository Service (Thread-Safe Memory Cache + SQLite Sync)"]
    DSA["Core DSA Engine (backend/app/algorithms/)"]
    DB[("SQLite Database (papers, fingerprints, reports)")]

    UI -->|HTTP / JSON / Multipart| API
    API --> PARSER
    API --> IMPORTER
    API --> REPO
    API --> DSA
    IMPORTER --> PARSER
    REPO --> DSA
    REPO --> DB
```

## 3. Core DSA Detection Pipeline

```mermaid
flowchart LR
    T["1. Tokenizer\n(offsets + pages)"] --> RH["2. Rabin-Karp\nRolling Hash (k=5)"]
    RH --> W["3. Winnowing\nMonotonic Deque (w=4)"]
    W --> IDX["4. Inverted Index\nHash Table Lookup"]
    IDX --> PM["5. Anchor Verification\n& Exact Extension (>=8)"]
    PM --> LCS["6. Bounded Token LCS\n(Modified Windows <=120)"]
    PM --> IM["7. Interval Merging\n(No Double Counting)"]
    LCS --> IM
    IM --> MS["8. Merge Sort Ranking\n(Deterministic Tie-Break)"]
    MS --> REP["9. Report & Multi-Source\nHighlight Segmentation"]
```

## 4. Layer Separation

- **`backend/app/algorithms/`**: Pure Python DSA implementations decoupled from FastAPI, SQLite, and file I/O:
  - `tokenizer.py`, `rolling_hash.py`, `winnowing.py`, `inverted_index.py`, `passage_matcher.py`, `lcs.py`, `intervals.py`, `merge_sort.py`, `similarity.py`.
- **`backend/app/services/`**: Application infrastructure:
  - `document_parser.py` (validation, safe filename sanitization, PDF/DOCX/TXT extraction, encrypted/scanned PDF detection).
  - `paper_importer.py` (SSRF-hardened arXiv open-access metadata + full-text PDF downloader).
  - `paper_repository.py` (persistent SQLite repository synchronized with in-memory `FingerprintInvertedIndex`, supporting startup recovery).
  - `report_service.py` (sweep-line multi-source highlight segmentation, report persistence, JSON export).
- **`backend/app/api/routes.py` & `backend/app/main.py`**: REST API surface and lifecycle initialization.
- **`frontend/src/`**: Responsive React + Vite client featuring Dashboard, Reference Repository, Side-by-Side Similarity Report, and live DSA Algorithm Visualizer.

## 5. Persistence & Restart Recovery

SQLite stores three normalized tables (`papers`, `fingerprints`, `reports`) with `PRAGMA foreign_keys = ON` and `WAL` journaling:
- On document upload/import, fingerprints are inserted atomically into both SQLite (`fingerprints` table indexed by `fingerprint_hash` and `doc_id`) and the in-memory `FingerprintInvertedIndex`.
- On application startup, `PaperRepository.initialize()` reloads all indexed papers and reconstructs the in-memory inverted index directly from SQLite (`index.load_from_sqlite()`).
- Deleting a paper cascades deletion of all SQLite fingerprint postings and immediately purges the corresponding hash-table entries in memory.

## 6. Security & Integrity Safeguards

- **Upload Validation**: Strict `.pdf`, `.docx`, `.txt` allowlist; 25 MB size limit; sanitized UUID-prefixed filenames preventing path traversal.
- **SSRF Protection**: External paper imports validate arXiv identifier syntax via regex, restrict hosts strictly to `arxiv.org` and `export.arxiv.org`, require HTTPS, follow redirects only within the allowlist, and verify resolved IP addresses are public (rejecting loopback, private, and link-local ranges).
- **Graceful Document Errors**: Encrypted PDFs, scanned image-only PDFs without embedded text, empty documents, and corrupted files return clear HTTP 400/422 errors rather than fabricated results.
- **Academic Integrity Framing**: Every similarity report states explicitly that similarity measures lexical overlap against indexed local papers and is not definitive evidence of plagiarism.
