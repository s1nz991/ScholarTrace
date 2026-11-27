"""Similarity report generation, multi-source highlight segmentation, and persistence."""

from __future__ import annotations

import json
import uuid
from datetime import datetime, timezone
from pathlib import Path
from typing import Dict, List, Optional, Sequence

from app.algorithms.merge_sort import merge_sort
from app.algorithms.similarity import SimilarityAnalysisResult
from app.algorithms.tokenizer import TokenizedDocument
from app.database import get_connection

ACADEMIC_INTEGRITY_DISCLAIMER = (
    "Similarity scores measure textual overlap against papers indexed in this local ScholarTrace "
    "repository. High textual similarity can include properly cited definitions, formulas, standard "
    "methodology phrasing, or quoted text, and must NOT be interpreted as definitive evidence of plagiarism."
)


def _build_highlight_segments(
    full_text: str,
    enriched_passages: Sequence[dict],
) -> List[dict]:
    """Partition `full_text` into disjoint character segments tagged with all covering passage IDs.

    Sweep-line algorithm in O(P log P + S):
    - Every passage contributes a start event (query_char_start) and end event (query_char_end).
    - Produces contiguous non-overlapping segments so the React frontend can render
      exact color-coded highlights and inspect ALL sources when multiple papers match
      the same passage.
    """
    text_len = len(full_text)
    if text_len == 0:
        return []

    if not enriched_passages:
        return [
            {
                "start": 0,
                "end": text_len,
                "text": full_text,
                "passage_ids": [],
                "primary_passage_id": None,
                "primary_match_type": None,
                "primary_color_index": None,
                "source_count": 0,
            }
        ]

    # Collect unique boundary points
    points = {0, text_len}
    passage_map: Dict[str, dict] = {}
    for p in enriched_passages:
        s = max(0, min(text_len, int(p["query_char_start"])))
        e = max(s, min(text_len, int(p["query_char_end"])))
        if e > s:
            points.add(s)
            points.add(e)
            passage_map[p["passage_id"]] = p

    sorted_points = merge_sort(list(points))
    segments: List[dict] = []

    for idx in range(len(sorted_points) - 1):
        seg_s = sorted_points[idx]
        seg_e = sorted_points[idx + 1]
        if seg_e <= seg_s:
            continue

        covering: List[dict] = []
        for p in enriched_passages:
            if p["query_char_start"] <= seg_s and seg_e <= p["query_char_end"]:
                covering.append(p)

        # Prefer exact matches over modified matches, then highest-ranked source (lowest rank)
        covering = merge_sort(
            covering,
            key=lambda p: (0 if p["match_type"] == "exact" else 1, p["source_rank"], p["passage_id"]),
        )
        primary = covering[0] if covering else None
        distinct_sources = len({p["doc_id"] for p in covering})

        segments.append(
            {
                "start": seg_s,
                "end": seg_e,
                "text": full_text[seg_s:seg_e],
                "passage_ids": [p["passage_id"] for p in covering],
                "primary_passage_id": primary["passage_id"] if primary else None,
                "primary_match_type": primary["match_type"] if primary else None,
                "primary_color_index": primary["color_index"] if primary else None,
                "source_count": distinct_sources,
            }
        )

    return segments


