# ScholarTrace — Core Data Structures & Algorithms Reference

This document details every mandatory DSA module implemented independently in `backend/app/algorithms/`, including the problem solved, underlying data structures, pseudocode, actual source locations, worked dry runs, complexity bounds, design rationale, and limitations.

---

## 1. Text Normalization & Page-Aware Tokenization

- **Implementation**: `backend/app/algorithms/tokenizer.py` (`tokenize_pages`, `normalize_word`, `Token`, `TokenizedDocument`)
- **Problem Solved**: Transform raw multi-page extracted academic prose (PDF/DOCX/TXT) into a deterministic sequence of normalized word tokens while preserving exact character offsets (`char_start`, `char_end`) and 1-based page numbers for highlighting and side-by-side attribution.
- **Data Structures**: Contiguous array (`list[Token]`), sorted page-span array (`list[(page, start, end)]`) queried via binary search (`O(log P)`), sorted quote-span array for optional exclusions.
- **Pseudocode**:
```text
function TOKENIZE_PAGES(pages, doc_id, exclude_bib, exclude_quotes):
    (full_text, page_spans) <- CONCATENATE_WITH_OFFSETS(pages)
    bib_offset <- FIND_BIBLIOGRAPHY_HEADING(full_text) if exclude_bib else None
    quote_spans <- FIND_QUOTED_SPANS(full_text) if exclude_quotes else []
    tokens <- []
    for each regex match m in TOKEN_PATTERN.finditer(full_text):
        norm <- NORMALIZE_WORD(m.text)  // join line-break hyphens, expand ligatures, lowercase, alnum
        if norm is empty: continue
        page <- BINARY_SEARCH_PAGE(m.start, page_spans)
        eligible <- not (bib_offset and m.start >= bib_offset) and not IN_SPANS(m.start, quote_spans)
        tokens.append(Token(norm, m.text, len(tokens), m.start, m.end, page, doc_id, eligible))
    return TokenizedDocument(doc_id, full_text, page_spans, tokens)
```
- **Dry Run**: Input `"EFFICIENT algo-\nrithmic workﬂows"` ->
  - Token 0: `normalized="efficient"`, `original="EFFICIENT"`, `chars=[0,9)`, `page=1`
  - Token 1: `normalized="algorithmic"`, `original="algo-\nrithmic"`, `chars=[10,24)`, `page=1`
  - Token 2: `normalized="workflows"`, `original="workﬂows"`, `chars=[25,34)`, `page=1`
- **Complexity**: Time `O(C + n log P)` where `C` is character length, `n` tokens, `P` pages; Space `O(C + n)`.
- **Why Chosen**: Preserves stop words so passage spans and k-gram alignments are never distorted; repairs PDF line-break hyphenations without breaking highlight offsets; avoids cross-boundary synthetic k-grams when quote/bibliography exclusions are enabled.
- **Limitations**: Does not perform lemmatization/stemming (e.g., `"compute"` vs `"computing"` differ as exact tokens, though bounded LCS can still align surrounding tokens).

---

## 2. Polynomial Rolling Hash (Rabin–Karp)

