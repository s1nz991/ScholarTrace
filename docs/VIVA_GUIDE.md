# ScholarTrace — DSA Viva Examination Guide (22 Q&A)

Prepared for the Data Structures and Algorithms semester evaluation and live lab demonstration.

---

### Q1. How is ScholarTrace related to JPlag, and what makes it an independent system?
**Answer:** JPlag is an open-source plagiarism detector built primarily for programming source code (parsing AST/language tokens and running Greedy String Tiling). ScholarTrace uses JPlag purely as a conceptual reference for token-based similarity detection and side-by-side reporting, but is implemented completely from scratch in Python and React for **natural-language academic papers** (PDF/DOCX/TXT) with its own independent Git history, tokenizer, Rabin–Karp rolling hash, monotonic-deque Winnowing, SQLite-backed inverted index, diagonal anchor extension, bounded LCS, interval merging, and Merge Sort ranking.

---

### Q2. Why do we preserve stop words during tokenization instead of removing them like a search engine?
**Answer:** Removing stop words ("the", "of", "in", "is") collapses token positions and creates artificial adjacencies that never existed in the original prose. That distorts k-gram boundaries, produces misleading character highlight offsets, and can cause unrelated sentences to match falsely. Preserving stop words keeps exact positional correspondence (`char_start`, `char_end`, `page`) intact.

---

### Q3. How does your tokenizer handle PDF hyphenated line breaks versus inline compound hyphens?
**Answer:** In `tokenizer.py`, line-break hyphenations such as `algo-\nrithm` are matched as a single regex token and joined into `algorithm` while retaining the full span `[char_start, char_end)` in the original text for highlighting. Inline hyphens like `self-attention` split into separate tokens (`self`, `attention`) so `self-attention` and `self attention` normalize identically.

---

### Q4. Why must we NOT use Python's built-in `hash()` for document fingerprints?
**Answer:** Since Python 3.3, `PYTHONHASHSEED` randomizes `hash()` across every process restart for security against hash-flooding attacks. Fingerprints stored in SQLite during one run would not match fingerprints computed after a server restart. Our `deterministic_word_hash()` and polynomial rolling hash produce identical 61-bit integers across runs, machines, and restarts.

---

### Q5. Explain the mathematical formula behind O(1) Rabin–Karp rolling hash updates.
**Answer:** For k-gram $(w_0, w_1, \dots, w_{k-1})$ with word hashes $h_i$, base $B = 1{,}000{,}003$, and Mersenne prime modulus $M = 2^{61} - 1$:
$$H_0 = \left(\sum_{j=0}^{k-1} h_j B^{k-1-j}\right) \bmod M$$
Precomputing $\text{high\_pow} = B^{k-1} \bmod M$, shifting the window one token right takes constant $O(1)$ operations:
$$H_{i+1} = \left((H_i - h_i \cdot \text{high\_pow}) \cdot B + h_{i+k}\right) \bmod M$$

---

### Q6. Why did you choose $M = 2^{61} - 1$ as the rolling hash modulus?
**Answer:** $2^{61} - 1$ (`2305843009213693951`) is a Mersenne prime. Being prime improves hash uniformity, being 61 bits makes accidental collisions astronomically rare ($\sim 2^{-61}$ per pair), and being $< 2^{63} - 1$ guarantees it fits cleanly inside SQLite's signed 64-bit `INTEGER` column without overflow.

---

### Q7. Can two different k-grams still produce the same rolling hash? How does ScholarTrace handle collisions?
**Answer:** Yes — by the Pigeonhole Principle, any fixed-width hash can collide. ScholarTrace treats matching fingerprints strictly as *candidate anchors*. Before extending any anchor, `verify_kgram_match()` compares all $k$ normalized tokens explicitly. Any mismatch increments `rejected_collisions` and is discarded. This is directly verified by automated Test #11.

---

### Q8. What is the guarantee theorem of the Winnowing algorithm?
**Answer:** Schleimer, Wilkerson, and Aiken (2003) proved that for k-gram size $k$ and window size $w$, every exact matching substring of length at least $t = k + w - 1$ tokens is **guaranteed** to contain at least one full window of $w$ identical k-grams, and therefore must select at least one identical fingerprint in both documents. With our defaults $k = 5, w = 4$, any exact copy of length $\ge 8$ words is guaranteed to be detected.

---

### Q9. How does a monotonic deque achieve O(n) time for Winnowing?
**Answer:** Naive sliding-window minimum takes $O(n \cdot w)$ time. Our monotonic deque stores candidate indices with strictly increasing hash values from front to back. When processing index $i$: (1) pop indices from the back whose hash is $\ge \text{hash}[i]$, (2) push $i$ to the back, (3) pop from the front if the front index fell outside $[i - w + 1, i]$. Each of the $n$ indices is pushed once and popped at most once, giving $O(2n) = O(n)$ total time.

---

### Q10. How do you handle ties when two hashes in a Winnowing window share the same minimum value?
**Answer:** We pop from the back while `hash[dq[-1]] >= current_hash` (using `>=`, not `>`). When an equal minimum arrives on the right, the older leftmost copy is evicted and the newer rightmost index survives. Thus `dq[0]` always holds the **rightmost minimum**, matching the standard Winnowing specification. We also deduplicate consecutive windows selecting the same position via `last_selected_pos`.

---