class ReportService:
    """Builds, persists, retrieves, and exports ScholarTrace similarity reports."""

    def __init__(self, db_path: Optional[Path] = None) -> None:
        self.db_path = db_path

    def create_and_save_report(
        self,
        submission_title: str,
        submission_format: str,
        query_doc: TokenizedDocument,
        analysis: SimilarityAnalysisResult,
        paper_metadata_map: Dict[str, dict],
    ) -> dict:
        report_id = f"rep_{uuid.uuid4().hex[:12]}"
        created_at = datetime.now(timezone.utc).isoformat()

        # Assign deterministic rank (1-based) and color index (0..7) to each ranked source
        source_rank_map: Dict[str, int] = {}
        source_color_map: Dict[str, int] = {}
        ranked_sources_out: List[dict] = []

        for idx, src in enumerate(analysis.ranked_sources):
            rank = idx + 1
            color_index = idx % 8
            source_rank_map[src.doc_id] = rank
            source_color_map[src.doc_id] = color_index
            meta = paper_metadata_map.get(src.doc_id, {})

            ranked_sources_out.append(
                {
                    "rank": rank,
                    "color_index": color_index,
                    "doc_id": src.doc_id,
                    "title": meta.get("title", src.doc_id),
                    "authors": meta.get("authors", []),
                    "year": meta.get("year"),
                    "doi": meta.get("doi"),
                    "source_url": meta.get("source_url"),
                    "license": meta.get("license"),
                    "source_type": meta.get("source_type", "uploaded_reference"),
                    "exact_matched_tokens": src.exact_matched_tokens,
                    "additional_approx_tokens": src.additional_approx_tokens,
                    "total_matched_tokens": src.total_matched_tokens,
                    "exact_similarity_percent": src.exact_similarity_percent,
                    "additional_approx_percent": src.additional_approx_percent,
                    "total_similarity_percent": src.total_similarity_percent,
                    "exact_passage_count": src.exact_passage_count,
                    "modified_passage_count": src.modified_passage_count,
                    "rejected_collisions": src.rejected_collisions,
                }
            )

        enriched_passages: List[dict] = []
        for idx, passage in enumerate(analysis.all_passages):
            meta = paper_metadata_map.get(passage.doc_id, {})
            p_dict = passage.to_dict()
            p_dict.update(
                {
                    "passage_id": f"m_{idx + 1}",
                    "source_rank": source_rank_map.get(passage.doc_id, 999),
                    "color_index": source_color_map.get(passage.doc_id, 0),
                    "paper_title": meta.get("title", passage.doc_id),
                    "authors": meta.get("authors", []),
                    "year": meta.get("year"),
                    "doi": meta.get("doi"),
                    "source_url": meta.get("source_url"),
                    "source_type": meta.get("source_type", "uploaded_reference"),
                }
            )
            enriched_passages.append(p_dict)

        highlight_segments = _build_highlight_segments(query_doc.full_text, enriched_passages)

        report = {
            "report_id": report_id,
            "created_at": created_at,
            "submission_title": submission_title,
            "submission_format": submission_format,
            "page_count": len(query_doc.page_spans),
            "disclaimer": ACADEMIC_INTEGRITY_DISCLAIMER,
            "highlighting_note": (
                "Highlights are mapped onto extracted document text using tracked token character offsets "
                "and page numbers (not original PDF canvas coordinate overlays)."
            ),
            "summary": {
                "overall_similarity_percent": analysis.overall_similarity_percent,
                "exact_similarity_percent": analysis.exact_similarity_percent,
                "additional_approx_similarity_percent": analysis.additional_approx_similarity_percent,
                "matching_sources_count": len(ranked_sources_out),
                "exact_passage_count": sum(1 for p in enriched_passages if p["match_type"] == "exact"),
                "modified_passage_count": sum(
                    1 for p in enriched_passages if p["match_type"] == "potential_modified"
                ),
                "total_query_tokens": analysis.total_query_tokens,
                "eligible_query_tokens": analysis.eligible_query_tokens,
                "excluded_bibliography_tokens": analysis.excluded_bibliography_tokens,
                "excluded_quote_tokens": analysis.excluded_quote_tokens,
                "unique_exact_matched_tokens": analysis.unique_exact_matched_tokens,
                "unique_additional_approx_tokens": analysis.unique_additional_approx_tokens,
                "unique_total_matched_tokens": analysis.unique_total_matched_tokens,
                "formula": "unique_matched_eligible_query_tokens / total_eligible_query_tokens * 100",
                "denominator_note": (
                    f"Denominator is {analysis.eligible_query_tokens} eligible normalized words "
                    f"(out of {analysis.total_query_tokens} total tokens)."
                ),
            },
            "exclusions": {
                "exclude_bibliography": analysis.config.exclude_bibliography,
                "exclude_quotes": analysis.config.exclude_quotes,
                "excluded_bibliography_tokens": analysis.excluded_bibliography_tokens,
                "excluded_quote_tokens": analysis.excluded_quote_tokens,
            },
            "algorithm_metrics": {
                "k": analysis.config.k,
                "w": analysis.config.w,
                "min_passage_length": analysis.config.min_passage_length,
                "enable_lcs": analysis.config.enable_lcs,
                "query_fingerprint_count": analysis.query_fingerprint_count,
                "candidate_doc_count": analysis.candidate_doc_count,
                "total_indexed_docs": analysis.total_indexed_docs,
                "filtered_noisy_fingerprints": analysis.filtered_noisy_fingerprints,
                "total_rejected_collisions": analysis.total_rejected_collisions,
                "execution_time_ms": analysis.execution_time_ms,
                "merged_exact_intervals": [iv.to_dict() for iv in analysis.merged_exact_intervals],
                "additional_approx_intervals": [iv.to_dict() for iv in analysis.additional_approx_intervals],
            },
            "ranked_sources": ranked_sources_out,
            "passages": enriched_passages,
            "submitted_text": query_doc.full_text,
            "page_spans": [
                {"page": p, "char_start": s, "char_end": e} for p, s, e in query_doc.page_spans
            ],
            "highlight_segments": highlight_segments,
        }

        conn = get_connection(self.db_path)
        try:
            conn.execute(
                """
                INSERT INTO reports (
                    id, submission_title, submission_format, overall_similarity,
                    exact_similarity, additional_approx_similarity, source_count,
                    created_at, report_json
                ) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)
                """,
                (
                    report_id,
                    submission_title,
                    submission_format,
                    analysis.overall_similarity_percent,
                    analysis.exact_similarity_percent,
                    analysis.additional_approx_similarity_percent,
                    len(ranked_sources_out),
                    created_at,
                    json.dumps(report),
                ),
            )
            conn.commit()
        finally:
            conn.close()

        return report

    def get_report(self, report_id: str) -> Optional[dict]:
        conn = get_connection(self.db_path)
        try:
            row = conn.execute("SELECT report_json FROM reports WHERE id = ?", (report_id,)).fetchone()
            if row is None:
                return None
            return json.loads(row["report_json"])
        finally:
            conn.close()

    def list_recent_reports(self, limit: int = 20) -> List[dict]:
        conn = get_connection(self.db_path)
        try:
            rows = conn.execute(
                """
                SELECT id, submission_title, submission_format, overall_similarity,
                       exact_similarity, additional_approx_similarity, source_count, created_at
                FROM reports
                ORDER BY created_at DESC
                LIMIT ?
                """,
                (limit,),
            ).fetchall()
            return [dict(r) for r in rows]
        finally:
            conn.close()