- **Implementation**: `backend/app/algorithms/rolling_hash.py` (`deterministic_word_hash`, `compute_rolling_hashes`, `compute_kgram_hash_direct`, `verify_kgram_match`)
- **Problem Solved**: Assign every contiguous `k`-word shingle (default `k = 5`) a deterministic 61-bit fingerprint in `O(1)` arithmetic time per sliding step, independent of Python's per-process randomized `hash()`.
- **Data Structures**: Integer modular accumulator over Mersenne prime `M = 2^61 - 1` (`2305843009213693951`), precomputed `high_pow = B^(k-1) mod M` with `B = 1,000,003`.
- **Pseudocode**:
```text
function COMPUTE_ROLLING_HASHES(tokens, k, B, M):
    high_pow <- (B^(k-1)) mod M
    for each maximal contiguous eligible run R in tokens:
        if |R| < k: continue
        wh[i] <- DETERMINISTIC_WORD_HASH(R[i].normalized) for i in 0..|R|-1
        H <- 0
        for j in 0..k-1:
            H <- (H * B + wh[j]) mod M
        emit (R[0].index, H)
        for offset in 1..|R|-k:
            H <- ((H - wh[offset - 1] * high_pow) * B + wh[offset + k - 1]) mod M
            emit (R[offset].index, H)
```
- **Dry Run** (`k = 3`, simplified `B = 10`, `M = 97`, word hashes `[2, 5, 3, 7]`):
  - `high_pow = 10^2 mod 97 = 3`
  - Initial `H_0 = (2*100 + 5*10 + 3) mod 97 = 253 mod 97 = 59`
  - Rolling `H_1 = ((59 - 2*3) * 10 + 7) mod 97 = (53*10 + 7) mod 97 = 537 mod 97 = 52`
  - Direct check: `(5*100 + 3*10 + 7) mod 97 = 537 mod 97 = 52` (exact match in O(1)!).
- **Complexity**: Time `O(C_words + n)` total (`O(1)` per sliding window after `O(k)` initialization); Space `O(n)`.
- **Why Chosen**: Eliminates `O(k)` per-window hashing overhead, guarantees cross-session deterministic persistence in SQLite signed 64-bit integers, and pairs with explicit `verify_kgram_match()` to reject hash collisions.
- **Limitations**: Modulo hashing has non-zero theoretical collision probability (`~1 / 2^61`), which is why explicit token verification is mandatory before accepting any match.

---

## 3. Winnowing Algorithm (Monotonic Deque)

- **Implementation**: `backend/app/algorithms/winnowing.py` (`winnow`, `winnow_with_trace`, `Fingerprint`)
- **Problem Solved**: Compress the stream of `n - k + 1` k-gram hashes into a compact subset of fingerprints while preserving Schleimer et al.'s (2003) guarantee: any exact match of length `>= k + w - 1` (default `5 + 4 - 1 = 8` words) is guaranteed to share at least one selected fingerprint.
- **Data Structures**: Double-ended queue (`collections.deque`) maintaining indices in strictly increasing order of hash values.
- **Pseudocode**:
```text
function WINNOW(kgrams, w):
    dq <- empty deque
    last_selected_pos <- None
    fingerprints <- []
    for i in 0..len(kgrams)-1:
        while dq not empty and kgrams[dq.back].hash >= kgrams[i].hash:
            dq.pop_back()          // >= guarantees RIGHTMOST minimum on ties
        dq.push_back(i)
        if dq.front < i - w + 1:
            dq.pop_front()
        if i >= w - 1:
            best <- kgrams[dq.front]
            if best.position != last_selected_pos:
                fingerprints.append(Fingerprint(best.hash, best.position))
                last_selected_pos <- best.position
    return fingerprints
```
- **Dry Run** (`hashes = [5, 2, 2, 7, 1]`, `w = 3`):
  - `i=0 (5)`: `dq=[0]`
  - `i=1 (2)`: pop `0`, `dq=[1]`
  - `i=2 (2)`: `2 >= 2` -> pop `1`, `dq=[2]`. Window `[0..2]` min = pos `2` (rightmost `2`) -> **Emit (2, pos=2)**.
  - `i=3 (7)`: `dq=[2, 3]`. Window `[1..3]` min = pos `2` -> already emitted -> **Skip**.
  - `i=4 (1)`: pop `3`, pop `2`, `dq=[4]`. Window `[2..4]` min = pos `4` -> **Emit (1, pos=4)**.
- **Complexity**: Time `O(n)` strictly (each index is pushed once and popped at most once); Space `O(w)` auxiliary deque + `O(n / w)` output fingerprints (expected density `2 / (w + 1)` = 40% for `w = 4`).
- **Why Chosen**: Achieves ~2.5× index compression over storing every k-gram without sacrificing guaranteed detection of passages `>= k + w - 1` words.
- **Limitations**: Matches shorter than `k + w - 1` tokens are not guaranteed to produce a shared fingerprint (only detected probabilistically if a minimum happens to align).

