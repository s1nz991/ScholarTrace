# ScholarTrace — Core ISO C17 Data Structures & Algorithms

This reference documents every custom data structure and algorithm implemented from scratch in ISO C17 (`include/` and `src/`).

---

## 1. Text Normalization & Page-Aware Tokenization (`src/tokenizer.c`)

- **Problem Solved**: Convert multi-page PDF/DOCX/TXT text into normalized word tokens while preserving exact byte/character offsets (`char_start`, `char_end`) and 1-based page numbers.
- **Data Structures**: Dynamic array `StToken *tokens`, sorted page-span array `StPageSpan *page_spans` queried by $O(\log P)$ binary search, sorted quote-span array `StCharSpan *`.
- **Key Mechanics**:
  - Joins PDF line-break hyphenations (`algo-\nrithm` $\to$ `algorithm`) while keeping original span `[char_start, char_end)` intact.
  - Splits inline hyphens (`interval-merging` $\to$ `interval`, `merging`) so hyphenation differences match identically.
  - Expands UTF-8 typographic ligatures (`ﬀ`, `ﬁ`, `ﬂ`, `ﬃ`, `ﬄ`) directly on UTF-8 byte sequences.
  - Preserves stop words to maintain faithful positional alignment.
  - Marks bibliography and quoted tokens `eligible = false` when optional exclusions are enabled without breaking token indexing.
- **Complexity**: Time $O(C + N \log P)$, Space $O(C + N)$.

---

## 2. Polynomial Rolling Hash — Rabin–Karp (`src/rolling_hash.c`)

- **Problem Solved**: Compute deterministic 61-bit signatures for all word k-grams ($k = 5$) in $O(1)$ per sliding step without depending on randomized hash seeds or compiler-specific 128-bit extensions.
- **Data Structures**: 61-bit Mersenne prime arithmetic over $M = 2^{61} - 1 = 2{,}305{,}843{,}009{,}213{,}693{,}951$ via pure ISO C17 bit-split multiplication `st_mulmod61(a, b)` using $2^{61} \equiv 1 \pmod M$.
- **Rolling Update Formula** (base $B = 1{,}000{,}003$, $\text{high\_pow} = B^{k-1} \bmod M$):
  $$H_{i+1} = \left((H_i - h(w_i)\cdot\text{high\_pow})\cdot B + h(w_{i+k})\right) \bmod M$$
- **Collision Verification**: `st_verify_kgram_match()` compares all $k$ normalized token strings explicitly before any hash match is accepted.
- **Complexity**: $O(k)$ initialization + $O(1)$ per sliding k-gram ($O(N)$ total); Space $O(N)$.

---

## 3. Winnowing Algorithm — Custom Circular Monotonic Deque (`src/winnowing.c`)

- **Problem Solved**: Reduce stored fingerprints by $\approx 2.5\times$ while guaranteeing that every exact match of length $\ge k + w - 1 = 8$ words produces at least one identical fingerprint (Schleimer, Wilkerson, & Aiken, 2003).
- **Custom C Data Structure**: `StIndexDeque` — fixed-capacity circular buffer (`buf`, `capacity`, `head`, `size`) with $O(1)$ `deque_push_back`, `deque_pop_back`, `deque_pop_front`, `deque_front`, `deque_back`.
- **Invariant & Tie-Breaking**: Stores indices with strictly increasing hash values. Popping from the back while `kgrams[back].hash_value >= cur_hash` guarantees **rightmost-minimum tie-breaking** whenever equal minimum hashes occur in a window. Consecutive windows choosing the same token position are deduplicated via `last_selected_pos`.
- **Complexity**: Strictly $O(N)$ time (each index enters and exits the deque at most once), $O(w)$ deque space + $O(N/w)$ fingerprints.

---

## 4. Custom Hash-Table Inverted Index (`src/inverted_index.c`)

- **Problem Solved**: Retrieve only candidate reference documents sharing fingerprints with a submission, eliminating $\Omega(D \cdot N \cdot L)$ brute-force pairwise scans.
- **Custom C Data Structures**:
  - Separate-chaining hash table `StBucketEntry **buckets` (power-of-two size, SplitMix64 finalizer, dynamic $2\times$ rehash at load factor $0.75$) mapping `uint64_t hash_value -> StPosting[] (doc_id, position)`.
  - Reverse document registry `StDocEntry *docs` storing each document's unique fingerprint hashes so `st_index_remove_document()` deletes a document in $O(F_{\text{doc}} \cdot \bar{p})$ without scanning the entire hash table.
  - Open-addressed local counter map `StLocalFpCounter` capping repeated fingerprints per document/query (`ST_MAX_POSTINGS_PER_DOC_FP = 25`), plus total posting cap (`1000`) and corpus DF filter (`> 85%` when $D \ge 10$).
- **Complexity**: $O(F_{\text{doc}})$ average insert, $O(1)$ average lookup + posting scan, $O(F_q + A)$ candidate retrieval.

---

## 5. Verified Passage Matching & Diagonal Extension (`src/passage_matcher.c`)

- **Problem Solved**: Reject hash collisions, group verified anchors along compatible offset diagonals $d = q - s$, extend bidirectionally to maximal exact spans ($\ge 8$ words), and deduplicate overlapping spans within each source paper.
- **Algorithm**: Deduplicate anchors via `st_merge_sort`, validate with `st_verify_kgram_match`, re-sort by `(q - s, q)`, track `current_diag_end` so already-covered anchors on the same diagonal are skipped in $O(1)$, extend left and right while eligible tokens match, and remove subsumed spans.
- **Complexity**: $O(A \log A + A \cdot k + T_{\text{ext}})$.

---

## 6. Bounded Token-Level LCS Dynamic Programming (`src/lcs.c`)

- **Problem Solved**: Identify lightly modified candidate passages (small insertions, deletions, minor substitutions) near verified anchors without quadratic full-paper runtime.
- **Algorithm**: Clusters monotonically consistent verified anchors into bounded windows ($\le 120$ tokens, max 20 windows/source), fills an explicit flat 2D `uint32_t dp[(len_a+1)*(len_b+1)]` table, traces back exact aligned index pairs `(q_i, s_j)`, splits across gaps $> 6$ tokens (`LCS_MAX_STEP_GAP`), and accepts only dense modified subregions ($\ge 8$ aligned words, alignment ratio $\ge 55\%$, $\ge 3$ newly aligned tokens).
- **Complexity**: Strictly bounded $O(W^2)$ per window ($\le 14{,}400$ DP cells).
- **Limitations**: Token-level lexical alignment only; does not claim deep semantic paraphrase detection.

---

## 7. Interval Merging & Union Coverage (`src/intervals.c`)

- **Problem Solved**: Prevent overlapping matches (from repeated phrases or multiple reference papers) from double-counting query tokens or exceeding 100%.
- **Algorithm**: Sorts `[start, end)` intervals with `st_merge_sort`, merges overlapping/contiguous spans in $O(M)$, and applies a query-length byte coverage mask (`0=uncovered`, `1=exact`, `2=additional aligned LCS`) so approximate matching counts **only** aligned query tokens not already covered by exact matches.
- **Complexity**: $O(M \log M + N)$ time, $O(M + N)$ space.

---

## 8. Explicit Stable Top-Down Merge Sort (`src/merge_sort.c`)

- **Problem Solved**: Generic $O(n \log n)$ worst-case stable sorting used across source ranking (`total_matched desc, exact_matched desc, doc_id asc`), interval merging, anchor diagonal grouping, and highlight sweep-line boundaries.
- **Complexity**: $O(n \log n)$ best/average/worst-case time, $O(n)$ auxiliary buffer space.
