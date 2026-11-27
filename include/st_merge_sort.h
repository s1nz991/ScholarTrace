#ifndef ST_MERGE_SORT_H
#define ST_MERGE_SORT_H

#include <stddef.h>

typedef int (*StCompareFn)(const void *a, const void *b, void *ctx);

/* Explicit top-down stable Merge Sort in O(n log n) worst-case time and O(n) space. */
int st_merge_sort(void *base, size_t count, size_t elem_size, StCompareFn cmp, void *ctx);

#endif /* ST_MERGE_SORT_H */
