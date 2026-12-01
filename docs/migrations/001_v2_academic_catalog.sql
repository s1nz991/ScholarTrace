-- ScholarTrace V2 Backward-Compatible SQLite Migration (001_v2_academic_catalog)
-- Applied automatically and idempotently by st_repo_open() in src/repository.c
-- (each ALTER TABLE column is checked via PRAGMA table_info before execution).

PRAGMA foreign_keys = ON;
PRAGMA journal_mode = WAL;

CREATE TABLE IF NOT EXISTS schema_migrations (
    version INTEGER PRIMARY KEY,
    name TEXT NOT NULL,
    applied_at TEXT NOT NULL
);

-- Extended bibliographic, provider, open-access, and deduplication columns on papers:
-- ALTER TABLE papers ADD COLUMN openalex_id TEXT;
-- ALTER TABLE papers ADD COLUMN arxiv_id TEXT;
-- ALTER TABLE papers ADD COLUMN semantic_scholar_id TEXT;
-- ALTER TABLE papers ADD COLUMN provider TEXT NOT NULL DEFAULT 'local';
-- ALTER TABLE papers ADD COLUMN venue TEXT;
-- ALTER TABLE papers ADD COLUMN abstract TEXT;
-- ALTER TABLE papers ADD COLUMN open_access INTEGER NOT NULL DEFAULT 0;
-- ALTER TABLE papers ADD COLUMN oa_url TEXT;
-- ALTER TABLE papers ADD COLUMN pdf_url TEXT;
-- ALTER TABLE papers ADD COLUMN indexing_status TEXT NOT NULL DEFAULT 'indexed';
-- ALTER TABLE papers ADD COLUMN import_timestamp TEXT;
-- ALTER TABLE papers ADD COLUMN content_checksum TEXT;
-- ALTER TABLE papers ADD COLUMN extracted_text_path TEXT;

-- Extended analysis metadata columns on reports:
-- ALTER TABLE reports ADD COLUMN analysis_mode TEXT NOT NULL DEFAULT 'local';
-- ALTER TABLE reports ADD COLUMN coverage_json TEXT;

CREATE INDEX IF NOT EXISTS idx_papers_doi ON papers(doi);
CREATE INDEX IF NOT EXISTS idx_papers_openalex_id ON papers(openalex_id);
CREATE INDEX IF NOT EXISTS idx_papers_arxiv_id ON papers(arxiv_id);
CREATE INDEX IF NOT EXISTS idx_papers_checksum ON papers(content_checksum);

-- Persistent API response cache with TTL for rate-limit protection:
CREATE TABLE IF NOT EXISTS search_cache (
    cache_key TEXT PRIMARY KEY,
    provider TEXT NOT NULL,
    response_json TEXT NOT NULL,
    created_at INTEGER NOT NULL,
    expires_at INTEGER NOT NULL
);
CREATE INDEX IF NOT EXISTS idx_search_cache_expires ON search_cache(expires_at);
