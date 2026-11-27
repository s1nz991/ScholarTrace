"""FastAPI REST routes for ScholarTrace."""

from __future__ import annotations

import json
from pathlib import Path
from typing import List, Optional

from fastapi import APIRouter, File, Form, HTTPException, Query, Request, UploadFile
from fastapi.responses import JSONResponse, Response

from app.algorithms.similarity import (
    AnalysisConfig,
    analyze_document_against_index,
    trace_algorithm_pipeline,
)
from app.algorithms.tokenizer import tokenize_pages
from app.database import DEFAULT_DATA_DIR
from app.models.schemas import (
    AlgorithmTraceRequest,
    DeleteResponse,
    HealthResponse,
    PaperMetadataResponse,
    ReferenceImportRequest,
    ReferenceListResponse,
    ReportSummaryItem,
    StatsResponse,
)
from app.services.document_parser import (
    DocumentParseError,
    parse_pdf_bytes,
    parse_plain_text,
    parse_uploaded_file,
    save_uploaded_bytes,
)
from app.services.paper_importer import PaperImportError, fetch_arxiv_paper
from app.services.paper_repository import PaperRepository
from app.services.report_service import ReportService

router = APIRouter(prefix="/api", tags=["ScholarTrace API"])


def _get_repo(request: Request) -> PaperRepository:
    return request.app.state.repository


def _get_reports(request: Request) -> ReportService:
    return request.app.state.report_service


@router.get("/health", response_model=HealthResponse)
def health_check(request: Request) -> HealthResponse:
    repo = _get_repo(request)
    return HealthResponse(
        status="ok",
        service="ScholarTrace",
        version="1.0.0",
        indexed_papers=repo.index.document_count,
        unique_fingerprints=repo.index.unique_fingerprint_count,
    )


@router.get("/stats", response_model=StatsResponse)
def get_stats(request: Request) -> StatsResponse:
    repo = _get_repo(request)
    return StatsResponse(**repo.get_stats())


@router.get("/references", response_model=ReferenceListResponse)
def list_references(
    request: Request,
    search: Optional[str] = Query(default=None, max_length=200),
) -> ReferenceListResponse:
    repo = _get_repo(request)
    papers = repo.list_papers(search=search)
    return ReferenceListResponse(
        total=len(papers),
        papers=[PaperMetadataResponse(**p) for p in papers],
    )


@router.post("/references/upload", response_model=PaperMetadataResponse, status_code=201)
async def upload_reference(
    request: Request,
    file: UploadFile = File(...),
    title: Optional[str] = Form(default=None),
    authors: Optional[str] = Form(default=None),
    year: Optional[int] = Form(default=None),
    doi: Optional[str] = Form(default=None),
    source_url: Optional[str] = Form(default=None),
    license_info: Optional[str] = Form(default=None),
    source_type: str = Form(default="uploaded_reference"),
) -> PaperMetadataResponse:
    repo = _get_repo(request)
    content = await file.read()

    try:
        safe_name, parsed = parse_uploaded_file(file.filename or "reference.txt", content)
    except DocumentParseError as exc:
        raise HTTPException(status_code=400, detail=str(exc)) from exc

    resolved_title = (title or "").strip() or parsed.extracted_title or Path(safe_name).stem.replace("_", " ")
    if authors and authors.strip():
        resolved_authors = [a.strip() for a in authors.split(",") if a.strip()]
    elif parsed.extracted_authors:
        resolved_authors = parsed.extracted_authors
    else:
        resolved_authors = ["Unknown Author"]

    allowed_source_types = {"uploaded_reference", "arxiv_open_access", "synthetic_demo"}
    clean_source_type = source_type if source_type in allowed_source_types else "uploaded_reference"

    papers_dir = Path(getattr(request.app.state, "papers_dir", DEFAULT_DATA_DIR / "papers"))
    saved_path = save_uploaded_bytes(papers_dir, safe_name, content)

    try:
        meta = repo.add_paper(
            title=resolved_title,
            authors=resolved_authors,
            pages=parsed.pages,
            file_format=parsed.file_format,
            source_type=clean_source_type,
            year=year,
            doi=doi,
            source_url=source_url,
            license_info=license_info,
            original_filename=safe_name,
            stored_file_path=str(saved_path),
        )
    except ValueError as exc:
        raise HTTPException(status_code=400, detail=str(exc)) from exc

    return PaperMetadataResponse(**meta)


