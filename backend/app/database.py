"""SQLite database initialization and connection management for ScholarTrace."""

from __future__ import annotations

import os
import sqlite3
from pathlib import Path

PROJECT_ROOT = Path(__file__).resolve().parents[2]
DEFAULT_DATA_DIR = PROJECT_ROOT / "data"
DEFAULT_DB_PATH = DEFAULT_DATA_DIR / "scholartrace.db"


def get_db_path() -> Path:
    env_path = os.environ.get("SCHOLARTRACE_DB_PATH")
    if env_path:
        return Path(env_path)
    return DEFAULT_DB_PATH


def get_connection(db_path: Path | None = None) -> sqlite3.Connection:
    path = db_path or get_db_path()
    path.parent.mkdir(parents=True, exist_ok=True)
    conn = sqlite3.connect(str(path), check_same_thread=False)
    conn.row_factory = sqlite3.Row
    conn.execute("PRAGMA foreign_keys = ON")
    conn.execute("PRAGMA journal_mode = WAL")
    return conn


def init_db(db_path: Path | None = None) -> None:
    """Create persistent tables and indexes if they do not exist."""
    conn = get_connection(db_path)
    try:
        conn.executescript(
            """
            CREATE TABLE IF NOT EXISTS papers (
                id TEXT PRIMARY KEY,
                title TEXT NOT NULL,
                authors_json TEXT NOT NULL,
                year INTEGER,
                doi TEXT,
                source_url TEXT,
                license TEXT,
                source_type TEXT NOT NULL DEFAULT 'uploaded_reference',
                file_format TEXT NOT NULL,
                original_filename TEXT,
                stored_file_path TEXT,
                page_count INTEGER NOT NULL DEFAULT 1,
                token_count INTEGER NOT NULL DEFAULT 0,
                fingerprint_count INTEGER NOT NULL DEFAULT 0,
                full_text TEXT NOT NULL,
                page_spans_json TEXT NOT NULL,
                indexed INTEGER NOT NULL DEFAULT 1,
                created_at TEXT NOT NULL
            );

            CREATE TABLE IF NOT EXISTS fingerprints (
                fingerprint_hash INTEGER NOT NULL,
                doc_id TEXT NOT NULL,
                token_position INTEGER NOT NULL,
                FOREIGN KEY (doc_id) REFERENCES papers(id) ON DELETE CASCADE
            );

            CREATE INDEX IF NOT EXISTS idx_fingerprints_hash
                ON fingerprints(fingerprint_hash);

            CREATE INDEX IF NOT EXISTS idx_fingerprints_doc
                ON fingerprints(doc_id);

            CREATE TABLE IF NOT EXISTS reports (
                id TEXT PRIMARY KEY,
                submission_title TEXT NOT NULL,
                submission_format TEXT NOT NULL,
                overall_similarity REAL NOT NULL,
                exact_similarity REAL NOT NULL,
                additional_approx_similarity REAL NOT NULL,
                source_count INTEGER NOT NULL,
                created_at TEXT NOT NULL,
                report_json TEXT NOT NULL
            );
            """
        )
        conn.commit()
    finally:
        conn.close()