---

## 4. Hash-Table Fingerprint Inverted Index

- **Implementation**: `backend/app/algorithms/inverted_index.py` (`FingerprintInvertedIndex`, `Posting`, `AnchorMatch`)
- **Problem Solved**: Retrieve only the candidate reference papers and exact token positions sharing at least one fingerprint with the submitted document, avoiding brute-force pairwise comparison against every paper in the repository.
- **Data Structures**:
  - Primary hash table: `dict[int, list[Posting]]` mapping `fingerprint_hash -> [(doc_id, token_position)]`.
  - Reverse hash table: `dict[str, set[int]]` mapping `doc_id -> set of fingerprint_hashes` for fast document removal.
  - SQLite `fingerprints` table with B-tree indexes on `fingerprint_hash` and `doc_id`.
- **Frequency Filtering & Recall Trade-Off**:
  - Per-document cap (`max_postings_per_doc_fp = 25`): prevents pathological repetitive text (e.g., `"the the the..."` or repeated table headers) from causing quadratic anchor explosion.
  - Corpus-wide document-frequency filter (`max_doc_freq_ratio = 0.85`, enabled only when corpus size `>= 10` docs) and total-posting cap (`1000`): suppresses ubiquitous boilerplate (e.g., arXiv license stamps).
  - **Trade-off**: Slightly reduces recall on boilerplate phrases shared by >85% of all papers in a large corpus in exchange for bounded worst-case retrieval time. Small corpora (<10 papers) bypass DF filtering completely.
- **Complexity**:
  - Insertion: `O(F_doc)` average time.
  - Lookup per query fingerprint: `O(1)` hash access + `O(|postings|)` iteration.
  - Removal: `O(F_doc * avg_posting_len)` without scanning unrelated keys.
  - Space: `O(total_postings)`.

---

## 5. Verified Passage Matching & Bidirectional Extension

- **Implementation**: `backend/app/algorithms/passage_matcher.py` (`match_exact_passages_for_source`, `MatchedPassage`)
- **Problem Solved**: Convert raw candidate fingerprint anchors into maximal, collision-free, deduplicated exact matching passages of length `>= min_passage_length` (default 8 words).
- **Data Structures**: Diagonal-grouped anchor list sorted by `(d = query_pos - source_pos, query_pos)` via Merge Sort; hash map `diagonal_last_end[d]` tracking the furthest extended query index on each diagonal.
- **Pseudocode**:
```text
function MATCH_EXACT_PASSAGES(query_tokens, source_tokens, anchors, k, min_len):
    verified <- [a for a in dedup(anchors) if VERIFY_KGRAM_MATCH(q, a.q, s, a.s, k)]
    sort verified by (a.q - a.s, a.q) using MERGE_SORT
    diag_end <- {}
    spans <- []
    for a in verified:
        d <- a.q - a.s
        if d in diag_end and a.q < diag_end[d]: continue   // already extended
        ql, sl <- a.q, a.s
        qr, sr <- a.q + k, a.s + k
        while ql > 0 and sl > 0 and eligible and q[ql-1] == s[sl-1]: ql--, sl--
        while qr < |q| and sr < |s| and eligible and q[qr] == s[sr]: qr++, sr++
        diag_end[d] <- qr
        if qr - ql >= min_len: spans.append((ql, qr, sl, sr))
    return DEDUPLICATE_WITHIN_SOURCE(spans)
```
- **Complexity**: `O(A log A + T_extended)` where `A` is candidate anchors for that source and `T_extended` is total extended tokens (each token on a diagonal is visited at most once).
- **Limitations**: Stops extension at the first mismatching token (a single edited word splits an exact match — handled by the bounded LCS module below).

---

## 6. Bounded Token-Level Longest Common Subsequence (Dynamic Programming)

