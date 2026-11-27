"""Winnowing fingerprint selection using an O(n) monotonic deque.

Reference algorithm: Schleimer, Wilkerson, and Aiken (SIGMOD 2003),
"Winnowing: Local Algorithms for Document Fingerprinting".

Guarantees:
- Selects the minimum hash in every sliding window of size `w`.
- Tie-breaking: selects the rightmost minimum hash in each window.
- Deduplicates identical fingerprint positions across consecutive windows.
- Runs in O(n) time and O(w) auxiliary space for the deque.
"""

from __future__ import annotations

from collections import deque
from dataclasses import dataclass
from typing import Deque, List, Optional, Sequence, Tuple

from app.algorithms.rolling_hash import KGramHash

DEFAULT_WINDOW_SIZE: int = 4


@dataclass(frozen=True)
class Fingerprint:
    """Selected document fingerprint with its hash value and starting token position."""

    hash_value: int
    position: int
    words: Tuple[str, ...] = ()

    def to_dict(self) -> dict:
        return {
            "hash_value": str(self.hash_value),
            "hash_hex": f"0x{self.hash_value:016x}",
            "position": self.position,
            "words": list(self.words),
            "kgram_text": " ".join(self.words),
        }


@dataclass(frozen=True)
class WinnowingWindowStep:
    """Trace record for one sliding window step (used by the DSA visualization page)."""

    window_index: int
    start_kgram_pos: int
    end_kgram_pos: int
    selected_position: int
    selected_hash: int
    newly_emitted: bool

    def to_dict(self) -> dict:
        return {
            "window_index": self.window_index,
            "start_kgram_pos": self.start_kgram_pos,
            "end_kgram_pos": self.end_kgram_pos,
            "selected_position": self.selected_position,
            "selected_hash": str(self.selected_hash),
            "selected_hash_hex": f"0x{self.selected_hash:016x}",
            "newly_emitted": self.newly_emitted,
        }


def _split_contiguous_kgram_runs(kgrams: Sequence[KGramHash]) -> List[List[KGramHash]]:
    """Split k-grams into runs where token positions increment by 1."""
    if not kgrams:
        return []
    runs: List[List[KGramHash]] = [[kgrams[0]]]
    for gram in kgrams[1:]:
        if gram.position == runs[-1][-1].position + 1:
            runs[-1].append(gram)
        else:
            runs.append([gram])
    return runs


def winnow_with_trace(
    kgrams: Sequence[KGramHash],
    window_size: int = DEFAULT_WINDOW_SIZE,
) -> Tuple[List[Fingerprint], List[WinnowingWindowStep]]:
    """Run Winnowing using a monotonic deque and return (fingerprints, window_trace).

    Monotonic deque invariant:
    - Stores indices into the current contiguous k-gram run.
    - Hash values at stored indices are strictly increasing from front to back.
    - When a new k-gram has hash <= back's hash, back is popped; using `<=` ensures
      that equal minimum hashes always retain the RIGHTMOST index.
    - Front index is evicted as soon as it falls outside `[i - w + 1, i]`.
    """
    if window_size <= 0:
        raise ValueError("Winnowing window_size must be a positive integer.")

    if not kgrams:
        return [], []

    fingerprints: List[Fingerprint] = []
    trace_steps: List[WinnowingWindowStep] = []
    last_selected_pos: Optional[int] = None
    window_counter = 0

    for run in _split_contiguous_kgram_runs(kgrams):
        m = len(run)
        if m == 0:
            continue

        # Short contiguous run with fewer than `w` k-grams: emit the single rightmost minimum
        # so short valid documents (k <= len < k + w - 1) still yield a representative fingerprint.
        if m < window_size:
            best_idx = 0
            for idx in range(1, m):
                if run[idx].hash_value <= run[best_idx].hash_value:
                    best_idx = idx
            chosen = run[best_idx]
            newly_emitted = chosen.position != last_selected_pos
            if newly_emitted:
                fingerprints.append(
                    Fingerprint(
                        hash_value=chosen.hash_value,
                        position=chosen.position,
                        words=chosen.words,
                    )
                )
                last_selected_pos = chosen.position
            trace_steps.append(
                WinnowingWindowStep(
                    window_index=window_counter,
                    start_kgram_pos=run[0].position,
                    end_kgram_pos=run[-1].position,
                    selected_position=chosen.position,
                    selected_hash=chosen.hash_value,
                    newly_emitted=newly_emitted,
                )
            )
            window_counter += 1
            continue

        # Monotonic deque of indices in `run`
        dq: Deque[int] = deque()

        for i in range(m):
            current_hash = run[i].hash_value

            # Pop elements >= current_hash from the right so equal minimums pick the RIGHTMOST one
            while dq and run[dq[-1]].hash_value >= current_hash:
                dq.pop()
            dq.append(i)

            # Evict front if it has moved out of the current sliding window [i - w + 1, i]
            window_left = i - window_size + 1
            while dq and dq[0] < window_left:
                dq.popleft()

            # Once the first full window of size `w` is formed, record its minimum
            if i >= window_size - 1:
                chosen = run[dq[0]]
                newly_emitted = chosen.position != last_selected_pos
                if newly_emitted:
                    fingerprints.append(
                        Fingerprint(
                            hash_value=chosen.hash_value,
                            position=chosen.position,
                            words=chosen.words,
                        )
                    )
                    last_selected_pos = chosen.position
                trace_steps.append(
                    WinnowingWindowStep(
                        window_index=window_counter,
                        start_kgram_pos=run[window_left].position,
                        end_kgram_pos=run[i].position,
                        selected_position=chosen.position,
                        selected_hash=chosen.hash_value,
                        newly_emitted=newly_emitted,
                    )
                )
                window_counter += 1

    return fingerprints, trace_steps


def winnow(
    kgrams: Sequence[KGramHash],
    window_size: int = DEFAULT_WINDOW_SIZE,
) -> List[Fingerprint]:
    """Select document fingerprints via Winnowing in O(n) time."""
    fingerprints, _ = winnow_with_trace(kgrams, window_size=window_size)
    return fingerprints
