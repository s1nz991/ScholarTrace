"""Interval sorting and merging over query token offsets.

Ensures overlapping exact matches (from repeated phrases or multiple reference papers)
are never double-counted in the global similarity score. Also computes non-overlapping
additional coverage from aligned approximate (LCS) token indices.
"""

from __future__ import annotations

from dataclasses import dataclass
from typing import Iterable, List, Sequence, Set, Tuple

from app.algorithms.merge_sort import merge_sort


@dataclass(frozen=True)
class TokenInterval:
    """Half-open token index interval [start, end) with length = end - start."""

    start: int
    end: int

    def __post_init__(self) -> None:
        if self.end < self.start:
            raise ValueError(f"Invalid TokenInterval: start={self.start} > end={self.end}")

    @property
    def length(self) -> int:
        return self.end - self.start

    def contains(self, position: int) -> bool:
        return self.start <= position < self.end

    def to_dict(self) -> dict:
        return {
            "start": self.start,
            "end": self.end,
            "length": self.length,
        }


def merge_intervals(intervals: Sequence[TokenInterval]) -> List[TokenInterval]:
    """Sort intervals by (start, end) using explicit Merge Sort and merge overlapping spans.

    Half-open intervals [a, b) and [c, d) merge whenever c <= b (overlapping or contiguous).
    Time complexity: O(m log m) for m intervals.
    Space complexity: O(m).
    """
    valid = [iv for iv in intervals if iv.end > iv.start]
    if not valid:
        return []

    sorted_intervals = merge_sort(valid, key=lambda iv: (iv.start, iv.end))
    merged: List[TokenInterval] = [sorted_intervals[0]]

    for current in sorted_intervals[1:]:
        last = merged[-1]
        if current.start <= last.end:
            merged[-1] = TokenInterval(start=last.start, end=max(last.end, current.end))
        else:
            merged.append(current)

    return merged


def count_merged_tokens(merged_intervals: Sequence[TokenInterval]) -> int:
    """Return total unique tokens covered by disjoint merged intervals."""
    return sum(iv.length for iv in merged_intervals)


def expand_intervals_to_positions(intervals: Sequence[TokenInterval]) -> Set[int]:
    """Expand merged intervals into the set of covered token indices."""
    positions: Set[int] = set()
    for iv in intervals:
        positions.update(range(iv.start, iv.end))
    return positions


def positions_to_intervals(positions: Iterable[int]) -> List[TokenInterval]:
    """Compress a collection of integer token positions into minimal disjoint intervals."""
    unique_sorted = merge_sort(list(set(positions)))
    if not unique_sorted:
        return []
    intervals: List[TokenInterval] = []
    start = unique_sorted[0]
    prev = start
    for pos in unique_sorted[1:]:
        if pos == prev + 1:
            prev = pos
        else:
            intervals.append(TokenInterval(start=start, end=prev + 1))
            start = pos
            prev = pos
    intervals.append(TokenInterval(start=start, end=prev + 1))
    return intervals


def compute_exact_and_additional_approx_coverage(
    exact_intervals: Sequence[TokenInterval],
    approx_aligned_positions: Iterable[int],
    eligible_positions: OptionalSet = None,
) -> Tuple[List[TokenInterval], Set[int], int, int]:
    """Compute non-double-counted exact coverage and additional aligned approximate coverage.

    Returns:
        (merged_exact_intervals, additional_approx_positions, exact_count, additional_approx_count)
    """
    merged_exact = merge_intervals(exact_intervals)
    exact_covered_set = expand_intervals_to_positions(merged_exact)
    if eligible_positions is not None:
        exact_covered_set &= eligible_positions

    approx_set = set(approx_aligned_positions)
    if eligible_positions is not None:
        approx_set &= eligible_positions

    # Only count aligned approximate tokens that are NOT already covered by exact matches
    additional_approx = approx_set - exact_covered_set
    return merged_exact, additional_approx, len(exact_covered_set), len(additional_approx)


OptionalSet = Set[int] | None
