"""Deterministic polynomial rolling hash (Rabin-Karp) over word-level k-grams.

Implements:
- Deterministic word hashing (independent of Python's randomized hash seed).
- Initial k-gram window hash in O(k).
- Subsequent rolling window hash updates in O(1) modular arithmetic.
- Direct k-gram hash recomputation helper for testing equivalence.
- Exact token-sequence verification to reject hash collisions.
"""

from __future__ import annotations

from dataclasses import dataclass
from typing import List, Sequence, Tuple

from app.algorithms.tokenizer import Token

# Large 61-bit Mersenne prime (2^61 - 1): fits safely in signed 64-bit SQLite INTEGER
# while minimizing accidental hash collisions across large document corpora.
DEFAULT_MOD: int = (1 << 61) - 1  # 2305843009213693951
DEFAULT_WORD_BASE: int = 131
DEFAULT_KGRAM_BASE: int = 1_000_003
DEFAULT_K: int = 5


@dataclass(frozen=True)
class KGramHash:
    """Hashed word-level k-gram anchored at its starting token index."""

    position: int  # Starting token index in the document's Token list
    hash_value: int
    words: Tuple[str, ...]

    def to_dict(self) -> dict:
        return {
            "position": self.position,
            "hash_value": str(self.hash_value),
            "hash_hex": f"0x{self.hash_value:016x}",
            "words": list(self.words),
            "kgram_text": " ".join(self.words),
        }


def deterministic_word_hash(
    word: str,
    base: int = DEFAULT_WORD_BASE,
    mod: int = DEFAULT_MOD,
) -> int:
    """Compute a deterministic polynomial hash for a normalized word.

    Maps every non-empty word into [1, mod - 1] so zero-value ambiguity cannot occur.
    """
    h = 0
    for ch in word:
        h = (h * base + ord(ch) + 1) % mod
    return h if h != 0 else 1


def compute_kgram_hash_direct(
    words: Sequence[str],
    base: int = DEFAULT_KGRAM_BASE,
    mod: int = DEFAULT_MOD,
    word_base: int = DEFAULT_WORD_BASE,
) -> int:
    """Directly compute the polynomial hash of a k-gram from scratch in O(k).

    H(w_0, ..., w_{k-1}) = (sum_{j=0}^{k-1} hash(w_j) * base^{k-1-j}) mod mod
    """
    h = 0
    for w in words:
        wh = deterministic_word_hash(w, base=word_base, mod=mod)
        h = (h * base + wh) % mod
    return h


def compute_rolling_hashes(
    tokens: Sequence[Token],
    k: int = DEFAULT_K,
    base: int = DEFAULT_KGRAM_BASE,
    mod: int = DEFAULT_MOD,
    word_base: int = DEFAULT_WORD_BASE,
    eligible_only: bool = True,
) -> List[KGramHash]:
    """Compute word-level k-gram hashes using O(1)-per-step Rabin-Karp rolling updates.

    When `eligible_only=True`, k-grams that span any ineligible token (e.g., excluded
    quotes or bibliography tokens) are skipped without joining tokens across the gap.
    """
    if k <= 0:
        raise ValueError("k-gram size k must be a positive integer.")

    n = len(tokens)
    if n < k:
        return []

    results: List[KGramHash] = []
    high_pow = pow(base, k - 1, mod)

    # Process maximal contiguous runs of eligible tokens so excluded spans never
    # create artificial k-grams across boundaries.
    run_start = 0
    while run_start < n:
        if eligible_only and not tokens[run_start].eligible:
            run_start += 1
            continue

        run_end = run_start
        while run_end < n and (not eligible_only or tokens[run_end].eligible):
            run_end += 1

        run_len = run_end - run_start
        if run_len >= k:
            word_hashes = [
                deterministic_word_hash(tokens[i].normalized, base=word_base, mod=mod)
                for i in range(run_start, run_end)
            ]

            # Initial window hash: O(k)
            current_hash = 0
            for j in range(k):
                current_hash = (current_hash * base + word_hashes[j]) % mod

            first_pos = tokens[run_start].index
            first_words = tuple(tokens[run_start + j].normalized for j in range(k))
            results.append(KGramHash(position=first_pos, hash_value=current_hash, words=first_words))

            # Subsequent rolling updates: O(1) modular arithmetic per window
            for offset in range(1, run_len - k + 1):
                outgoing = word_hashes[offset - 1]
                incoming = word_hashes[offset + k - 1]
                # Remove leading term, shift left by `base`, add trailing term
                current_hash = ((current_hash - outgoing * high_pow) * base + incoming) % mod

                pos = tokens[run_start + offset].index
                gram_words = tuple(tokens[run_start + offset + j].normalized for j in range(k))
                results.append(KGramHash(position=pos, hash_value=current_hash, words=gram_words))

        run_start = run_end

    return results


def verify_kgram_match(
    query_tokens: Sequence[Token],
    query_pos: int,
    source_tokens: Sequence[Token],
    source_pos: int,
    k: int = DEFAULT_K,
) -> bool:
    """Explicitly verify token-for-token equality for a candidate k-gram hash match.

    Eliminates false positives caused by hash collisions.
    """
    if query_pos < 0 or source_pos < 0:
        return False
    if query_pos + k > len(query_tokens) or source_pos + k > len(source_tokens):
        return False

    for offset in range(k):
        qt = query_tokens[query_pos + offset]
        st = source_tokens[source_pos + offset]
        if not qt.eligible or not st.eligible:
            return False
        if qt.normalized != st.normalized:
            return False
    return True