### Q11. What is the expected fingerprint density of Winnowing with $w = 4$?
**Answer:** Under uniform random hashes, the expected density is $d = \frac{2}{w + 1}$. For $w = 4$, $d = \frac{2}{5} = 40\%$, meaning ~2.5× fewer fingerprints are stored than indexing every k-gram. Our benchmark measured 9,480 fingerprints across 24,000 tokens (~39.5% density), matching theory closely.

---

### Q12. Why use an inverted index instead of comparing the query against every paper in SQLite?
**Answer:** Comparing against every paper scales linearly with corpus size $D$ ($\Omega(D \cdot N \cdot L)$). An inverted hash table (`fingerprint -> [(doc_id, pos)]`) performs $O(1)$ average lookups per query fingerprint and touches only candidate papers sharing at least one fingerprint. In our 40-paper benchmark, this reduced average query time from 285.38 ms to 2.39 ms (**119.49× speedup**).

---

### Q13. How does `remove_document(doc_id)` avoid scanning the entire inverted index?
**Answer:** `FingerprintInvertedIndex` maintains a secondary reverse map `_doc_fingerprints: dict[str, set[int]]`. Deleting `doc_id` iterates only over the fingerprints belonging to `doc_id` rather than every key in the corpus index, taking $O(F_{\text{doc}} \cdot \bar{p})$ time instead of $O(|\text{Index}|)$.

---

### Q14. What happens if a document repeats the same 5-word phrase 500 times?
**Answer:** Without protection, $500 \times 500 = 250{,}000$ candidate anchor pairs would be created from one repetitive phrase. ScholarTrace caps postings per `(doc_id, fingerprint)` at `25` and caps total postings per fingerprint at `1000` (plus DF filtering above 85% when corpus size $\ge 10$). The trade-off is bounded latency at the cost of skipping universal boilerplate phrases.

---

### Q15. Why group verified anchors by the diagonal $d = \text{query\_pos} - \text{source\_pos}$?
**Answer:** If a contiguous exact passage of 30 words starts at query index 10 and source index 50, every anchor inside that passage satisfies $q - s = 10 - 50 = -40$. Sorting verified anchors by `(q - s, q)` and tracking `diagonal_last_end[d]` lets us extend the first anchor once across all 30 words and skip all subsequent redundant anchors on that same diagonal in $O(1)$ time.

---

### Q16. Why is token-level LCS bounded to windows of $\le 120$ tokens instead of running on whole papers?
**Answer:** Full-paper LCS has $O(N \cdot M)$ time and space complexity. Two 8,000-word academic papers would need $6.4 \times 10^7$ DP table cells per pair. By clustering verified fingerprint anchors and bounding each window to $W \le 120$ tokens ($\le 14{,}400$ cells), LCS runs in under 1 millisecond while still aligning small insertions, deletions, and substitutions around matched anchors.

---

### Q17. How do you ensure LCS does not inflate similarity by counting unaligned words inside a modified passage?
**Answer:** LCS traceback returns the exact list of aligned token pairs `[(q_idx, s_idx), ...]`. Only the aligned query token indices (`aligned_query_positions`) are passed into similarity calculation, and only those NOT already covered by exact matches (`additional_approx = approx_set - exact_covered_set`) contribute to `additional_approx_similarity_percent`.

---

### Q18. What are the honest limitations of token-level LCS for detecting paraphrasing?
**Answer:** LCS operates on exact normalized word tokens. It reliably detects light edits (insertions, deletions, minor substitutions) when enough shared words remain around verified anchors, with alignment ratio $\ge 55\%$. It does **not** detect deep semantic paraphrasing where a passage is completely rewritten with different synonyms and sentence structure.

---

### Q19. Why is interval merging mandatory when calculating overall similarity?
**Answer:** A 20-word paragraph in a submission might appear in 3 different reference papers (or overlap partially across 2 sources). Summing per-source matched tokens would count those 20 words 3 times and could even exceed 100%. Sorting all query intervals `[start, end)` with Merge Sort and merging overlapping intervals computes the exact set union of matched query tokens, guaranteeing $0\% \le \text{score} \le 100\%$.

---

### Q20. Why implement Merge Sort explicitly instead of calling Quicksort or relying solely on Python's `sort()`?
**Answer:** First, for DSA demonstration, `merge_sort.py` explicitly implements divide-and-conquer splitting and stable merging from scratch. Second, unlike naive Quicksort ($O(n^2)$ worst case), Merge Sort guarantees $O(n \log n)$ worst-case time and stability, ensuring deterministic tie-breaking on `doc_id` when two reference papers have equal matched token counts.

---

### Q21. How are multi-source overlapping highlights rendered accurately in the UI?
**Answer:** `report_service.py` runs a sweep-line algorithm over all passage character boundaries (`query_char_start`, `query_char_end`), partitioning `submitted_text` into disjoint character segments where each segment carries the full ordered list `passage_ids` of all covering matches. Clicking a segment opens `PassageInspector` with a multi-source switcher showing the actual excerpt and page number from every matching reference paper.

---

### Q22. How does ScholarTrace handle optional exclusions (bibliography and quoted text) without breaking the similarity formula?
**Answer:** Excluded tokens remain in the token array with `eligible = False` (so token indices and character offsets stay exact), are skipped during k-gram construction (preventing false cross-boundary k-grams), and are removed from the denominator `total_eligible_query_tokens`. The report displays an explicit banner stating which exclusions were active and the exact denominator used.
