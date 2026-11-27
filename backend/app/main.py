"""FastAPI application entry point for ScholarTrace."""

from __future__ import annotations

from contextlib import asynccontextmanager
from pathlib import Path
from typing import Optional

from fastapi import FastAPI
from fastapi.middleware.cors import CORSMiddleware

from app.api.routes import router
from app.database import DEFAULT_DATA_DIR
from app.services.paper_repository import PaperRepository
from app.services.report_service import ReportService


def create_app(
    db_path: Optional[Path] = None,
    papers_dir: Optional[Path] = None,
) -> FastAPI:
    """Application factory supporting isolated test databases and production startup."""
    repository = PaperRepository(db_path=db_path)
    report_service = ReportService(db_path=db_path)
    resolved_papers_dir = papers_dir or (DEFAULT_DATA_DIR / "papers")

    @asynccontextmanager
    async def lifespan(app: FastAPI):
        repository.initialize()
        yield

    app = FastAPI(
        title="ScholarTrace API",
        description=(
            "Academic Paper Similarity Detection System built on Rabin-Karp polynomial rolling "
            "hashing, Winnowing fingerprinting, hash-table inverted indexing, verified passage "
            "extension, bounded token-level LCS, interval merging, and Merge Sort ranking."
        ),
        version="1.0.0",
        lifespan=lifespan,
    )

    app.add_middleware(
        CORSMiddleware,
        allow_origins=[
            "http://localhost:5173",
            "http://127.0.0.1:5173",
            "http://localhost:4173",
            "http://127.0.0.1:4173",
        ],
        allow_credentials=True,
        allow_methods=["*"],
        allow_headers=["*"],
    )

    app.state.repository = repository
    app.state.report_service = report_service
    app.state.papers_dir = resolved_papers_dir

    app.include_router(router)
    return app


app = create_app()