- **Implementation**: `backend/app/algorithms/lcs.py` (`compute_token_lcs`, `find_modified_passages_for_source`)
- **Problem Solved**: Detect lightly modified passages (small insertions, deletions, or minor word substitutions) around verified fingerprint anchors without incurring `O(N * M)` quadratic cost over full academic papers.
- **Data Structures**: Explicit `(m + 1) x (n + 1)` 2D integer DP table + traceback list, restricted to anchor-clustered windows bounded by `W = 120` tokens and at most `20` windows per candidate source.
- **Recurrence**:
  - `dp[i][j] = 0` if `i == 0` or `j == 0`
  - `dp[i][j] = dp[i-1][j-1] + 1` if `A[i-1] == B[j-1]`
  - `dp[i][j] = max(dp[i-1][j], dp[i][j-1])` otherwise
- **Dense Alignment Acceptance Rule**: Traceback produces exact aligned index pairs `(q_i, s_j)`. A dense subregion is accepted as `potential_modified` only when `aligned_tokens >= min_passage_length` (8), alignment density `aligned / max(q_span, s_span) >= 0.55`, it is not purely exact, and it contributes at least 3 newly aligned tokens not already covered by an exact match. Only the aligned query token indices count toward approximate similarity.
- **Complexity**: Strictly bounded at `O(W^2)` per window (`<= 14,400` DP cells per window, sub-millisecond).
- **Limitations**: Token-level LCS is lexical, not semantic. Heavy conceptual paraphrasing using completely different synonyms will not produce verified anchors or high token-level LCS alignment.

---

## 7. Interval Sorting & Merging

- **Implementation**: `backend/app/algorithms/intervals.py` (`merge_intervals`, `compute_exact_and_additional_approx_coverage`)
- **Problem Solved**: Prevent overlapping matches (from repeated phrases or multiple reference papers containing the same text) from inflating the global similarity score above true coverage or above 100%.
- **Data Structures**: Array of half-open intervals `TokenInterval(start, end)` sorted via explicit Merge Sort, swept linearly into disjoint merged intervals.
- **Dry Run**: Input `[10, 25), [0, 12), [20, 30), [40, 50)` ->
  - Sorted: `[0, 12), [10, 25), [20, 30), [40, 50)`
  - Merged: `[0, 30), [40, 50)` -> unique tokens = `(30 - 0) + (50 - 40) = 40`.
- **Complexity**: Time `O(m log m)` for `m` intervals; Space `O(m)`.

---

## 8. Explicit Merge Sort for Source Ranking

- **Implementation**: `backend/app/algorithms/merge_sort.py` (`merge_sort`)
- **Problem Solved**: Rank matching reference papers deterministically by `(-total_matched_tokens, -exact_matched_tokens, doc_id)` and sort intervals/anchors stably.
- **Data Structures**: Divide-and-conquer recursive sublists merged with `<=` (ascending) / `>=` (descending) comparisons to guarantee stability.
- **Complexity**: Worst-, average-, and best-case Time `O(n log n)`; Space `O(n)`.
- **Why Chosen**: Guarantees deterministic worst-case `O(n log n)` performance (unlike naive Quicksort's `O(n^2)` worst case) and stability for deterministic tie-breaking on `doc_id`.

---

## 9. Original Contributions vs Referenced Research & Libraries

| Component | Origin | Notes |
|---|---|---|
| Core DSA Pipeline (`backend/app/algorithms/*.py`) | **Original implementation** | Written from scratch in Python for natural-language academic documents. |
| Winnowing & Rabin–Karp concepts | **Algorithmic research references** | Rabin & Karp (1987); Schleimer, Wilkerson, & Aiken (SIGMOD 2003). |
| Architecture & side-by-side report inspiration | **Conceptual reference** | Inspired by [JPlag](https://github.com/jplag/JPlag); zero upstream code reused. |
| PDF / DOCX extraction | **Third-party libraries** | PyMuPDF (`pymupdf`) and `python-docx`. |
| Web & storage infrastructure | **Third-party frameworks** | FastAPI, SQLite, React, Vite, Lucide icons. |
