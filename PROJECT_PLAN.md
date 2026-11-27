# ScholarTrace — Project Plan & Progress Tracker

Single source of truth for implementation progress, verified test/benchmark results, pending tasks, and known limitations.

## Phase Progress

- [x] **Phase 1**: Project initialization, document parser (`PyMuPDF`, `python-docx`, TXT), tokenizer, Rabin–Karp rolling hash, monotonic-deque Winnowing, and persistent hash-table inverted index.
- [x] **Phase 2**: Verified anchor passage matching & diagonal extension, interval sorting/merging, explicit Merge Sort ranking, and exact/approximate similarity calculation.
- [x] **Phase 3**: Persistent SQLite reference repository with restart recovery, SSRF-hardened arXiv open-access importer, and complete FastAPI REST API.
- [x] **Phase 4**: Polished React + Vite frontend (Dashboard, Reference Repository, Color-Coded Highlighted Similarity Report with Side-by-Side Passage Inspector & Multi-Source Switcher).
- [x] **Phase 5**: Bounded token-level LCS modified-passage detection, live DSA Algorithm Visualization page (`POST /api/algorithms/trace`), JSON export, and printable report styles.
- [x] **Phase 6**: Seeded 15 real full-text open-access arXiv academic papers (123,702 tokens, 46,371 unique fingerprints), passed all 23 automated tests (22 pytest + 1 Vitest), and executed deterministic synthetic benchmark vs brute-force baseline.
- [x] **Phase 7**: Completed full DSA documentation (`ARCHITECTURE.md`, `DSA_CONCEPTS.md`, `ALGORITHM_COMPLEXITY.md`, `TEST_RESULTS.md`, `VIVA_GUIDE.md`, `README.md`), verified end-to-end backend + frontend startup, and prepared standalone GitHub repository publication.

## Verified Results (Actual Measured Values)

- **Backend Automated Tests (`pytest -v`)**: **22 / 22 PASSED** (1.74s) covering mandatory scenarios 1–19 plus LCS DP, Merge Sort stability, and bibliography/quote exclusions.
- **Frontend Automated Tests (`vitest run`)**: **1 / 1 PASSED** (2.91s) covering mandatory scenario 20 (clickable source attribution + multi-source switcher).
- **Frontend Production Build (`vite build`)**: Built cleanly (`dist/assets/index-*.js`, 3.54s).
- **Deterministic Synthetic Benchmark (`scripts/benchmark.py`)**:
  - Corpus: 40 docs (24,000 tokens), 9,480 unique fingerprints
  - Index build time: **488.16 ms**
  - Detection accuracy: **Precision = 1.0000, Recall = 1.0000, F1 = 1.0000** (TP=20, FP=0, FN=0)
  - Inverted index avg query time: **2.515 ms** (avg 1.67 candidates)
  - Brute-force baseline avg query time: **275.283 ms** (40 docs scanned)
  - Measured speedup: **109.45×** with **12/12 exact-interval agreement**
- **Real Open-Access Reference Corpus (`scripts/seed_corpus.py`)**:
  - **15 / 15 real full-text arXiv PDFs** indexed (`123,702` normalized tokens, `46,371` unique fingerprints, `49,497` postings).
- **Live End-to-End Verification**:
  - FastAPI backend (`http://127.0.0.1:8000`) and Vite frontend (`http://127.0.0.1:5173`) started cleanly; multi-source query accurately matched *Attention Is All You Need* (42.0%) and *BERT* (34.0%) for 76.0% overall similarity without double-counting.

## Known Limitations

- Lexical and structural similarity engine (Rabin–Karp + Winnowing + bounded token-level LCS); does not claim reliable detection of deep semantic paraphrasing using completely different vocabulary.
- Similarity percentages report lexical overlap against the local repository only and are never presented as definitive proof of plagiarism.
- Document highlights render on extracted text using tracked character offsets and page dividers rather than original PDF canvas coordinate overlays.
- Scanned image-only PDFs without an embedded text layer cannot be extracted without OCR and return a clear HTTP 400 error.
- DOCX page boundaries rely on explicit XML page breaks (`w:br w:type="page"`); documents without explicit breaks map to page 1 because dynamic Word pagination is layout-engine dependent.
- External paper imports are strictly limited to `arxiv.org` / `export.arxiv.org` over HTTPS to prevent SSRF.
