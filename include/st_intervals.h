#ifndef ST_INTERVALS_H
#define ST_INTERVALS_H

#include "st_types.h"

/* Sort intervals via st_merge_sort and merge overlapping/contiguous [start, end) spans. */
int st_merge_intervals(
    const StInterval *intervals,
    size_t count,
    StInterval **out_merged,
    size_t *out_merged_count
);

/* Total unique tokens covered by disjoint merged intervals. */
size_t st_count_merged_tokens(const StInterval *merged, size_t count);

/* Compute exact coverage + non-overlapping additional aligned approximate coverage.
 * Ensures zero double-counting across overlapping matches and multiple sources.
 */
int st_compute_coverage(
    const StInterval *exact_intervals,
    size_t exact_interval_count,
    const size_t *approx_positions,
    size_t approx_pos_count,
    const StToken *query_tokens,
    size_t query_token_count,
    StInterval **out_merged_exact,
    size_t *out_merged_exact_count,
    StInterval **out_additional_approx,
    size_t *out_additional_approx_count,
    size_t *out_exact_unique_count,
    size_t *out_additional_approx_unique_count
);

#endif /* ST_INTERVALS_H */
