"""Pydantic request and response schemas for ScholarTrace API."""

from __future__ import annotations

from typing import Any, Dict, List, Optional

from pydantic import BaseModel, Field


class PaperMetadataResponse(BaseModel):
    id: str
    title: str
    authors: List[str]
    year: Optional[int] = None
    doi: Optional[str] = None
    source_url: Optional[str] = None
    license: Optional[str] = None
    source_type: str
    file_format: str
    original_filename: Optional[str] = None
    page_count: int
    token_count: int
    fingerprint_count: int
    indexed: bool
    created_at: str


class ReferenceListResponse(BaseModel):
    total: int
    papers: List[PaperMetadataResponse]


class ReferenceImportRequest(BaseModel):
    identifier_or_url: str = Field(
        ...,
        min_length=3,
        max_length=500,
        description="arXiv identifier (e.g. '1706.03762') or supported https://arxiv.org URL.",
    )


class AlgorithmTraceRequest(BaseModel):
    text: str = Field(..., min_length=1, max_length=15000)
    k: int = Field(default=5, ge=2, le=12)
    w: int = Field(default=4, ge=1, le=12)
    min_passage_length: int = Field(default=8, ge=3, le=50)
    enable_lcs: bool = True
    exclude_bibliography: bool = False
    exclude_quotes: bool = False


class StatsResponse(BaseModel):
    total_papers: int
    real_academic_papers: int
    uploaded_references: int
    synthetic_demo_papers: int
    total_tokens_indexed: int
    unique_fingerprints: int
    total_fingerprint_postings: int
    saved_reports_count: int
    default_k: int
    default_w: int
    default_min_passage_length: int


class HealthResponse(BaseModel):
    status: str
    service: str
    version: str
    indexed_papers: int
    unique_fingerprints: int


class ReportSummaryItem(BaseModel):
    id: str
    submission_title: str
    submission_format: str
    overall_similarity: float
    exact_similarity: float
    additional_approx_similarity: float
    source_count: int
    created_at: str


class DeleteResponse(BaseModel):
    deleted: bool
    id: str
    message: str


class ErrorDetail(BaseModel):
    detail: str
    metadata: Optional[Dict[str, Any]] = None
