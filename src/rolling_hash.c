#include "st_rolling_hash.h"

#include <stdlib.h>
#include <string.h>

static inline uint64_t mod61(uint64_t x) {
    uint64_t res = (x >> 61) + (x & ST_HASH_MOD);
    return (res >= ST_HASH_MOD) ? (res - ST_HASH_MOD) : res;
}

/* Pure ISO C17 61-bit Mersenne prime multiplication: (a * b) mod (2^61 - 1) without 128-bit extensions. */
uint64_t st_mulmod61(uint64_t a, uint64_t b) {
    a = mod61(a);
    b = mod61(b);

    uint64_t a_hi = a >> 31;
    uint64_t a_lo = a & ((UINT64_C(1) << 31) - 1);
    uint64_t b_hi = b >> 31;
    uint64_t b_lo = b & ((UINT64_C(1) << 31) - 1);

    uint64_t p0 = a_lo * b_lo;                 /* < 2^62 */
    uint64_t p1 = a_lo * b_hi + a_hi * b_lo;   /* < 2^62 */
    uint64_t p2 = a_hi * b_hi;                 /* < 2^60 */

    /* 2^61 == 1 (mod M) => 2^62 == 2 (mod M), and p1 * 2^31 splits at bit 30 */
    uint64_t mid_hi = p1 >> 30;
    uint64_t mid_lo = (p1 & ((UINT64_C(1) << 30) - 1)) << 31;

    uint64_t sum = mod61(p0);
    sum = mod61(sum + mid_hi);
    sum = mod61(sum + mid_lo);
    sum = mod61(sum + (p2 << 1));
    return sum;
}

uint64_t st_powmod61(uint64_t base, size_t exp) {
    uint64_t result = 1;
    uint64_t b = mod61(base);
    while (exp > 0) {
        if (exp & 1U) {
            result = st_mulmod61(result, b);
        }
        b = st_mulmod61(b, b);
        exp >>= 1U;
    }
    return result;
}

uint64_t st_deterministic_word_hash(const char *word) {
    uint64_t h = 0;
    if (!word) return 1;
    for (const unsigned char *p = (const unsigned char *)word; *p != '\0'; p++) {
        h = mod61(st_mulmod61(h, ST_WORD_BASE) + (uint64_t)(*p) + 1U);
    }
    return (h != 0) ? h : 1;
}

uint64_t st_compute_kgram_hash_direct(const StToken *tokens, size_t start_pos, size_t k) {
    uint64_t h = 0;
    for (size_t j = 0; j < k; j++) {
        uint64_t wh = st_deterministic_word_hash(tokens[start_pos + j].normalized);
        h = mod61(st_mulmod61(h, ST_KGRAM_BASE) + wh);
    }
    return h;
}

int st_compute_rolling_hashes(
    const StToken *tokens,
    size_t token_count,
    size_t k,
    bool eligible_only,
    StKGramHash **out_kgrams,
    size_t *out_count
) {
    if (!out_kgrams || !out_count || k == 0) return -1;
    *out_kgrams = NULL;
    *out_count = 0;

    if (!tokens || token_count < k) return 0;

    size_t max_kgrams = token_count - k + 1;
    StKGramHash *results = (StKGramHash *)malloc(max_kgrams * sizeof(StKGramHash));
    if (!results) return -1;

    uint64_t *word_hashes = (uint64_t *)malloc(token_count * sizeof(uint64_t));
    if (!word_hashes) {
        free(results);
        return -1;
    }

    uint64_t high_pow = st_powmod61(ST_KGRAM_BASE, k - 1);
    size_t count = 0;
    size_t run_start = 0;

    while (run_start < token_count) {
        if (eligible_only && !tokens[run_start].eligible) {
            run_start++;
            continue;
        }
        size_t run_end = run_start;
        while (run_end < token_count && (!eligible_only || tokens[run_end].eligible)) {
            run_end++;
        }

        size_t run_len = run_end - run_start;
        if (run_len >= k) {
            for (size_t i = 0; i < run_len; i++) {
                word_hashes[i] = st_deterministic_word_hash(tokens[run_start + i].normalized);
            }

            /* Initial window hash in O(k) */
            uint64_t current_hash = 0;
            for (size_t j = 0; j < k; j++) {
                current_hash = mod61(st_mulmod61(current_hash, ST_KGRAM_BASE) + word_hashes[j]);
            }
            results[count].position = tokens[run_start].index;
            results[count].hash_value = current_hash;
            count++;

            /* Subsequent sliding windows in strictly O(1) modular arithmetic */
            for (size_t offset = 1; offset + k <= run_len; offset++) {
                uint64_t outgoing = word_hashes[offset - 1];
                uint64_t incoming = word_hashes[offset + k - 1];
                uint64_t lead_term = st_mulmod61(outgoing, high_pow);
                uint64_t without_lead = (current_hash >= lead_term)
                                            ? (current_hash - lead_term)
                                            : (current_hash + ST_HASH_MOD - lead_term);
                current_hash = mod61(st_mulmod61(without_lead, ST_KGRAM_BASE) + incoming);

                results[count].position = tokens[run_start + offset].index;
                results[count].hash_value = current_hash;
                count++;
            }
        }
        run_start = run_end;
    }

    free(word_hashes);
    *out_kgrams = results;
    *out_count = count;
    return 0;
}

bool st_verify_kgram_match(
    const StToken *query_tokens,
    size_t query_count,
    size_t query_pos,
    const StToken *source_tokens,
    size_t source_count,
    size_t source_pos,
    size_t k
) {
    if (!query_tokens || !source_tokens || k == 0) return false;
    if (query_pos + k > query_count || source_pos + k > source_count) return false;

    for (size_t offset = 0; offset < k; offset++) {
        const StToken *qt = &query_tokens[query_pos + offset];
        const StToken *st = &source_tokens[source_pos + offset];
        if (!qt->eligible || !st->eligible) return false;
        if (strcmp(qt->normalized, st->normalized) != 0) return false;
    }
    return true;
}
