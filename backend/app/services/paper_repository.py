"""Persistent academic paper repository synchronized with the inverted index."""

from __future__ import annotations

import json
import threading
import uuid
from datetime import datetime, timezone
from pathlib import Path
from typing import Dict, List, Optional, Sequence, Tuple

from app.algorithms.inverted_index import FingerprintInvertedIndex
from app.algorithms.rolling_hash import DEFAULT_K, compute_rolling_hashes
from app.algorithms.tokenizer import TokenizedDocument, tokenize_pages
from app.algorithms.winnowing import DEFAULT_WINDOW_SIZE, winnow
from app.database import get_connection, init_db


class PaperRepository:
    """Manages SQLite persistence, tokenized caches, and the fingerprint inverted index."""

    def __init__(
        self,
        db_path: Optional[Path] = None,
        k: int = DEFAULT_K,
        w: int = DEFAULT_WINDOW_SIZE,
    ) -> None:
        self.db_path = db_path
        self.k = k
        self.w = w
        self.index = FingerprintInvertedIndex()
        self._tokenized_cache: Dict[str, TokenizedDocument] = {}
        self._metadata_cache: Dict[str, dict] = {}
        self._lock = threading.RLock()

    def initialize(self) -> None:
        """Initialize SQLite schema and recover persisted papers and inverted index into memory."""
        with self._lock:
            init_db(self.db_path)
            self._load_all_from_db()

    def _row_to_metadata(self, row) -> dict:
        authors = json.loads(row["authors_json"]) if row["authors_json"] else []
        return {
            "id": row["id"],
            "title": row["title"],
            "authors": authors,
            "year": row["year"],
            "doi": row["doi"],
            "source_url": row["source_url"],
            "license": row["license"],
            "source_type": row["source_type"],
            "file_format": row["file_format"],
            "original_filename": row["original_filename"],
            "page_count": row["page_count"],
            "token_count": row["token_count"],
            "fingerprint_count": row["fingerprint_count"],
            "indexed": bool(row["indexed"]),
            "created_at": row["created_at"],
        }

    def _reconstruct_tokenized_doc(self, doc_id: str, full_text: str, page_spans_json: str) -> TokenizedDocument:
        """Reconstruct a TokenizedDocument from persisted canonical text and page spans."""
        raw_spans = json.loads(page_spans_json) if page_spans_json else [[1, 0, len(full_text)]]
        pages: List[Tuple[int, str]] = [
            (int(p_num), full_text[int(start) : int(end)]) for p_num, start, end in raw_spans
        ]
        return tokenize_pages(pages=pages, doc_id=doc_id, exclude_bibliography=False, exclude_quotes=False)

    def _load_all_from_db(self) -> None:
        """Load persisted papers and fingerprints from SQLite on startup (index recovery)."""
        conn = get_connection(self.db_path)
        try:
            self._tokenized_cache.clear()
            self._metadata_cache.clear()
            rows = conn.execute("SELECT * FROM papers ORDER BY created_at DESC").fetchall()
            for row in rows:
                doc_id = row["id"]
                self._metadata_cache[doc_id] = self._row_to_metadata(row)
                if row["indexed"]:
                    self._tokenized_cache[doc_id] = self._reconstruct_tokenized_doc(
                        doc_id=doc_id,
                        full_text=row["full_text"],
                        page_spans_json=row["page_spans_json"],
                    )
            self.index.load_from_sqlite(conn)
        finally:
            conn.close()

    def add_paper(
        self,
        title: str,
        authors: Sequence[str],
        pages: Sequence[Tuple[int, str]],
        file_format: str,
        source_type: str = "uploaded_reference",
        year: Optional[int] = None,
        doi: Optional[str] = None,
        source_url: Optional[str] = None,
        license_info: Optional[str] = None,
        original_filename: Optional[str] = None,
        stored_file_path: Optional[str] = None,
        paper_id: Optional[str] = None,
    ) -> dict:
        """Persist a reference paper, compute its fingerprints, and insert into the inverted index."""
        with self._lock:
            doc_id = paper_id or f"paper_{uuid.uuid4().hex[:12]}"
            tokenized = tokenize_pages(pages=pages, doc_id=doc_id, exclude_bibliography=False, exclude_quotes=False)
            if tokenized.total_tokens == 0:
                raise ValueError("Reference paper contains no extractable tokens.")

            kgrams = compute_rolling_hashes(tokenized.tokens, k=self.k, eligible_only=True)
            fingerprints = winnow(kgrams, window_size=self.w)

            created_at = datetime.now(timezone.utc).isoformat()
            clean_authors = [a.strip() for a in authors if a and a.strip()] or ["Unknown Author"]
            page_spans_json = json.dumps([[p, s, e] for p, s, e in tokenized.page_spans])

            conn = get_connection(self.db_path)
            try:
                conn.execute("DELETE FROM fingerprints WHERE doc_id = ?", (doc_id,))
                conn.execute("DELETE FROM papers WHERE id = ?", (doc_id,))
                conn.execute(
                    """
                    INSERT INTO papers (
                        id, title, authors_json, year, doi, source_url, license,
                        source_type, file_format, original_filename, stored_file_path,
                        page_count, token_count, fingerprint_count, full_text,
                        page_spans_json, indexed, created_at
                    ) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, 1, ?)
                    """,
                    (
                        doc_id,
                        title.strip(),
                        json.dumps(clean_authors),
                        year,
                        doi.strip() if doi else None,
                        source_url.strip() if source_url else None,
                        license_info.strip() if license_info else None,
                        source_type,
                        file_format,
                        original_filename,
                        stored_file_path,
                        len(pages),
                        tokenized.total_tokens,
                        len(fingerprints),
                        tokenized.full_text,
                        page_spans_json,
                        created_at,
                    ),
                )

                # Persist exact stored postings matching the inverted index cap
                inserted_count = self.index.insert_document(doc_id, fingerprints)
                stored_rows: List[Tuple[int, str, int]] = []
                # Retrieve postings just inserted for this doc
                per_fp: Dict[int, int] = {}
                for fp in fingerprints:
                    cnt = per_fp.get(fp.hash_value, 0)
                    if cnt >= self.index.max_postings_per_doc_fp:
                        continue
                    stored_rows.append((fp.hash_value, doc_id, fp.position))
                    per_fp[fp.hash_value] = cnt + 1

                conn.executemany(
                    "INSERT INTO fingerprints (fingerprint_hash, doc_id, token_position) VALUES (?, ?, ?)",
                    stored_rows,
                )
                conn.execute(
                    "UPDATE papers SET fingerprint_count = ? WHERE id = ?",
                    (inserted_count, doc_id),
                )
                conn.commit()
            except Exception:
                conn.rollback()
                self.index.remove_document(doc_id)
                raise
            finally:
                conn.close()

            meta = {
                "id": doc_id,
                "title": title.strip(),
                "authors": clean_authors,
                "year": year,
                "doi": doi.strip() if doi else None,
                "source_url": source_url.strip() if source_url else None,
                "license": license_info.strip() if license_info else None,
                "source_type": source_type,
                "file_format": file_format,
                "original_filename": original_filename,
                "page_count": len(pages),
                "token_count": tokenized.total_tokens,
                "fingerprint_count": inserted_count,
                "indexed": True,
                "created_at": created_at,
            }
            self._tokenized_cache[doc_id] = tokenized
            self._metadata_cache[doc_id] = meta
            return meta

    def remove_paper(self, doc_id: str) -> bool:
        """Delete a paper from SQLite (cascading fingerprints) and remove from inverted index."""
        with self._lock:
            conn = get_connection(self.db_path)
            try:
                row = conn.execute("SELECT stored_file_path FROM papers WHERE id = ?", (doc_id,)).fetchone()
                if row is None:
                    return False
                conn.execute("DELETE FROM fingerprints WHERE doc_id = ?", (doc_id,))
                conn.execute("DELETE FROM papers WHERE id = ?", (doc_id,))
                conn.commit()
            finally:
                conn.close()

            self.index.remove_document(doc_id)
            self._tokenized_cache.pop(doc_id, None)
            self._metadata_cache.pop(doc_id, None)
            return True

    def list_papers(self, search: Optional[str] = None) -> List[dict]:
        """List reference papers, optionally filtering by title, author, year, DOI, or source type."""
        with self._lock:
            papers = list(self._metadata_cache.values())
            if search and search.strip():
                q = search.strip().lower()
                papers = [
                    p
                    for p in papers
                    if q in p["title"].lower()
                    or any(q in a.lower() for a in p["authors"])
                    or (p["year"] is not None and q in str(p["year"]))
                    or (p["doi"] and q in p["doi"].lower())
                    or q in p["source_type"].lower()
                ]
            papers.sort(key=lambda p: p["created_at"], reverse=True)
            return papers

    def get_paper(self, doc_id: str) -> Optional[dict]:
        with self._lock:
            return self._metadata_cache.get(doc_id)

    def find_by_source_url(self, source_url: str) -> Optional[dict]:
        with self._lock:
            for meta in self._metadata_cache.values():
                if meta.get("source_url") == source_url:
                    return meta
            return None

    def get_tokenized_docs(self) -> Dict[str, TokenizedDocument]:
        with self._lock:
            return dict(self._tokenized_cache)

    def get_paper_titles(self) -> Dict[str, str]:
        with self._lock:
            return {doc_id: meta["title"] for doc_id, meta in self._metadata_cache.items()}

    def rebuild_index(self) -> Tuple[int, int]:
        """Recompute all fingerprints from persisted papers and rebuild the SQLite + memory index."""
        with self._lock:
            docs_fps = {}
            for doc_id, tok_doc in self._tokenized_cache.items():
                kgrams = compute_rolling_hashes(tok_doc.tokens, k=self.k, eligible_only=True)
                docs_fps[doc_id] = winnow(kgrams, window_size=self.w)

            doc_count, total_postings = self.index.rebuild(docs_fps)
            conn = get_connection(self.db_path)
            try:
                self.index.save_to_sqlite(conn)
                for doc_id in docs_fps:
                    cnt = self.index._doc_posting_counts.get(doc_id, 0)
                    conn.execute("UPDATE papers SET fingerprint_count = ? WHERE id = ?", (cnt, doc_id))
                    if doc_id in self._metadata_cache:
                        self._metadata_cache[doc_id]["fingerprint_count"] = cnt
                conn.commit()
            finally:
                conn.close()
            return doc_count, total_postings

    def get_stats(self) -> dict:
        with self._lock:
            papers = list(self._metadata_cache.values())
            conn = get_connection(self.db_path)
            try:
                report_count = conn.execute("SELECT COUNT(*) FROM reports").fetchone()[0]
            finally:
                conn.close()

            real_papers = sum(1 for p in papers if p["source_type"] == "arxiv_open_access")
            uploaded_refs = sum(1 for p in papers if p["source_type"] == "uploaded_reference")
            synthetic_demos = sum(1 for p in papers if p["source_type"] == "synthetic_demo")
            total_tokens = sum(p["token_count"] for p in papers)

            return {
                "total_papers": len(papers),
                "real_academic_papers": real_papers,
                "uploaded_references": uploaded_refs,
                "synthetic_demo_papers": synthetic_demos,
                "total_tokens_indexed": total_tokens,
                "unique_fingerprints": self.index.unique_fingerprint_count,
                "total_fingerprint_postings": self.index.total_posting_count,
                "saved_reports_count": int(report_count),
                "default_k": self.k,
                "default_w": self.w,
                "default_min_passage_length": 8,
            }
