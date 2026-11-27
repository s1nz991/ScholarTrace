"""Fingerprint-based inverted index using hash tables.

Maps:
    fingerprint_hash (int) -> list[Posting(doc_id, position)]

Supports:
- Document insertion and removal without scanning the entire index.
- O(1) average-case fingerprint lookup.
- Candidate document retrieval avoiding brute-force pairwise comparisons.
- Frequency filtering to prevent uncontrolled candidate blowup on repetitive
  text or corpus-wide boilerplate, while reporting filtering metrics.
- SQLite persistence and full index rebuilding.
"""

from __future__ import annotations

import sqlite3
from collections import defaultdict
from dataclasses import dataclass, field
from typing import Dict, Iterable, List, Mapping, Sequence, Set, Tuple

from app.algorithms.winnowing import Fingerprint

DEFAULT_MAX_POSTINGS_PER_DOC_FP: int = 25
DEFAULT_MAX_TOTAL_POSTINGS_PER_FP: int = 1000
DEFAULT_MAX_DOC_FREQ_RATIO: float = 0.85
DEFAULT_MIN_DOCS_FOR_DF_FILTER: int = 10


@dataclass(frozen=True)
class Posting:
    """Single occurrence of a fingerprint in an indexed reference document."""

    doc_id: str
    position: int

    def to_dict(self) -> dict:
        return {"doc_id": self.doc_id, "position": self.position}


@dataclass(frozen=True)
class AnchorMatch:
    """Candidate match linking a query fingerprint position to a reference document position."""

    doc_id: str
    query_pos: int
    source_pos: int
    hash_value: int

    def to_dict(self) -> dict:
        return {
            "doc_id": self.doc_id,
            "query_pos": self.query_pos,
            "source_pos": self.source_pos,
            "hash_value": str(self.hash_value),
            "hash_hex": f"0x{self.hash_value:016x}",
        }


@dataclass
class CandidateRetrievalResult:
    """Structured output of an inverted-index candidate lookup."""

    candidates_by_doc: Dict[str, List[AnchorMatch]] = field(default_factory=dict)
    total_query_fingerprints: int = 0
    matched_query_fingerprints: int = 0
    filtered_noisy_fingerprints: int = 0
    total_candidate_anchors: int = 0
    total_indexed_docs: int = 0
    lookup_trace: List[dict] = field(default_factory=list)