@router.post("/references/import", response_model=PaperMetadataResponse, status_code=201)
def import_reference(
    request: Request,
    payload: ReferenceImportRequest,
) -> PaperMetadataResponse:
    repo = _get_repo(request)
    try:
        imported = fetch_arxiv_paper(payload.identifier_or_url)
    except PaperImportError as exc:
        raise HTTPException(status_code=400, detail=str(exc)) from exc

    existing = repo.find_by_source_url(imported.source_url)
    if existing is not None:
        return PaperMetadataResponse(**existing)

    try:
        parsed = parse_pdf_bytes(imported.pdf_bytes)
    except DocumentParseError as exc:
        raise HTTPException(status_code=422, detail=f"Imported PDF could not be parsed: {exc}") from exc

    papers_dir = Path(getattr(request.app.state, "papers_dir", DEFAULT_DATA_DIR / "papers"))
    safe_pdf_name = f"arxiv_{imported.arxiv_id.replace('/', '_')}.pdf"
    saved_path = save_uploaded_bytes(papers_dir, safe_pdf_name, imported.pdf_bytes)

    meta = repo.add_paper(
        title=imported.title,
        authors=imported.authors,
        pages=parsed.pages,
        file_format="pdf",
        source_type="arxiv_open_access",
        year=imported.year,
        doi=imported.doi,
        source_url=imported.source_url,
        license_info=imported.license,
        original_filename=safe_pdf_name,
        stored_file_path=str(saved_path),
    )
    return PaperMetadataResponse(**meta)


@router.delete("/references/{paper_id}", response_model=DeleteResponse)
def delete_reference(request: Request, paper_id: str) -> DeleteResponse:
    repo = _get_repo(request)
    removed = repo.remove_paper(paper_id)
    if not removed:
        raise HTTPException(status_code=404, detail=f"Reference paper '{paper_id}' not found.")
    return DeleteResponse(
        deleted=True,
        id=paper_id,
        message="Reference paper and its inverted index entries were removed.",
    )


@router.post("/analyze")
async def analyze_submission(
    request: Request,
    file: Optional[UploadFile] = File(default=None),
    text: Optional[str] = Form(default=None),
    title: Optional[str] = Form(default=None),
    k: int = Form(default=5),
    w: int = Form(default=4),
    min_passage_length: int = Form(default=8),
    enable_lcs: bool = Form(default=True),
    exclude_bibliography: bool = Form(default=False),
    exclude_quotes: bool = Form(default=False),
) -> JSONResponse:
    repo = _get_repo(request)
    report_service = _get_reports(request)

    if k < 2 or k > 12:
        raise HTTPException(status_code=400, detail="Parameter k must be between 2 and 12.")
    if w < 1 or w > 12:
        raise HTTPException(status_code=400, detail="Parameter w must be between 1 and 12.")
    if min_passage_length < 3 or min_passage_length > 100:
        raise HTTPException(
            status_code=400, detail="Parameter min_passage_length must be between 3 and 100."
        )

    if file is None and (text is None or not text.strip()):
        raise HTTPException(
            status_code=400,
            detail="Provide either an uploaded file (PDF, DOCX, TXT) or pasted academic text.",
        )

    try:
        if file is not None and (file.filename or ""):
            content = await file.read()
            safe_name, parsed = parse_uploaded_file(file.filename, content)
            submission_title = (title or "").strip() or parsed.extracted_title or Path(safe_name).stem
        else:
            parsed = parse_plain_text(text or "")
            submission_title = (title or "").strip() or "Pasted Academic Submission"
    except DocumentParseError as exc:
        raise HTTPException(status_code=400, detail=str(exc)) from exc

    query_doc = tokenize_pages(
        pages=parsed.pages,
        doc_id="submission",
        exclude_bibliography=exclude_bibliography,
        exclude_quotes=exclude_quotes,
    )
    if query_doc.eligible_token_count == 0:
        raise HTTPException(
            status_code=400,
            detail="No eligible words remain after normalization and active exclusions.",
        )

    # Note: The persisted inverted index is built with repo.k and repo.w.
    # If caller requests custom k/w different from repo defaults, build a transient index on the fly.
    ref_docs = repo.get_tokenized_docs()
    if k == repo.k and w == repo.w:
        active_index = repo.index
    else:
        from app.algorithms.inverted_index import FingerprintInvertedIndex
        from app.algorithms.rolling_hash import compute_rolling_hashes
        from app.algorithms.winnowing import winnow

        active_index = FingerprintInvertedIndex()
        for doc_id, rdoc in ref_docs.items():
            rkgrams = compute_rolling_hashes(rdoc.tokens, k=k, eligible_only=True)
            active_index.insert_document(doc_id, winnow(rkgrams, window_size=w))

    cfg = AnalysisConfig(
        k=k,
        w=w,
        min_passage_length=min_passage_length,
        enable_lcs=enable_lcs,
        exclude_bibliography=exclude_bibliography,
        exclude_quotes=exclude_quotes,
    )

    analysis = analyze_document_against_index(
        query_doc=query_doc,
        inverted_index=active_index,
        reference_docs=ref_docs,
        config=cfg,
    )

    paper_meta_map = {p["id"]: p for p in repo.list_papers()}
    report = report_service.create_and_save_report(
        submission_title=submission_title,
        submission_format=parsed.file_format,
        query_doc=query_doc,
        analysis=analysis,
        paper_metadata_map=paper_meta_map,
    )
    return JSONResponse(content=report)


