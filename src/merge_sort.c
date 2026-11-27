#include "st_merge_sort.h"

#include <stdlib.h>
#include <string.h>

static void merge_halves(
    unsigned char *arr,
    unsigned char *tmp,
    size_t left,
    size_t mid,
    size_t right,
    size_t elem_size,
    StCompareFn cmp,
    void *ctx
) {
    size_t i = left;
    size_t j = mid;
    size_t k = left;

    while (i < mid && j < right) {
        /* <= preserves stability: equal elements keep original relative order */
        if (cmp(arr + i * elem_size, arr + j * elem_size, ctx) <= 0) {
            memcpy(tmp + k * elem_size, arr + i * elem_size, elem_size);
            i++;
        } else {
            memcpy(tmp + k * elem_size, arr + j * elem_size, elem_size);
            j++;
        }
        k++;
    }

    while (i < mid) {
        memcpy(tmp + k * elem_size, arr + i * elem_size, elem_size);
        i++;
        k++;
    }
    while (j < right) {
        memcpy(tmp + k * elem_size, arr + j * elem_size, elem_size);
        j++;
        k++;
    }

    memcpy(arr + left * elem_size, tmp + left * elem_size, (right - left) * elem_size);
}

static void merge_sort_rec(
    unsigned char *arr,
    unsigned char *tmp,
    size_t left,
    size_t right,
    size_t elem_size,
    StCompareFn cmp,
    void *ctx
) {
    if (right - left <= 1) return;
    size_t mid = left + (right - left) / 2;
    merge_sort_rec(arr, tmp, left, mid, elem_size, cmp, ctx);
    merge_sort_rec(arr, tmp, mid, right, elem_size, cmp, ctx);
    merge_halves(arr, tmp, left, mid, right, elem_size, cmp, ctx);
}

int st_merge_sort(void *base, size_t count, size_t elem_size, StCompareFn cmp, void *ctx) {
    if (!base || !cmp || elem_size == 0) return -1;
    if (count <= 1) return 0;

    unsigned char *tmp = (unsigned char *)malloc(count * elem_size);
    if (!tmp) return -1;

    merge_sort_rec((unsigned char *)base, tmp, 0, count, elem_size, cmp, ctx);
    free(tmp);
    return 0;
}
