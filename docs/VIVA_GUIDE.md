# ScholarTrace — ISO C17 DSA Viva Examination Guide (22 Q&A)

Prepared for the university Data Structures and Algorithms evaluation and live C17 demonstration.

---

### Q1. How is ScholarTrace related to JPlag, and what makes this a genuine C17 project?
**Answer:** JPlag is a Java-based source-code plagiarism detector. ScholarTrace references JPlag solely for high-level algorithmic concepts (token-based matching and side-by-side reporting) and implements the entire natural-language academic detection engine, custom DSA structures, native SQLite repository, standalone CLI, and embedded HTTP server from scratch in **ISO C17** (`-std=c17 -O2 -Wall -Wextra -Wpedantic`), with zero JPlag code and zero Python/Node runtime dependencies.

### Q2. Why do we preserve stop words during tokenization instead of removing them?
**Answer:** Removing stop words ("the", "of", "in", "is") collapses token positions, breaks true k-gram adjacency, and distorts character highlight offsets. Preserving stop words keeps exact `(char_start, char_end, page)` correspondence intact.

### Q3. How does `src/tokenizer.c` handle PDF artifacts like line-break hyphens and UTF-8 ligatures?
**Answer:** `tokenizer.c` detects `-` followed by optional spaces and `\n` before a word character (e.g., `representa-\ntion`), joining it into `representation` while keeping the original byte span intact for highlighting. Inline hyphens (`interval-merging`) split into separate tokens (`interval`, `merging`). UTF-8 ligatures (`U+FB00..U+FB06`, e.g., `ﬁ`, `ﬂ`) are decoded directly at the byte level into ASCII (`fi`, `fl`) — verified live on *Adam* (`efﬁcient` → `efficient`, `ﬁrst-order` → `first order`).

### Q4. Why did you implement `st_mulmod61` in `src/rolling_hash.c` instead of just writing `(a * b) % MOD`?
**Answer:** Our modulus is the 61-bit Mersenne prime $M = 2^{61} - 1$. Multiplying two 61-bit `uint64_t` values overflows 64-bit unsigned arithmetic (`2^122`), and `__uint128_t` is a non-standard GCC extension that triggers `-Wpedantic` warnings. `st_mulmod61()` splits each 61-bit operand into 31-bit/30-bit halves and reduces using $2^{61} \equiv 1 \pmod M$, achieving exact overflow-free modular multiplication in 100% portable ISO C17 with zero division instructions.

### Q5. Explain the O(1) Rabin–Karp polynomial rolling hash update.
**Answer:** Given word hashes $h_i$, base $B = 1{,}000{,}003$, $M = 2^{61} - 1$, and precomputed $\text{high\_pow} = B^{k-1} \bmod M$:
$$H_{i+1} = \left((H_i - h_i \cdot \text{high\_pow}) \cdot B + h_{i+k}\right) \bmod M$$
After $O(k)$ initial window computation, every subsequent k-gram updates in $O(1)$ modular operations. `test_18` proves exact equivalence to $O(k)$ direct recomputation across $k \in \{3, 5, 8\}$.

### Q6. Why must fingerprints be deterministic rather than using memory addresses or randomized hashes?
**Answer:** Fingerprints are persisted in SQLite (`fingerprints.fingerprint_hash`) and recovered across process restarts. Deterministic polynomial hashing guarantees identical 61-bit integers across restarts and machines, fitting safely in SQLite's signed 64-bit `INTEGER`.

### Q7. How does ScholarTrace prevent false positives from hash collisions?
**Answer:** Fingerprint matches are treated strictly as candidate anchors. `st_verify_kgram_match()` explicitly compares all $k$ normalized token strings (`strcmp`) before extending any anchor; mismatched candidates increment `rejected_collisions` and are discarded (`test_11`).

### Q8. What is the mathematical guarantee of the Winnowing algorithm?
**Answer:** For k-gram length $k = 5$ and window size $w = 4$, any exact matching substring of length $\ge k + w - 1 = 8$ words contains at least one complete window of $w$ shared k-grams and is therefore guaranteed to emit at least one shared fingerprint in both documents.

### Q9. How is the monotonic deque implemented in `src/winnowing.c`?
**Answer:** `StIndexDeque` is a custom fixed-capacity circular buffer (`buf`, `capacity`, `head`, `size`) with $O(1)$ front/back operations. Maintaining indices in strictly increasing hash order ensures each of the $N$ k-gram indices is pushed once and popped at most once, guaranteeing strict $O(N)$ runtime and $O(w)$ auxiliary space.

### Q10. How does Winnowing break ties between equal minimum hashes?
**Answer:** When pushing index `abs_i`, we pop from the back while `kgrams[deque_back].hash_value >= cur_hash` (using `>=`). Equal older minimums on the left are evicted, so `deque_front` always points to the **rightmost minimum**. `test_17` validates this against a brute-force $O(n \cdot w)$ reference across tie-heavy and random sequences.

