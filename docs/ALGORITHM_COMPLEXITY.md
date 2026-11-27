# ScholarTrace — Algorithm & Pipeline Complexity Analysis

Let:
- $N$ = total number of normalized word tokens in a submitted query document.
- $C$ = total number of characters in the submitted document.
- $P$ = number of pages in the submitted document.
- $D$ = number of indexed reference documents in the repository.
- $L$ = average number of tokens per reference document.
- $k$ = k-gram length (default $k = 5$).
- $w$ = Winnowing window size (default $w = 4$).
- $F_q \approx \frac{2N}{w+1}$ = number of winnowed fingerprints extracted from the query document ($\approx 0.4N$ for $w=4$).
- $K \ll D$ = number of candidate reference documents retrieved from the inverted index.
- $A$ = total candidate anchor pairs retrieved across candidate documents.
- $W$ = maximum bounded LCS window length (default $W = 120$ tokens, max $20$ windows per source).
- $M$ = total number of matched passages returned across all matching sources.

---

## 1. Per-Algorithm Complexity Table

| Stage | Module | Algorithm / Data Structure | Time Complexity | Space Complexity |
|---|---|---|---|---|
| 1. Normalization & Tokenization | `tokenizer.py` | Regex scan + binary search on page spans | $O(C + N \log P)$ | $O(C + N)$ |
| 2. k-gram Rolling Hash | `rolling_hash.py` | Rabin–Karp polynomial hash over $\mathbb{Z}_{2^{61}-1}$ | $O(C + N)$ ($O(1)$ per window after $O(k)$ init) | $O(N)$ |
| 3. Fingerprint Selection | `winnowing.py` | Monotonic deque (`collections.deque`) | $O(N)$ strictly amortized | $O(w)$ deque + $O(F_q)$ output |
| 4a. Index Insertion (per paper) | `inverted_index.py` | Hash table + reverse doc map | $O(F_{\text{doc}})$ average | $O(F_{\text{doc}})$ |
| 4b. Index Removal (per paper) | `inverted_index.py` | Reverse doc fingerprint set lookup | $O(F_{\text{doc}} \cdot \bar{p})$ | $O(1)$ extra |
| 4c. Candidate Retrieval | `inverted_index.py` | Hash-table lookup with frequency caps | $O(F_q + A)$ average | $O(A)$ |
| 5. Verified Exact Matching | `passage_matcher.py` | Collision check + diagonal Merge Sort + bidirectional scan | $O(A \log A + A \cdot k + T_{\text{ext}})$ | $O(A + M)$ |
| 6. Bounded Modified Matching | `lcs.py` | Anchor clustering + 2D DP table & traceback | $O(K \cdot W_{\text{cnt}} \cdot W^2)$ bounded | $O(W^2)$ per window |
| 7. Interval Merging | `intervals.py` | Merge Sort + linear interval sweep | $O(M \log M)$ | $O(M)$ |
| 8. Source Ranking | `merge_sort.py` | Explicit top-down stable Merge Sort | $O(K \log K)$ worst-case | $O(K)$ |
| 9. Highlight Segmentation | `report_service.py` | Sweep-line over passage boundaries | $O(M \log M + M \cdot S)$ | $O(C + M)$ |

---

## 2. End-to-End Indexing Complexity

Indexing $D$ reference papers of average length $L$ tokens:

$$T_{\text{index}} = O\left(D \cdot (C_{\text{avg}} + L \log P_{\text{avg}})\right)$$

Memory & disk footprint of the inverted index:

$$S_{\text{index}} = O\left(\sum_{d=1}^{D} F_d\right) \approx O\left(\frac{2 D L}{w + 1}\right)$$

For $w = 4$, Winnowing stores roughly **40%** as many postings as full k-gram indexing (a **~2.5×** memory and disk reduction) while still mathematically guaranteeing at least one shared fingerprint for every exact match of length $\ge k + w - 1 = 8$ words.

---

## 3. Query Complexity: Inverted Index vs Brute-Force Baseline

### Brute-Force Pairwise Exact Matching Baseline
Without an inverted index, comparing a query of length $N$ against all $D$ reference documents of length $L$ scans every document pair:

$$T_{\text{brute-force}} = \Omega(D \cdot N \cdot L)$$

Even on a small 40-paper synthetic corpus ($L = 600$ tokens, $N \approx 220$ tokens), our measured brute-force baseline took **285.38 ms/query** because it had to inspect all 40 reference documents regardless of whether they shared text.

### ScholarTrace Indexed Pipeline
With Rabin–Karp + Winnowing + hash-table inverted indexing:

$$T_{\text{query}} = O\left(N \log P + F_q + A \log A + T_{\text{ext}} + K_{\text{LCS}} \cdot W^2 + M \log M + K \log K\right)$$

Crucially, query time is **independent of the number of unrelated documents $D - K$** in the repository! On the same 40-paper benchmark, ScholarTrace retrieved an average of **1.67 candidates** instead of scanning 40 papers, averaging **2.39 ms/query** — a **119.49× measured speedup** with **12/12 exact-interval agreement**.

---

## 4. Worst-Case Protections & Asymptotic Safeguards

1. **Repetitive Text Protection**: Without capping repeated postings, a pathological document repeating `"the"` 10,000 times would create $O(N \cdot L)$ anchor pairs for a single fingerprint. ScholarTrace caps postings per `(doc_id, fingerprint)` at `25` and caps total postings per fingerprint at `1000`, keeping $A$ strictly bounded.
2. **Corpus-Wide Boilerplate Filtering**: When $D \ge 10$, fingerprints appearing in $>85\%$ of all indexed documents (e.g., identical open-access license footers) are skipped during candidate lookup.
3. **Bounded Dynamic Programming**: Running full-document LCS on two 10,000-token papers would require $10^8$ DP cells (~seconds to minutes per pair). By applying LCS strictly to anchor-clustered windows bounded by $W = 120$ tokens and $\le 20$ windows per candidate source, each LCS call touches at most $120 \times 120 = 14,400$ cells (<1 ms).
4. **No Quadratic Sort Worst Case**: Explicit Merge Sort guarantees $O(n \log n)$ worst-case sorting even on already-sorted or adversarial inputs.