@router.get("/reports", response_model=List[ReportSummaryItem])
def list_reports(request: Request, limit: int = Query(default=15, ge=1, le=50)) -> List[ReportSummaryItem]:
    report_service = _get_reports(request)
    return [ReportSummaryItem(**r) for r in report_service.list_recent_reports(limit=limit)]


@router.get("/reports/{report_id}")
def get_report(request: Request, report_id: str) -> JSONResponse:
    report_service = _get_reports(request)
    report = report_service.get_report(report_id)
    if report is None:
        raise HTTPException(status_code=404, detail=f"Report '{report_id}' not found.")
    return JSONResponse(content=report)


@router.get("/reports/{report_id}/export")
def export_report(request: Request, report_id: str) -> Response:
    report_service = _get_reports(request)
    report = report_service.get_report(report_id)
    if report is None:
        raise HTTPException(status_code=404, detail=f"Report '{report_id}' not found.")

    payload = json.dumps(report, indent=2)
    return Response(
        content=payload,
        media_type="application/json",
        headers={
            "Content-Disposition": f'attachment; filename="scholartrace_report_{report_id}.json"'
        },
    )


@router.post("/algorithms/trace")
def trace_algorithms(request: Request, payload: AlgorithmTraceRequest) -> JSONResponse:
    repo = _get_repo(request)
    try:
        parsed = parse_plain_text(payload.text)
    except DocumentParseError as exc:
        raise HTTPException(status_code=400, detail=str(exc)) from exc

    query_doc = tokenize_pages(
        pages=parsed.pages,
        doc_id="trace_input",
        exclude_bibliography=payload.exclude_bibliography,
        exclude_quotes=payload.exclude_quotes,
    )
    if query_doc.eligible_token_count == 0:
        raise HTTPException(status_code=400, detail="Input text contains no eligible tokens to trace.")

    ref_docs = repo.get_tokenized_docs()
    if payload.k == repo.k and payload.w == repo.w:
        active_index = repo.index
    else:
        from app.algorithms.inverted_index import FingerprintInvertedIndex
        from app.algorithms.rolling_hash import compute_rolling_hashes
        from app.algorithms.winnowing import winnow

        active_index = FingerprintInvertedIndex()
        for doc_id, rdoc in ref_docs.items():
            rkgrams = compute_rolling_hashes(rdoc.tokens, k=payload.k, eligible_only=True)
            active_index.insert_document(doc_id, winnow(rkgrams, window_size=payload.w))

    cfg = AnalysisConfig(
        k=payload.k,
        w=payload.w,
        min_passage_length=payload.min_passage_length,
        enable_lcs=payload.enable_lcs,
        exclude_bibliography=payload.exclude_bibliography,
        exclude_quotes=payload.exclude_quotes,
    )
    trace = trace_algorithm_pipeline(
        query_doc=query_doc,
        inverted_index=active_index,
        reference_docs=ref_docs,
        paper_titles=repo.get_paper_titles(),
        config=cfg,
    )
    return JSONResponse(content=trace)