class FingerprintInvertedIndex:
    """In-memory hash-table inverted index backed by SQLite persistence."""

    def __init__(
        self,
        max_postings_per_doc_fp: int = DEFAULT_MAX_POSTINGS_PER_DOC_FP,
        max_total_postings_per_fp: int = DEFAULT_MAX_TOTAL_POSTINGS_PER_FP,
        max_doc_freq_ratio: float = DEFAULT_MAX_DOC_FREQ_RATIO,
        min_docs_for_df_filter: int = DEFAULT_MIN_DOCS_FOR_DF_FILTER,
    ) -> None:
        self.max_postings_per_doc_fp = max_postings_per_doc_fp
        self.max_total_postings_per_fp = max_total_postings_per_fp
        self.max_doc_freq_ratio = max_doc_freq_ratio
        self.min_docs_for_df_filter = min_docs_for_df_filter

        # Primary inverted index: fingerprint_hash -> list[Posting]
        self._index: Dict[int, List[Posting]] = defaultdict(list)
        # Reverse lookup: doc_id -> set of fingerprint_hashes belonging to doc_id
        self._doc_fingerprints: Dict[str, Set[int]] = {}
        # Exact count of stored postings per document
        self._doc_posting_counts: Dict[str, int] = {}

    @property
    def document_count(self) -> int:
        return len(self._doc_fingerprints)

    @property
    def unique_fingerprint_count(self) -> int:
        return len(self._index)

    @property
    def total_posting_count(self) -> int:
        return sum(self._doc_posting_counts.values())

    def has_document(self, doc_id: str) -> bool:
        return doc_id in self._doc_fingerprints

    def get_document_ids(self) -> List[str]:
        return list(self._doc_fingerprints.keys())

    def insert_document(self, doc_id: str, fingerprints: Sequence[Fingerprint]) -> int:
        """Insert (or replace) a document's fingerprints into the inverted index.

        Per-document occurrences of the same fingerprint are capped at
        `max_postings_per_doc_fp` to prevent repetitive text (e.g., boilerplate tables
        or repeated words) from causing quadratic candidate expansion.
        """
        if doc_id in self._doc_fingerprints:
            self.remove_document(doc_id)

        fp_set: Set[int] = set()
        per_fp_counts: Dict[int, int] = defaultdict(int)
        inserted = 0

        for fp in fingerprints:
            if per_fp_counts[fp.hash_value] >= self.max_postings_per_doc_fp:
                continue
            self._index[fp.hash_value].append(Posting(doc_id=doc_id, position=fp.position))
            fp_set.add(fp.hash_value)
            per_fp_counts[fp.hash_value] += 1
            inserted += 1

        self._doc_fingerprints[doc_id] = fp_set
        self._doc_posting_counts[doc_id] = inserted
        return inserted

    def remove_document(self, doc_id: str) -> bool:
        """Remove a document and all of its postings in O(F_doc * avg_posting_len)."""
        fp_hashes = self._doc_fingerprints.pop(doc_id, None)
        self._doc_posting_counts.pop(doc_id, None)
        if fp_hashes is None:
            return False

        for fp_hash in fp_hashes:
            postings = self._index.get(fp_hash)
            if not postings:
                continue
            remaining = [p for p in postings if p.doc_id != doc_id]
            if remaining:
                self._index[fp_hash] = remaining
            else:
                del self._index[fp_hash]
        return True

    def clear(self) -> None:
        self._index.clear()
        self._doc_fingerprints.clear()
        self._doc_posting_counts.clear()

    def lookup(self, fingerprint_hash: int) -> List[Posting]:
        """O(1) average-case lookup of all postings for a fingerprint hash."""
        return list(self._index.get(fingerprint_hash, ()))

    def is_noisy_fingerprint(self, postings: Sequence[Posting]) -> bool:
        """Determine whether a fingerprint is overly frequent and should be filtered.

        Filtering policy (trade-off documented in DSA_CONCEPTS.md):
        1. If total postings exceed `max_total_postings_per_fp`, skip to bound lookup cost.
        2. When the corpus has at least `min_docs_for_df_filter` documents (default 10),
           skip fingerprints appearing in more than `max_doc_freq_ratio` (default 85%)
           of all indexed documents (e.g., universal license footers).
        Small corpora (< 10 docs) are never document-frequency filtered so unit tests
        and small evaluations retain 100% recall.
        """
        if len(postings) > self.max_total_postings_per_fp:
            return True
        num_docs = self.document_count
        if num_docs >= self.min_docs_for_df_filter:
            distinct_docs = len({p.doc_id for p in postings})
            if (distinct_docs / num_docs) > self.max_doc_freq_ratio:
                return True
        return False

    def retrieve_candidates(
        self,
        query_fingerprints: Sequence[Fingerprint],
        exclude_doc_ids: Set[str] | None = None,
        record_trace: bool = False,
        trace_limit: int = 80,
    ) -> CandidateRetrievalResult:
        """Retrieve candidate reference documents and anchor matches for query fingerprints."""
        result = CandidateRetrievalResult(
            total_query_fingerprints=len(query_fingerprints),
            total_indexed_docs=self.document_count,
        )
        excluded = exclude_doc_ids or set()
        query_fp_counts: Dict[int, int] = defaultdict(int)

        for fp in query_fingerprints:
            # Cap query-side repetition of identical fingerprints as well
            if query_fp_counts[fp.hash_value] >= self.max_postings_per_doc_fp:
                result.filtered_noisy_fingerprints += 1
                continue
            query_fp_counts[fp.hash_value] += 1

            postings = self._index.get(fp.hash_value)
            if not postings:
                if record_trace and len(result.lookup_trace) < trace_limit:
                    result.lookup_trace.append(
                        {
                            "query_pos": fp.position,
                            "hash_hex": f"0x{fp.hash_value:016x}",
                            "kgram_text": " ".join(fp.words),
                            "hit_count": 0,
                            "filtered": False,
                            "hits": [],
                        }
                    )
                continue

            if self.is_noisy_fingerprint(postings):
                result.filtered_noisy_fingerprints += 1
                if record_trace and len(result.lookup_trace) < trace_limit:
                    result.lookup_trace.append(
                        {
                            "query_pos": fp.position,
                            "hash_hex": f"0x{fp.hash_value:016x}",
                            "kgram_text": " ".join(fp.words),
                            "hit_count": len(postings),
                            "filtered": True,
                            "hits": [],
                        }
                    )
                continue

            matched_any = False
            trace_hits: List[dict] = []
            for posting in postings:
                if posting.doc_id in excluded:
                    continue
                matched_any = True
                anchor = AnchorMatch(
                    doc_id=posting.doc_id,
                    query_pos=fp.position,
                    source_pos=posting.position,
                    hash_value=fp.hash_value,
                )
                result.candidates_by_doc.setdefault(posting.doc_id, []).append(anchor)
                result.total_candidate_anchors += 1
                if record_trace and len(trace_hits) < 10:
                    trace_hits.append({"doc_id": posting.doc_id, "source_pos": posting.position})

            if matched_any:
                result.matched_query_fingerprints += 1

            if record_trace and len(result.lookup_trace) < trace_limit:
                result.lookup_trace.append(
                    {
                        "query_pos": fp.position,
                        "hash_hex": f"0x{fp.hash_value:016x}",
                        "kgram_text": " ".join(fp.words),
                        "hit_count": len(trace_hits),
                        "filtered": False,
                        "hits": trace_hits,
                    }
                )

        return result

    def rebuild(self, docs_fingerprints: Mapping[str, Sequence[Fingerprint]]) -> Tuple[int, int]:
        """Rebuild the entire inverted index from a mapping of doc_id -> fingerprints."""
        self.clear()
        total_inserted = 0
        for doc_id, fps in docs_fingerprints.items():
            total_inserted += self.insert_document(doc_id, fps)
        return self.document_count, total_inserted

    def save_to_sqlite(self, conn: sqlite3.Connection) -> None:
        """Persist the complete inverted index into SQLite `fingerprints` table."""
        cur = conn.cursor()
        cur.execute("DELETE FROM fingerprints")
        rows: List[Tuple[int, str, int]] = []
        for fp_hash, postings in self._index.items():
            for p in postings:
                rows.append((fp_hash, p.doc_id, p.position))
        cur.executemany(
            "INSERT INTO fingerprints (fingerprint_hash, doc_id, token_position) VALUES (?, ?, ?)",
            rows,
        )
        conn.commit()

    def load_from_sqlite(self, conn: sqlite3.Connection) -> Tuple[int, int]:
        """Load persisted inverted index entries from SQLite into memory."""
        self.clear()
        cur = conn.cursor()
        # Ensure every indexed paper appears in _doc_fingerprints even if it had 0 fingerprints
        cur.execute("SELECT id FROM papers WHERE indexed = 1")
        for (doc_id,) in cur.fetchall():
            self._doc_fingerprints[doc_id] = set()
            self._doc_posting_counts[doc_id] = 0

        cur.execute("SELECT fingerprint_hash, doc_id, token_position FROM fingerprints")
        total = 0
        for fp_hash, doc_id, pos in cur.fetchall():
            self._index[int(fp_hash)].append(Posting(doc_id=doc_id, position=int(pos)))
            self._doc_fingerprints.setdefault(doc_id, set()).add(int(fp_hash))
            self._doc_posting_counts[doc_id] = self._doc_posting_counts.get(doc_id, 0) + 1
            total += 1
        return self.document_count, total

    def iter_all_postings(self) -> Iterable[Tuple[int, Posting]]:
        for fp_hash, postings in self._index.items():
            for p in postings:
                yield fp_hash, p
