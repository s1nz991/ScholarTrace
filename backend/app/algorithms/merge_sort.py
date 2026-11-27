"""Explicit top-down Merge Sort for deterministic ranking and interval sorting.

Implemented from scratch for DSA demonstration:
- Time complexity: O(n log n) in best, average, and worst cases.
- Space complexity: O(n) auxiliary space for merging.
- Stability: Preserves relative order of equal keys (<= comparison on left half).
"""

from __future__ import annotations

from typing import Callable, List, Optional, Sequence, TypeVar

T = TypeVar("T")
K = TypeVar("K")


def _default_key(item: T) -> T:
    return item


def _merge(
    left: List[T],
    right: List[T],
    key: Callable[[T], object],
    reverse: bool,
) -> List[T]:
    """Merge two sorted sublists stably into a single sorted list."""
    merged: List[T] = []
    i = 0
    j = 0
    len_l = len(left)
    len_r = len(right)

    while i < len_l and j < len_r:
        left_key = key(left[i])
        right_key = key(right[j])
        if reverse:
            take_left = left_key >= right_key  # >= preserves stability when reverse=True
        else:
            take_left = left_key <= right_key  # <= preserves stability when reverse=False

        if take_left:
            merged.append(left[i])
            i += 1
        else:
            merged.append(right[j])
            j += 1

    if i < len_l:
        merged.extend(left[i:])
    if j < len_r:
        merged.extend(right[j:])

    return merged


def merge_sort(
    items: Sequence[T],
    key: Optional[Callable[[T], object]] = None,
    reverse: bool = False,
) -> List[T]:
    """Sort `items` using explicit top-down Merge Sort and return a new sorted list."""
    n = len(items)
    if n <= 1:
        return list(items)

    key_fn = key if key is not None else _default_key
    mid = n // 2
    left_sorted = merge_sort(items[:mid], key=key_fn, reverse=reverse)
    right_sorted = merge_sort(items[mid:], key=key_fn, reverse=reverse)
    return _merge(left_sorted, right_sorted, key=key_fn, reverse=reverse)
