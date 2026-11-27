# ScholarTrace — ISO C17 Algorithm & Pipeline Complexity Analysis

Let $N$ = query tokens, $C$ = characters, $P$ = pages, $D$ = indexed reference papers, $L$ = average tokens per reference paper, $k = 5$, $w = 4$, $F_q \approx \frac{2N}{w+1} = 0.4N$, $K \ll D$ = candidate documents retrieved, $A$ = candidate anchors, $W \le 120$ = bounded LCS window size, and $M$ = matched passages.

## 1. Per-Module Complexity Summary

| Stage | C17 Source File | Data Structure / Algorithm | Time Complexity | Space Complexity |
|---|---|---|---|---|
| 1. Tokenization | `src/tokenizer.c` | UTF-8 scan + binary search on page spans | $O(C + N \log P)$ | $O(C + N)$ |
| 2. Rolling Hash | `src/rolling_hash.c` | Pure C17 61-bit Mersenne Rabin–Karp | $O(C + N)$ ($O(1)$/window) | $O(N)$ |
| 3. Winnowing | `src/winnowing.c` | Custom circular monotonic deque | $O(N)$ strictly | $O(w + F_q)$ |
| 4. Inverted Index | `src/inverted_index.c` | Chained hash table + SplitMix64 + 2× rehash | $O(F_q + A)$ avg lookup | $O(\sum F_d)$ |
| 5. Exact Matching | `src/passage_matcher.c` | Collision check + diagonal Merge Sort + extend | $O(A \log A + A k + T_{\text{ext}})$ | $O(A + M)$ |
| 6. Bounded LCS | `src/lcs.c` | Explicit 2D DP table + traceback ($W \le 120$) | $O(K \cdot 20 \cdot W^2)$ bounded | $O(W^2)$ |
| 7. Interval Merge | `src/intervals.c` | Merge Sort + linear sweep + union bitmask | $O(M \log M + N)$ | $O(M + N)$ |
| 8. Source Ranking | `src/merge_sort.c` | Explicit top-down stable Merge Sort | $O(K \log K)$ worst-case | $O(K)$ |
| 9. Highlighting | `src/report.c` | Sweep-line boundary partition | $O(M \log M + M \cdot S)$ | $O(C + M)$ |

## 2. Measured C17 Performance: Inverted Index vs Brute-Force Baseline

On our 40-document deterministic synthetic corpus (`24,000` reference tokens, `9,496` indexed fingerprints, 12 benchmark queries):

- **Brute-Force Pairwise Baseline** ($\Omega(D \cdot N \cdot L)$, scanning all 40 docs): **`52.920 ms/query`**
- **ScholarTrace C17 Inverted Index** (averaging `1.67` candidate docs): **`0.066 ms/query`**
- **Measured Speedup**: **`805.47×`** with **`12/12` exact-interval agreement**
- **Full Corpus Index Construction (40 docs)**: **`28.753 ms`**

Against the **15 real full-text open-access arXiv papers** (`123,889` tokens, `46,439` unique fingerprints), a full multi-source submission analysis with bounded LCS enabled completed in **`0.526 ms`**.
