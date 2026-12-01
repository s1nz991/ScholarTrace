-- ScholarTrace V2.1 Backward-Compatible SQLite Migration (002_v21_bulk_and_providers)
-- Applied automatically and idempotently by st_repo_open() in src/repository.c.

PRAGMA foreign_keys = ON;
PRAGMA journal_mode = WAL;

-- Additional provider identifiers on papers:
-- ALTER TABLE papers ADD COLUMN pmcid TEXT;
-- ALTER TABLE papers ADD COLUMN core_id TEXT;
-- ALTER TABLE papers ADD COLUMN subject TEXT;

CREATE INDEX IF NOT EXISTS idx_papers_pmcid ON papers(pmcid);
CREATE INDEX IF NOT EXISTS idx_papers_core_id ON papers(core_id);
CREATE INDEX IF NOT EXISTS idx_papers_subject ON papers(subject);

-- Persistent resumable bulk import job checkpoints:
CREATE TABLE IF NOT EXISTS bulk_import_jobs (
    job_id TEXT PRIMARY KEY,
    status TEXT NOT NULL,
    target_count INTEGER NOT NULL,
    subjects_json TEXT NOT NULL,
    providers_json TEXT NOT NULL,
    discovered_count INTEGER NOT NULL DEFAULT 0,
    downloaded_count INTEGER NOT NULL DEFAULT 0,
    indexed_count INTEGER NOT NULL DEFAULT 0,
    failed_count INTEGER NOT NULL DEFAULT 0,
    duplicate_count INTEGER NOT NULL DEFAULT 0,
    cursor_json TEXT NOT NULL DEFAULT '{}',
    started_at TEXT NOT NULL,
    updated_at TEXT NOT NULL,
    elapsed_ms INTEGER NOT NULL DEFAULT 0,
    last_error TEXT
);

-- Persistent deduplication ledger preventing repeated downloads across pauses/restarts:
CREATE TABLE IF NOT EXISTS bulk_import_seen (
    key_hash TEXT PRIMARY KEY,
    provider TEXT NOT NULL,
    outcome TEXT NOT NULL,
    updated_at INTEGER NOT NULL
);
