#ifndef ST_WINNOWING_H
#define ST_WINNOWING_H

#include "st_types.h"

/* Explicit O(1)-amortized monotonic deque Winnowing fingerprint selection.
 * Selects rightmost minimum in every sliding window of size `w` and deduplicates positions.
 */
int st_winnow_with_trace(
    const StKGramHash *kgrams,
    size_t kgram_count,
    size_t window_size,
    StFingerprint **out_fps,
    size_t *out_fp_count,
    StWinnowStep **out_steps,   /* pass NULL if trace is not needed */
    size_t *out_step_count
);

int st_winnow(
    const StKGramHash *kgrams,
    size_t kgram_count,
    size_t window_size,
    StFingerprint **out_fps,
    size_t *out_fp_count
);

#endif /* ST_WINNOWING_H */