### Q11. How is the custom hash table in `src/inverted_index.c` structured?
**Answer:** `StInvertedIndex` uses separate chaining over a power-of-two bucket array with SplitMix64 hash mixing (`hash_to_bucket`) and automatic $2\times$ rehashing whenever load factor reaches $0.75$. Each bucket stores `(uint64_t hash_value, StPosting *postings)` where each posting holds `(doc_id, token_position)`.

### Q12. How does `st_index_remove_document()` avoid scanning the entire inverted index?
**Answer:** `StInvertedIndex` maintains a per-document reverse registry `StDocEntry` holding each document's unique fingerprint hashes. Removing a document visits only the buckets corresponding to that document's fingerprints in $O(F_{\text{doc}} \cdot \bar{p})$ time.

### Q13. How does the inverted index handle repetitive text and boilerplate without candidate blowup?
**Answer:** A local open-addressed counter map `StLocalFpCounter` caps repeated occurrences of the same fingerprint within a single document/query at `25`. During lookup, fingerprints exceeding `1000` total postings or appearing in $>85\%$ of documents (when $D \ge 10$) are skipped and counted in `filtered_noisy_fingerprints`.

### Q14. What speedup did the C17 inverted index achieve over brute-force scanning?
**Answer:** On the 40-document synthetic benchmark (`24,000` tokens), the C17 brute-force pairwise baseline averaged **52.920 ms/query** while the C17 inverted index averaged **0.066 ms/query** (examining an average of 1.67 candidate documents) — a measured **805.47× speedup** with `12/12` exact-interval agreement.

### Q15. Why sort verified anchors by diagonal $d = \text{query\_pos} - \text{source\_pos}$?
**Answer:** All anchors belonging to the same contiguous exact match share the same diagonal $d$. Sorting by `(q - s, q)` using `st_merge_sort` lets `st_match_exact_passages_for_source()` extend the first anchor bidirectionally and skip all subsequent anchors on that diagonal with `q < current_diag_end` in $O(1)$.

### Q16. How is bounded token-level LCS implemented in `src/lcs.c`, and why is it bounded?
**Answer:** Full-paper LCS is $O(N \cdot M)$ (tens of millions of cells for 10,000-word papers). `lcs.c` clusters monotonically consistent verified anchors into bounded windows of at most $W = 120$ tokens (max 20 windows per candidate source), allocates a flat 2D `uint32_t dp[(len_a+1)*(len_b+1)]` table ($\le 14{,}400$ cells), runs bottom-up DP + explicit traceback, and splits across gaps $>6$ tokens so stray common words never stretch a match.

### Q17. How do you guarantee LCS never inflates similarity with unmatched words inside a modified span?
**Answer:** Traceback produces exact aligned query token indices (`aligned_query_positions`). In `intervals.c`, the coverage mask marks exact intervals as `1` and marks only previously uncovered aligned LCS positions as `2`. Unaligned tokens inside a modified window are never counted.

### Q18. Why is interval merging required for global similarity?
**Answer:** When multiple reference papers contain overlapping passages (or a submission repeats text), summing per-source counts double-counts query tokens and can exceed 100%. `st_merge_intervals()` sorts query spans via `st_merge_sort` and merges overlapping spans into disjoint unions, guaranteeing $0\% \le \text{overall similarity} \le 100\%$.

### Q19. Why implement top-down Merge Sort explicitly (`src/merge_sort.c`) instead of calling `qsort`?
**Answer:** First, it demonstrates divide-and-conquer sorting explicitly in C17 for DSA evaluation. Second, unlike `qsort` (which is neither guaranteed stable nor immune to $O(n^2)$ worst cases across C standard libraries), `st_merge_sort` guarantees $O(n \log n)$ worst-case time and strict stability (`<=` comparison on left half) for deterministic `doc_id` tie-breaking.

### Q20. How does the C backend parse PDF and DOCX files without Python?
**Answer:** For PDFs, `doc_parser.c` invokes Poppler `pdftotext` securely via POSIX `fork()` + `execvp()` (no shell) and splits stdout on form-feed `\f` page breaks to preserve exact 1-based page numbers. For DOCX files, `doc_parser.c` uses bundled `miniz` to extract `word/document.xml` purely in memory and parses `<w:t>`, `<w:p>`, and page breaks directly in C.

### Q21. How does the single C binary serve both the frontend UI and REST API on port 8080?
**Answer:** `src/http_server.c` embeds CivetWeb 1.16 with `document_root` pointed at the pre-compiled static bundle in `web/` and registers C handlers for `/api/health`, `/api/stats`, `/api/references`, `/api/analyze`, `/api/reports`, and `/api/algorithms/trace` protected by a `pthread_mutex_t` on the repository.

### Q22. How does ScholarTrace protect against SSRF, SQL injection, and command injection in C?
**Answer:** (1) All SQLite queries use `sqlite3_prepare_v2` + `sqlite3_bind_*` parameterized bindings. (2) Subprocesses (`pdftotext`, `curl`) use `fork()` + `execvp()` with no shell. (3) External imports validate arXiv IDs and restrict hosts strictly to `arxiv.org` / `export.arxiv.org` over HTTPS (`curl --proto =https --proto-redir =https`). (4) Uploaded filenames are sanitized via `st_sanitize_filename()` to strip directory traversal.
