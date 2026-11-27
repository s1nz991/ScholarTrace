#include "st_intervals.h"
#include "st_merge_sort.h"

#include <stdlib.h>
#include <string.h>

static int compare_intervals(const void *a, const void *b, void *ctx) {
    (void)ctx;
    const StInterval *ia = (const StInterval *)a;
    const StInterval *ib = (const StInterval *)b;
    if (ia->start < ib->start) return -1;
    if (ia->start > ib->start) return 1;
    if (ia->end < ib->end) return -1;
    if (ia->end > ib->end) return 1;
    return 0;
}

int st_merge_intervals(
    const StInterval *intervals,
    size_t count,
    StInterval **out_merged,
    size_t *out_merged_count
) {
    if (!out_merged || !out_merged_count) return -1;
    *out_merged = NULL;
    *out_merged_count = 0;

    if (!intervals || count == 0) return 0;

    StInterval *valid = (StInterval *)malloc(count * sizeof(StInterval));
    if (!valid) return -1;

    size_t vcount = 0;
    for (size_t i = 0; i < count; i++) {
        if (intervals[i].end > intervals[i].start) {
            valid[vcount++] = intervals[i];
        }
    }
    if (vcount == 0) {
        free(valid);
        return 0;
    }

    if (st_merge_sort(valid, vcount, sizeof(StInterval), compare_intervals, NULL) != 0) {
        free(valid);
        return -1;
    }

    StInterval *merged = (StInterval *)malloc(vcount * sizeof(StInterval));
    if (!merged) {
        free(valid);
        return -1;
    }

    size_t mcount = 0;
    merged[mcount++] = valid[0];
    for (size_t i = 1; i < vcount; i++) {
        StInterval *last = &merged[mcount - 1];
        if (valid[i].start <= last->end) {
            if (valid[i].end > last->end) {
                last->end = valid[i].end;
            }
        } else {
            merged[mcount++] = valid[i];
        }
    }

    free(valid);
    *out_merged = merged;
    *out_merged_count = mcount;
    return 0;
}

size_t st_count_merged_tokens(const StInterval *merged, size_t count) {
    size_t total = 0;
    for (size_t i = 0; i < count; i++) {
        if (merged[i].end > merged[i].start) {
            total += (merged[i].end - merged[i].start);
        }
    }
    return total;
}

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
) {
    if (!out_merged_exact || !out_merged_exact_count ||
        !out_exact_unique_count || !out_additional_approx_unique_count) {
        return -1;
    }
    *out_merged_exact = NULL;
    *out_merged_exact_count = 0;
    if (out_additional_approx) *out_additional_approx = NULL;
    if (out_additional_approx_count) *out_additional_approx_count = 0;
    *out_exact_unique_count = 0;
    *out_additional_approx_unique_count = 0;

    if (st_merge_intervals(exact_intervals, exact_interval_count, out_merged_exact, out_merged_exact_count) != 0) {
        return -1;
    }

    if (query_token_count == 0) return 0;

    /* Byte-array coverage mask: 0 = uncovered, 1 = exact, 2 = additional aligned approx */
    unsigned char *mask = (unsigned char *)calloc(query_token_count, 1);
    if (!mask) {
        free(*out_merged_exact);
        *out_merged_exact = NULL;
        *out_merged_exact_count = 0;
        return -1;
    }

    size_t exact_cnt = 0;
    for (size_t i = 0; i < *out_merged_exact_count; i++) {
        size_t s = (*out_merged_exact)[i].start;
        size_t e = (*out_merged_exact)[i].end;
        if (e > query_token_count) e = query_token_count;
        for (size_t pos = s; pos < e; pos++) {
            if (!query_tokens || query_tokens[pos].eligible) {
                if (mask[pos] == 0) {
                    mask[pos] = 1;
                    exact_cnt++;
                }
            }
        }
    }

    size_t approx_cnt = 0;
    for (size_t i = 0; i < approx_pos_count; i++) {
        size_t pos = approx_positions[i];
        if (pos < query_token_count && (!query_tokens || query_tokens[pos].eligible)) {
            if (mask[pos] == 0) {
                mask[pos] = 2;
                approx_cnt++;
            }
        }
    }

    if (out_additional_approx && out_additional_approx_count && approx_cnt > 0) {
        StInterval *ivs = (StInterval *)malloc(approx_cnt * sizeof(StInterval));
        if (!ivs) {
            free(mask);
            free(*out_merged_exact);
            *out_merged_exact = NULL;
            *out_merged_exact_count = 0;
            return -1;
        }
        size_t iv_cnt = 0;
        size_t pos = 0;
        while (pos < query_token_count) {
            if (mask[pos] == 2) {
                size_t start = pos;
                while (pos < query_token_count && mask[pos] == 2) pos++;
                ivs[iv_cnt].start = start;
                ivs[iv_cnt].end = pos;
                iv_cnt++;
            } else {
                pos++;
            }
        }
        *out_additional_approx = ivs;
        *out_additional_approx_count = iv_cnt;
    }

    free(mask);
    *out_exact_unique_count = exact_cnt;
    *out_additional_approx_unique_count = approx_cnt;
    return 0;
}
