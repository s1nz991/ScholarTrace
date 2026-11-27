#ifndef ST_ROLLING_HASH_H
#define ST_ROLLING_HASH_H

#include "st_types.h"

/* Pure ISO C17 modular arithmetic over 61-bit Mersenne prime M = 2^61 - 1. */
uint64_t st_mulmod61(uint64_t a, uint64_t b);
uint64_t st_powmod61(uint64_t base, size_t exp);

/* Deterministic polynomial word hash (never randomized across runs). */
uint64_t st_deterministic_word_hash(const char *word);

/* Direct O(k) k-gram hash computation (used to verify rolling hash equivalence). */
uint64_t st_compute_kgram_hash_direct(const StToken *tokens, size_t start_pos, size_t k);

/* Compute all word-level k-gram hashes in O(n) total using O(1) Rabin-Karp rolling updates. */
int st_compute_rolling_hashes(
    const StToken *tokens,
    size_t token_count,
    size_t k,
    bool eligible_only,
    StKGramHash **out_kgrams,
    size_t *out_count
);

/* Explicit token-for-token equality verification to reject hash collisions. */
bool st_verify_kgram_match(
    const StToken *query_tokens,
    size_t query_count,
    size_t query_pos,
    const StToken *source_tokens,
    size_t source_count,
    size_t source_pos,
    size_t k
);

#endif /* ST_ROLLING_HASH_H */
