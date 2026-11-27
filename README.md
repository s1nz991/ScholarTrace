# ScholarTrace — Academic Paper Similarity Detection System

**ScholarTrace** is a full-stack academic paper similarity detection web application engineered as a university **Data Structures and Algorithms (DSA)** semester project. Users upload PDF, DOCX, or TXT manuscripts (or paste academic prose) to compare submissions against a persistent local repository of full-text academic papers and inspect color-coded highlights, ranked source attributions, side-by-side passages, and live intermediate DSA pipeline states.

> **Academic Integrity Notice**: Similarity percentages measure lexical overlap against papers indexed in the local ScholarTrace repository. Textual overlap can include properly cited definitions, standard methodology phrasing, or quotations, and **must not** be treated as definitive evidence of plagiarism.

---

## Algorithmic Reference & Independence Acknowledgement

ScholarTrace uses **[JPlag](https://github.com/jplag/JPlag)** as a conceptual and architectural reference for token-based similarity detection, anchor matching, and side-by-side comparison reports. Whereas JPlag targets programming source code, ScholarTrace is an **independent, from-scratch implementation** tailored for natural-language academic research papers. It is not a fork of JPlag, does not share JPlag's Git history, and reuses zero upstream JPlag code.

Other foundational algorithmic references:
- M. O. Rabin & R. M. Karp (1987), *Efficient randomized pattern-matching algorithms* (polynomial rolling hash).
- S. Schleimer, D. S. Wilkerson, & A. Aiken (SIGMOD 2003), *Winnowing: Local Algorithms for Document Fingerprinting*.

---

## Core DSA Implementations (`backend/app/algorithms/`)

| Module | Algorithm / Data Structure | Complexity |
|---|---|---|
| `tokenizer.py` | Page-aware normalizer & tokenizer (preserves char offsets, pages, stop words; joins line-break hyphens; optional quote/bibliography exclusions) | $O(C + N \log P)$ |
| `rolling_hash.py` | Deterministic 61-bit Rabin–Karp polynomial rolling hash over word k-grams (`k = 5`, $M = 2^{61}-1$) + explicit collision verification | $O(1)$ per rolling step |
| `winnowing.py` | Sliding-window minimum fingerprint selection using a **monotonic deque** (`w = 4`, rightmost-minimum tie-breaking, deduplicated) | $O(N)$ strictly |
| `inverted_index.py` | Persistent hash-table inverted index (`fingerprint -> [(doc_id, token_pos)]`) with reverse doc map & frequency caps | $O(F_q + A)$ lookup |
| `passage_matcher.py` | Verified anchor validation, diagonal grouping `(q - s)`, bidirectional exact extension (`min_passage_length = 8`), deduplication | $O(A \log A + T_{\text{ext}})$ |
| `lcs.py` | Bounded token-level **Longest Common Subsequence** DP + traceback (`W <= 120` tokens) for lightly modified candidate passages | $O(W^2)$ per window |
| `intervals.py` | Interval sorting & merging over query token offsets (union coverage — zero double-counting) | $O(M \log M)$ |
| `merge_sort.py` | Explicit top-down stable **Merge Sort** for source ranking with deterministic `doc_id` tie-breaking | $O(K \log K)$ worst-case |
| `similarity.py` | Unified scoring (`unique_matched_eligible / total_eligible × 100`) & live step-by-step algorithm tracing | End-to-end pipeline |

---

## Key Features

- **Multi-Format Document Ingestion**: PDF (PyMuPDF with page-number tracking and encrypted/scanned PDF detection), DOCX (`python-docx`), TXT, and pasted text.
- **Persistent Academic Paper Repository**: SQLite-backed storage with startup inverted-index recovery, multi-file upload, search, deletion, and SSRF-protected open-access full-text **arXiv** paper import.
- **Interactive Similarity Report**:
  - Overall similarity %, separate Exact vs Additional Modified (LCS) metrics, active exclusion banners.
  - Color-coded highlights on extracted text with page dividers.
  - Click any highlighted passage for **side-by-side comparison** with actual reference text, page numbers, authors, year, DOI, and source URL — including a **multi-source switcher** when multiple papers match the same passage.
  - Filters by match type and source, plus **Download JSON** and **Print / Save PDF**.
- **Live DSA Algorithm Visualization (`/visualizer`)**: Runs `POST /api/algorithms/trace` on real input text and displays actual outputs for Tokenization, k-grams, Rolling Hashes, Winnowing Monotonic Deque steps, Inverted Index lookups, Passage Extension, Interval Merging, and Similarity Computation.

---

## Project Structure

```text
ScholarTrace/
  backend/
    app/
      main.py
      database.py
      api/routes.py
      algorithms/        # 9 pure-Python DSA modules
      services/          # document_parser, paper_importer, paper_repository, report_service
      models/schemas.py
    tests/               # 22 pytest unit & integration tests
    requirements.txt
  frontend/
    src/
      App.jsx
      components/        # HighlightPalette, PassageInspector
      pages/             # DashboardPage, RepositoryPage, ReportPage, VisualizerPage
      services/api.js
      test/              # Vitest + React Testing Library source attribution test
    package.json
  data/
    fixtures/            # Clearly labeled synthetic demo submission
    metadata/            # Seeded corpus manifest & benchmark JSON
  docs/
    ARCHITECTURE.md
    DSA_CONCEPTS.md
    ALGORITHM_COMPLEXITY.md
    TEST_RESULTS.md
    VIVA_GUIDE.md
  scripts/
    seed_corpus.py       # Downloads & indexes 15 real full-text open-access arXiv papers
    benchmark.py         # Deterministic benchmark + inverted-index vs brute-force baseline
  PROJECT_PLAN.md
  README.md
```

---

## Local Setup & Startup Instructions

### Prerequisites
- Python **3.11+**
- Node.js **18+** and `npm`

### 1. Backend Setup
```bash
cd backend
python3 -m venv .venv
source .venv/bin/activate
pip install -r requirements.txt
```

### 2. Seed Open-Access Reference Corpus (Optional, Recommended)
Downloads and indexes 15 real full-text open-access papers from arXiv into `data/scholartrace.db`:
```bash
python scripts/seed_corpus.py
```

### 3. Start Backend API (`http://127.0.0.1:8000`)
```bash
cd backend
.venv/bin/python -m uvicorn app.main:app --host 127.0.0.1 --port 8000 --reload
```
API docs are available at `http://127.0.0.1:8000/docs`.

### 4. Start Frontend App (`http://127.0.0.1:5173`)
```bash
cd frontend
npm install
npm run dev
```
Open **`http://127.0.0.1:5173`** in your browser.

---

## Running Tests & Benchmarks

```bash
# Backend unit & integration tests (22 tests covering mandatory cases 1–19)
cd backend && .venv/bin/python -m pytest -v

# Frontend source attribution & multi-source UI test (Test #20)
cd frontend && npm test

# Deterministic synthetic benchmark (Precision/Recall/F1 + Index vs Brute-Force speedup)
backend/.venv/bin/python scripts/benchmark.py
```

---

## Documentation

- [Architecture Overview](docs/ARCHITECTURE.md)
- [Core DSA Concepts & Pseudocode](docs/DSA_CONCEPTS.md)
- [Time & Space Complexity Analysis](docs/ALGORITHM_COMPLEXITY.md)
- [Verified Test & Benchmark Results](docs/TEST_RESULTS.md)
- [DSA Viva Examination Guide (22 Q&A)](docs/VIVA_GUIDE.md)
- [Project Plan & Status](PROJECT_PLAN.md)
