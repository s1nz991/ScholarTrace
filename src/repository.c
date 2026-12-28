#define _POSIX_C_SOURCE 200809L

#include "st_repository.h"
#include "st_http_client.h"
#include "st_merge_sort.h"
#include "st_platform.h"
#include "st_rolling_hash.h"
#include "st_winnowing.h"
#include "sqlite3.h"

#include <ctype.h>
#include <errno.h>
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>

struct StRepository {
    sqlite3 *db;
    char *db_path;
    char *papers_dir;
    int k;
    int w;
    StInvertedIndex *index;
    StPaperRecord *papers;
    size_t paper_count;
    size_t paper_cap;
    size_t tokenized_loaded_count;
    size_t tokenized_lru_cap;
    uint64_t lru_clock;
    st_mutex_t lock;
};

static void set_err(char *buf, size_t sz, const char *msg) {
    if (buf && sz > 0) snprintf(buf, sz, "%s", msg ? msg : "Repository error");
}

static void mkdir_p(const char *path) {
    if (!path || !*path) return;
    char tmp[512];
    snprintf(tmp, sizeof(tmp), "%s", path);
    size_t len = strlen(tmp);
    while (len > 1 && st_is_path_sep(tmp[len - 1])) {
        if (len == 3 && tmp[1] == ':') break; /* Preserve Windows drive root e.g. C:\ */
        tmp[--len] = '\0';
    }
    for (char *p = tmp + 1; *p; p++) {
        if (st_is_path_sep(*p)) {
            if (p == tmp + 2 && tmp[1] == ':') continue;
            char saved = *p;
            *p = '\0';
            st_mkdir_one(tmp);
            *p = saved;
        }
    }
    st_mkdir_one(tmp);
}

static void ensure_parent_dir(const char *filepath) {
    const char *slash = NULL;
    for (const char *p = filepath; *p; p++) {
        if (st_is_path_sep(*p)) slash = p;
    }
    if (!slash) return;
    size_t dlen = (size_t)(slash - filepath);
    if (dlen == 0 || dlen >= 500) return;
    char dir[512];
    memcpy(dir, filepath, dlen);
    dir[dlen] = '\0';
    mkdir_p(dir);
}

static void format_utc_iso8601(char *buf, size_t sz) {
    time_t now = time(NULL);
    struct tm tm_utc;
    st_gmtime_utc(&now, &tm_utc);
    strftime(buf, sz, "%Y-%m-%dT%H:%M:%SZ", &tm_utc);
}

static void generate_id(const char *prefix, char *buf, size_t sz) {
    static unsigned int seq = 0;
    uint64_t r = st_realtime_entropy_u64() ^ ((uint64_t)st_getpid() << 12) ^ (++seq);
    snprintf(buf, sz, "%s_%012" PRIx64, prefix, r & UINT64_C(0xFFFFFFFFFFFF));
}

static void paper_record_free(StPaperRecord *rec) {
    if (!rec) return;
    free(rec->id);
    free(rec->title);
    free(rec->authors_json);
    free(rec->doi);
    free(rec->openalex_id);
    free(rec->arxiv_id);
    free(rec->semantic_scholar_id);
    free(rec->pmcid);
    free(rec->core_id);
    free(rec->subject);
    free(rec->provider);
    free(rec->venue);
    free(rec->abstract_text);
    free(rec->oa_url);
    free(rec->pdf_url);
    free(rec->indexing_status);
    free(rec->import_timestamp);
    free(rec->content_checksum);
    free(rec->extracted_text_path);
    free(rec->source_url);
    free(rec->license_info);
    free(rec->source_type);
    free(rec->file_format);
    free(rec->original_filename);
    free(rec->stored_file_path);
    free(rec->created_at);
    st_tokenized_doc_free(&rec->tokenized);
    memset(rec, 0, sizeof(*rec));
}

void st_normalize_doi(const char *raw, char *out_buf, size_t out_sz) {
    if (!out_buf || out_sz == 0) return;
    out_buf[0] = '\0';
    if (!raw || !*raw) return;
    while (*raw && isspace((unsigned char)*raw)) raw++;
    const char *p = raw;
    if (strncasecmp(p, "https://doi.org/", 16) == 0) p += 16;
    else if (strncasecmp(p, "http://doi.org/", 15) == 0) p += 15;
    else if (strncasecmp(p, "https://dx.doi.org/", 19) == 0) p += 19;
    else if (strncasecmp(p, "http://dx.doi.org/", 18) == 0) p += 18;
    else if (strncasecmp(p, "doi:", 4) == 0) p += 4;
    while (*p && isspace((unsigned char)*p)) p++;

    size_t w = 0;
    while (*p && !isspace((unsigned char)*p) && w + 1 < out_sz) {
        out_buf[w++] = (char)tolower((unsigned char)*p);
        p++;
    }
    while (w > 0 && (out_buf[w - 1] == '.' || out_buf[w - 1] == ',' || out_buf[w - 1] == ';')) {
        w--;
    }
    out_buf[w] = '\0';
}

static void normalize_title_key(const char *title, char *out_buf, size_t out_sz) {
    if (!out_buf || out_sz == 0) return;
    out_buf[0] = '\0';
    if (!title) return;
    size_t w = 0;
    for (const unsigned char *p = (const unsigned char *)title; *p && w + 1 < out_sz; p++) {
        if (isalnum(*p)) {
            out_buf[w++] = (char)tolower(*p);
        }
    }
    out_buf[w] = '\0';
}

static char *authors_csv_to_json(const char *authors_csv) {
    cJSON *arr = cJSON_CreateArray();
    if (authors_csv && *authors_csv) {
        const char *p = authors_csv;
        while (*p) {
            while (*p == ' ' || *p == ',' || *p == '\t') p++;
            if (!*p) break;
            const char *start = p;
            while (*p && *p != ',') p++;
            const char *end = p;
            while (end > start && (end[-1] == ' ' || end[-1] == '\t')) end--;
            if (end > start) {
                char *item = st_strndup(start, (size_t)(end - start));
                if (item) {
                    cJSON_AddItemToArray(arr, cJSON_CreateString(item));
                    free(item);
                }
            }
        }
    }
    if (cJSON_GetArraySize(arr) == 0) {
        cJSON_AddItemToArray(arr, cJSON_CreateString("Unknown Author"));
    }
    char *json_str = cJSON_PrintUnformatted(arr);
    cJSON_Delete(arr);
    return json_str;
}

static int parse_page_spans_json(const char *json_str, StPageSpan **out_spans, size_t *out_count) {
    *out_spans = NULL;
    *out_count = 0;
    if (!json_str) return -1;
    cJSON *arr = cJSON_Parse(json_str);
    if (!arr || !cJSON_IsArray(arr)) {
        cJSON_Delete(arr);
        return -1;
    }
    int n = cJSON_GetArraySize(arr);
    if (n <= 0) {
        cJSON_Delete(arr);
        return 0;
    }
    StPageSpan *spans = (StPageSpan *)calloc((size_t)n, sizeof(StPageSpan));
    if (!spans) {
        cJSON_Delete(arr);
        return -1;
    }
    size_t valid = 0;
    for (int i = 0; i < n; i++) {
        cJSON *row = cJSON_GetArrayItem(arr, i);
        if (cJSON_IsArray(row) && cJSON_GetArraySize(row) >= 3) {
            spans[valid].page_number = cJSON_GetArrayItem(row, 0)->valueint;
            spans[valid].char_start = (size_t)cJSON_GetArrayItem(row, 1)->valuedouble;
            spans[valid].char_end = (size_t)cJSON_GetArrayItem(row, 2)->valuedouble;
            valid++;
        }
    }
    cJSON_Delete(arr);
    *out_spans = spans;
    *out_count = valid;
    return 0;
}

static char *serialize_page_spans_json(const StPageSpan *spans, size_t count) {
    cJSON *arr = cJSON_CreateArray();
    for (size_t i = 0; i < count; i++) {
        cJSON *row = cJSON_CreateArray();
        cJSON_AddItemToArray(row, cJSON_CreateNumber(spans[i].page_number));
        cJSON_AddItemToArray(row, cJSON_CreateNumber((double)spans[i].char_start));
        cJSON_AddItemToArray(row, cJSON_CreateNumber((double)spans[i].char_end));
        cJSON_AddItemToArray(arr, row);
    }
    char *s = cJSON_PrintUnformatted(arr);
    cJSON_Delete(arr);
    return s;
}

static bool table_has_column(sqlite3 *db, const char *table_name, const char *col_name) {
    char sql[128];
    snprintf(sql, sizeof(sql), "PRAGMA table_info(%s);", table_name);
    sqlite3_stmt *stmt = NULL;
    bool found = false;
    if (sqlite3_prepare_v2(db, sql, -1, &stmt, NULL) == SQLITE_OK) {
        while (sqlite3_step(stmt) == SQLITE_ROW) {
            const unsigned char *name = sqlite3_column_text(stmt, 1);
            if (name && strcmp((const char *)name, col_name) == 0) {
                found = true;
                break;
            }
        }
        sqlite3_finalize(stmt);
    }
    return found;
}

static int ensure_column(sqlite3 *db, const char *table_name, const char *col_name, const char *col_def) {
    if (table_has_column(db, table_name, col_name)) return 0;
    char sql[256];
    snprintf(sql, sizeof(sql), "ALTER TABLE %s ADD COLUMN %s %s;", table_name, col_name, col_def);
    char *sql_err = NULL;
    if (sqlite3_exec(db, sql, NULL, NULL, &sql_err) != SQLITE_OK) {
        sqlite3_free(sql_err);
        return -1;
    }
    return 0;
}

static bool schema_has_migration_version(sqlite3 *db, int version) {
    sqlite3_stmt *st = NULL;
    bool has = false;
    if (sqlite3_prepare_v2(db, "SELECT 1 FROM schema_migrations WHERE version = ? LIMIT 1;", -1, &st, NULL) == SQLITE_OK) {
        sqlite3_bind_int(st, 1, version);
        if (sqlite3_step(st) == SQLITE_ROW) has = true;
        sqlite3_finalize(st);
    }
    return has;
}

static bool db_has_existing_rows(sqlite3 *db) {
    sqlite3_stmt *st = NULL;
    bool has = false;
    if (sqlite3_prepare_v2(db, "SELECT 1 FROM papers LIMIT 1;", -1, &st, NULL) == SQLITE_OK) {
        if (sqlite3_step(st) == SQLITE_ROW) has = true;
        sqlite3_finalize(st);
    }
    if (!has && sqlite3_prepare_v2(db, "SELECT 1 FROM reports LIMIT 1;", -1, &st, NULL) == SQLITE_OK) {
        if (sqlite3_step(st) == SQLITE_ROW) has = true;
        sqlite3_finalize(st);
    }
    return has;
}

/* Create a timestamped binary backup before running pending schema migrations on an existing DB. */
static void backup_db_before_migration(sqlite3 *db, const char *db_path) {
    if (!db || !db_path || !*db_path || strcmp(db_path, ":memory:") == 0) return;
    if (schema_has_migration_version(db, 3)) return; /* Already at latest schema */
    if (!db_has_existing_rows(db)) return;           /* Fresh empty database; nothing to back up */

    struct stat st;
    if (stat(db_path, &st) != 0 || st.st_size <= 0) return;

    sqlite3_exec(db, "PRAGMA wal_checkpoint(TRUNCATE);", NULL, NULL, NULL);

    time_t now = time(NULL);
    struct tm tm_utc;
    st_gmtime_utc(&now, &tm_utc);
    char stamp[32];
    strftime(stamp, sizeof(stamp), "%Y%m%d_%H%M%S", &tm_utc);

    char bak_path[640];
    snprintf(bak_path, sizeof(bak_path), "%s.pre_migration_%s.bak", db_path, stamp);

    FILE *src = fopen(db_path, "rb");
    if (!src) return;
    FILE *dst = fopen(bak_path, "wb");
    if (!dst) {
        fclose(src);
        return;
    }
    unsigned char buf[16384];
    size_t nr;
    while ((nr = fread(buf, 1, sizeof(buf), src)) > 0) {
        if (fwrite(buf, 1, nr, dst) != nr) break;
    }
    fclose(dst);
    fclose(src);
}

static int run_migrations_v2(sqlite3 *db, const char *db_path, char *err_buf, size_t err_sz) {
    backup_db_before_migration(db, db_path);

    const char *meta_ddl =
        "CREATE TABLE IF NOT EXISTS schema_migrations ("
        "  version INTEGER PRIMARY KEY,"
        "  name TEXT NOT NULL,"
        "  applied_at TEXT NOT NULL"
        ");"
        "CREATE TABLE IF NOT EXISTS search_cache ("
        "  cache_key TEXT PRIMARY KEY,"
        "  provider TEXT NOT NULL,"
        "  response_json TEXT NOT NULL,"
        "  created_at INTEGER NOT NULL,"
        "  expires_at INTEGER NOT NULL"
        ");"
        "CREATE INDEX IF NOT EXISTS idx_search_cache_expires ON search_cache(expires_at);";

    char *sql_err = NULL;
    if (sqlite3_exec(db, meta_ddl, NULL, NULL, &sql_err) != SQLITE_OK) {
        set_err(err_buf, err_sz, sql_err ? sql_err : "Failed creating migration metadata tables.");
        sqlite3_free(sql_err);
        return -1;
    }

    /* Idempotent V2 columns on papers */
    const char *paper_cols[][2] = {
        { "openalex_id",         "TEXT" },
        { "arxiv_id",            "TEXT" },
        { "semantic_scholar_id", "TEXT" },
        { "provider",            "TEXT NOT NULL DEFAULT 'local'" },
        { "venue",               "TEXT" },
        { "abstract",            "TEXT" },
        { "open_access",         "INTEGER NOT NULL DEFAULT 0" },
        { "oa_url",              "TEXT" },
        { "pdf_url",             "TEXT" },
        { "indexing_status",     "TEXT NOT NULL DEFAULT 'indexed'" },
        { "import_timestamp",    "TEXT" },
        { "content_checksum",    "TEXT" },
        { "extracted_text_path", "TEXT" }
    };
    for (size_t i = 0; i < sizeof(paper_cols) / sizeof(paper_cols[0]); i++) {
        if (ensure_column(db, "papers", paper_cols[i][0], paper_cols[i][1]) != 0) {
            set_err(err_buf, err_sz, "Failed migrating papers table columns to V2.");
            return -1;
        }
    }

    /* Idempotent V2 columns on reports */
    ensure_column(db, "reports", "analysis_mode", "TEXT NOT NULL DEFAULT 'local'");
    ensure_column(db, "reports", "coverage_json", "TEXT");

    const char *idx_ddl =
        "CREATE INDEX IF NOT EXISTS idx_papers_doi ON papers(doi);"
        "CREATE INDEX IF NOT EXISTS idx_papers_openalex_id ON papers(openalex_id);"
        "CREATE INDEX IF NOT EXISTS idx_papers_arxiv_id ON papers(arxiv_id);"
        "CREATE INDEX IF NOT EXISTS idx_papers_checksum ON papers(content_checksum);";
    if (sqlite3_exec(db, idx_ddl, NULL, NULL, &sql_err) != SQLITE_OK) {
        sqlite3_free(sql_err);
    }

    /* Backfill existing V1 paper rows with provider, arxiv_id, open_access, and SHA-256 content_checksum */
    sqlite3_stmt *sel = NULL;
    if (sqlite3_prepare_v2(
            db,
            "SELECT id, source_type, source_url, full_text, created_at, arxiv_id, content_checksum, import_timestamp "
            "FROM papers WHERE content_checksum IS NULL OR import_timestamp IS NULL OR (source_type = 'arxiv_open_access' AND arxiv_id IS NULL);",
            -1, &sel, NULL) == SQLITE_OK) {
        sqlite3_stmt *upd = NULL;
        sqlite3_prepare_v2(
            db,
            "UPDATE papers SET provider = ?, arxiv_id = COALESCE(arxiv_id, ?), open_access = MAX(open_access, ?), "
            "pdf_url = COALESCE(pdf_url, ?), content_checksum = COALESCE(content_checksum, ?), "
            "import_timestamp = COALESCE(import_timestamp, ?) WHERE id = ?;",
            -1, &upd, NULL
        );

        while (sqlite3_step(sel) == SQLITE_ROW) {
            const char *pid = (const char *)sqlite3_column_text(sel, 0);
            const char *stype = (const char *)sqlite3_column_text(sel, 1);
            const char *surl = (const char *)sqlite3_column_text(sel, 2);
            const char *ft = (const char *)sqlite3_column_text(sel, 3);
            int ft_len = sqlite3_column_bytes(sel, 3);
            const char *created = (const char *)sqlite3_column_text(sel, 4);

            char arxiv_id[64] = {0};
            char pdf_url[160] = {0};
            const char *provider = "local";
            int is_oa = 0;

            if (stype && strcmp(stype, "arxiv_open_access") == 0) {
                provider = "arxiv";
                is_oa = 1;
                if (surl && strncmp(surl, "https://arxiv.org/abs/", 22) == 0) {
                    snprintf(arxiv_id, sizeof(arxiv_id), "%s", surl + 22);
                    snprintf(pdf_url, sizeof(pdf_url), "https://arxiv.org/pdf/%s.pdf", arxiv_id);
                }
            }

            char checksum[65] = {0};
            if (ft && ft_len > 0) {
                st_sha256_hex(ft, (size_t)ft_len, checksum);
            }

            if (upd && pid) {
                sqlite3_reset(upd);
                sqlite3_clear_bindings(upd);
                sqlite3_bind_text(upd, 1, provider, -1, SQLITE_STATIC);
                if (arxiv_id[0]) sqlite3_bind_text(upd, 2, arxiv_id, -1, SQLITE_STATIC); else sqlite3_bind_null(upd, 2);
                sqlite3_bind_int(upd, 3, is_oa);
                if (pdf_url[0]) sqlite3_bind_text(upd, 4, pdf_url, -1, SQLITE_STATIC); else sqlite3_bind_null(upd, 4);
                if (checksum[0]) sqlite3_bind_text(upd, 5, checksum, -1, SQLITE_STATIC); else sqlite3_bind_null(upd, 5);
                if (created) sqlite3_bind_text(upd, 6, created, -1, SQLITE_STATIC); else sqlite3_bind_null(upd, 6);
                sqlite3_bind_text(upd, 7, pid, -1, SQLITE_STATIC);
                sqlite3_step(upd);
            }
        }
        if (upd) sqlite3_finalize(upd);
        sqlite3_finalize(sel);
    }

    /* Idempotent V2.1 columns on papers */
    ensure_column(db, "papers", "pmcid", "TEXT");
    ensure_column(db, "papers", "core_id", "TEXT");
    ensure_column(db, "papers", "subject", "TEXT");

    const char *v21_ddl =
        "CREATE INDEX IF NOT EXISTS idx_papers_pmcid ON papers(pmcid);"
        "CREATE INDEX IF NOT EXISTS idx_papers_core_id ON papers(core_id);"
        "CREATE INDEX IF NOT EXISTS idx_papers_subject ON papers(subject);"
        "CREATE TABLE IF NOT EXISTS bulk_import_jobs ("
        "  job_id TEXT PRIMARY KEY,"
        "  status TEXT NOT NULL,"
        "  target_count INTEGER NOT NULL,"
        "  subjects_json TEXT NOT NULL,"
        "  providers_json TEXT NOT NULL,"
        "  discovered_count INTEGER NOT NULL DEFAULT 0,"
        "  downloaded_count INTEGER NOT NULL DEFAULT 0,"
        "  indexed_count INTEGER NOT NULL DEFAULT 0,"
        "  failed_count INTEGER NOT NULL DEFAULT 0,"
        "  duplicate_count INTEGER NOT NULL DEFAULT 0,"
        "  cursor_json TEXT NOT NULL DEFAULT '{}',"
        "  started_at TEXT NOT NULL,"
        "  updated_at TEXT NOT NULL,"
        "  elapsed_ms INTEGER NOT NULL DEFAULT 0,"
        "  last_error TEXT"
        ");"
        "CREATE TABLE IF NOT EXISTS bulk_import_seen ("
        "  key_hash TEXT PRIMARY KEY,"
        "  provider TEXT NOT NULL,"
        "  outcome TEXT NOT NULL,"
        "  updated_at INTEGER NOT NULL"
        ");"
        "CREATE TABLE IF NOT EXISTS ref_resolution_cache ("
        "  ref_key TEXT PRIMARY KEY,"
        "  resolved_json TEXT NOT NULL,"
        "  updated_at INTEGER NOT NULL,"
        "  expires_at INTEGER NOT NULL"
        ");"
        "UPDATE bulk_import_jobs SET status = 'interrupted' WHERE status = 'running';";
    if (sqlite3_exec(db, v21_ddl, NULL, NULL, &sql_err) != SQLITE_OK) {
        sqlite3_free(sql_err);
    }

    char now_iso[40];
    format_utc_iso8601(now_iso, sizeof(now_iso));
    sqlite3_stmt *mstmt = NULL;
    if (sqlite3_prepare_v2(
            db,
            "INSERT OR IGNORE INTO schema_migrations (version, name, applied_at) VALUES (1, '001_v2_academic_catalog', ?);",
            -1, &mstmt, NULL) == SQLITE_OK) {
        sqlite3_bind_text(mstmt, 1, now_iso, -1, SQLITE_STATIC);
        sqlite3_step(mstmt);
        sqlite3_finalize(mstmt);
    }
    if (sqlite3_prepare_v2(
            db,
            "INSERT OR IGNORE INTO schema_migrations (version, name, applied_at) VALUES (2, '002_v21_bulk_and_providers', ?);",
            -1, &mstmt, NULL) == SQLITE_OK) {
        sqlite3_bind_text(mstmt, 1, now_iso, -1, SQLITE_STATIC);
        sqlite3_step(mstmt);
        sqlite3_finalize(mstmt);
    }
    if (sqlite3_prepare_v2(
            db,
            "INSERT OR IGNORE INTO schema_migrations (version, name, applied_at) VALUES (3, '003_v3_ref_cache_and_portability', ?);",
            -1, &mstmt, NULL) == SQLITE_OK) {
        sqlite3_bind_text(mstmt, 1, now_iso, -1, SQLITE_STATIC);
        sqlite3_step(mstmt);
        sqlite3_finalize(mstmt);
    }
    return 0;
}

static int init_schema(sqlite3 *db, const char *db_path, char *err_buf, size_t err_sz) {
    const char *ddl =
        "PRAGMA foreign_keys = ON;"
        "PRAGMA journal_mode = WAL;"
        "CREATE TABLE IF NOT EXISTS papers ("
        "  id TEXT PRIMARY KEY,"
        "  title TEXT NOT NULL,"
        "  authors_json TEXT NOT NULL,"
        "  year INTEGER,"
        "  doi TEXT,"
        "  source_url TEXT,"
        "  license TEXT,"
        "  source_type TEXT NOT NULL DEFAULT 'uploaded_reference',"
        "  file_format TEXT NOT NULL,"
        "  original_filename TEXT,"
        "  stored_file_path TEXT,"
        "  page_count INTEGER NOT NULL DEFAULT 1,"
        "  token_count INTEGER NOT NULL DEFAULT 0,"
        "  fingerprint_count INTEGER NOT NULL DEFAULT 0,"
        "  full_text TEXT NOT NULL,"
        "  page_spans_json TEXT NOT NULL,"
        "  indexed INTEGER NOT NULL DEFAULT 1,"
        "  created_at TEXT NOT NULL"
        ");"
        "CREATE TABLE IF NOT EXISTS fingerprints ("
        "  fingerprint_hash INTEGER NOT NULL,"
        "  doc_id TEXT NOT NULL,"
        "  token_position INTEGER NOT NULL,"
        "  FOREIGN KEY (doc_id) REFERENCES papers(id) ON DELETE CASCADE"
        ");"
        "CREATE INDEX IF NOT EXISTS idx_fingerprints_hash ON fingerprints(fingerprint_hash);"
        "CREATE INDEX IF NOT EXISTS idx_fingerprints_doc ON fingerprints(doc_id);"
        "CREATE TABLE IF NOT EXISTS reports ("
        "  id TEXT PRIMARY KEY,"
        "  submission_title TEXT NOT NULL,"
        "  submission_format TEXT NOT NULL,"
        "  overall_similarity REAL NOT NULL,"
        "  exact_similarity REAL NOT NULL,"
        "  additional_approx_similarity REAL NOT NULL,"
        "  source_count INTEGER NOT NULL,"
        "  created_at TEXT NOT NULL,"
        "  report_json TEXT NOT NULL"
        ");";

    char *sql_err = NULL;
    if (sqlite3_exec(db, ddl, NULL, NULL, &sql_err) != SQLITE_OK) {
        set_err(err_buf, err_sz, sql_err ? sql_err : "Failed initializing SQLite schema.");
        sqlite3_free(sql_err);
        return -1;
    }
    return run_migrations_v2(db, db_path, err_buf, err_sz);
}

static const char *col_text(sqlite3_stmt *stmt, int col) {
    const unsigned char *t = sqlite3_column_text(stmt, col);
    return t ? (const char *)t : NULL;
}

static int load_all_from_db(StRepository *repo) {
    sqlite3_stmt *stmt = NULL;
    /* Load lightweight metadata only (full_text is loaded lazily into bounded LRU cache on demand) */
    const char *sql =
        "SELECT id, title, authors_json, year, doi, source_url, license, source_type, "
        "file_format, original_filename, stored_file_path, page_count, token_count, "
        "fingerprint_count, indexed, created_at, "
        "openalex_id, arxiv_id, semantic_scholar_id, provider, venue, abstract, "
        "open_access, oa_url, pdf_url, indexing_status, import_timestamp, "
        "content_checksum, extracted_text_path, pmcid, core_id, subject "
        "FROM papers ORDER BY created_at DESC;";

    if (sqlite3_prepare_v2(repo->db, sql, -1, &stmt, NULL) != SQLITE_OK) {
        return -1;
    }

    while (sqlite3_step(stmt) == SQLITE_ROW) {
        if (repo->paper_count == repo->paper_cap) {
            size_t next = (repo->paper_cap == 0) ? 32 : (repo->paper_cap * 2);
            StPaperRecord *grown = (StPaperRecord *)realloc(repo->papers, next * sizeof(StPaperRecord));
            if (!grown) {
                sqlite3_finalize(stmt);
                return -1;
            }
            repo->papers = grown;
            repo->paper_cap = next;
        }
        StPaperRecord *rec = &repo->papers[repo->paper_count];
        memset(rec, 0, sizeof(*rec));

        rec->id = st_strdup(col_text(stmt, 0));
        rec->title = st_strdup(col_text(stmt, 1));
        rec->authors_json = st_strdup(col_text(stmt, 2));
        if (sqlite3_column_type(stmt, 3) != SQLITE_NULL) {
            rec->has_year = 1;
            rec->year = sqlite3_column_int(stmt, 3);
        }
        rec->doi = st_strdup(col_text(stmt, 4));
        rec->source_url = st_strdup(col_text(stmt, 5));
        rec->license_info = st_strdup(col_text(stmt, 6));
        rec->source_type = st_strdup(col_text(stmt, 7));
        rec->file_format = st_strdup(col_text(stmt, 8));
        rec->original_filename = st_strdup(col_text(stmt, 9));
        rec->stored_file_path = st_strdup(col_text(stmt, 10));
        rec->page_count = sqlite3_column_int(stmt, 11);
        rec->token_count = (size_t)sqlite3_column_int64(stmt, 12);
        rec->fingerprint_count = (size_t)sqlite3_column_int64(stmt, 13);
        rec->indexed = sqlite3_column_int(stmt, 14) != 0;
        rec->created_at = st_strdup(col_text(stmt, 15));
        rec->openalex_id = st_strdup(col_text(stmt, 16));
        rec->arxiv_id = st_strdup(col_text(stmt, 17));
        rec->semantic_scholar_id = st_strdup(col_text(stmt, 18));
        rec->provider = st_strdup(col_text(stmt, 19) ? col_text(stmt, 19) : "local");
        rec->venue = st_strdup(col_text(stmt, 20));
        rec->abstract_text = st_strdup(col_text(stmt, 21));
        rec->open_access = sqlite3_column_int(stmt, 22) != 0;
        rec->oa_url = st_strdup(col_text(stmt, 23));
        rec->pdf_url = st_strdup(col_text(stmt, 24));
        rec->indexing_status = st_strdup(col_text(stmt, 25) ? col_text(stmt, 25) : (rec->indexed ? "indexed" : "metadata_only"));
        rec->import_timestamp = st_strdup(col_text(stmt, 26));
        rec->content_checksum = st_strdup(col_text(stmt, 27));
        rec->extracted_text_path = st_strdup(col_text(stmt, 28));
        rec->pmcid = st_strdup(col_text(stmt, 29));
        rec->core_id = st_strdup(col_text(stmt, 30));
        rec->subject = st_strdup(col_text(stmt, 31));
        rec->tokenized_loaded = false;
        repo->paper_count++;
    }
    sqlite3_finalize(stmt);

    /* Fast single-pass streaming load of persisted fingerprints grouped by doc_id */
    sqlite3_stmt *fp_stmt = NULL;
    if (sqlite3_prepare_v2(
            repo->db,
            "SELECT doc_id, fingerprint_hash, token_position FROM fingerprints ORDER BY doc_id;",
            -1, &fp_stmt, NULL) != SQLITE_OK) {
        return -1;
    }

    char cur_doc[128] = {0};
    size_t cap = 4096;
    size_t cnt = 0;
    StFingerprint *fps = (StFingerprint *)malloc(cap * sizeof(StFingerprint));
    if (!fps) {
        sqlite3_finalize(fp_stmt);
        return -1;
    }

    while (sqlite3_step(fp_stmt) == SQLITE_ROW) {
        const char *did = col_text(fp_stmt, 0);
        if (!did) continue;
        if (cur_doc[0] != '\0' && strcmp(cur_doc, did) != 0) {
            if (cnt > 0) {
                st_index_insert_document(repo->index, cur_doc, fps, cnt, NULL);
                cnt = 0;
            }
            snprintf(cur_doc, sizeof(cur_doc), "%s", did);
        } else if (cur_doc[0] == '\0') {
            snprintf(cur_doc, sizeof(cur_doc), "%s", did);
        }

        if (cnt == cap) {
            cap *= 2;
            StFingerprint *g = (StFingerprint *)realloc(fps, cap * sizeof(StFingerprint));
            if (!g) break;
            fps = g;
        }
        fps[cnt].hash_value = (uint64_t)sqlite3_column_int64(fp_stmt, 1);
        fps[cnt].position = (size_t)sqlite3_column_int64(fp_stmt, 2);
        cnt++;
    }
    if (cur_doc[0] != '\0' && cnt > 0) {
        st_index_insert_document(repo->index, cur_doc, fps, cnt, NULL);
    }
    free(fps);
    sqlite3_finalize(fp_stmt);
    return 0;
}

static void evict_lru_if_needed(StRepository *repo, const StPaperRecord *protect) {
    if (!repo || repo->tokenized_lru_cap == 0) return;
    while (repo->tokenized_loaded_count >= repo->tokenized_lru_cap) {
        StPaperRecord *victim = NULL;
        for (size_t i = 0; i < repo->paper_count; i++) {
            StPaperRecord *cand = &repo->papers[i];
            if (!cand->tokenized_loaded || cand == protect) continue;
            if (!victim || cand->lru_stamp < victim->lru_stamp) {
                victim = cand;
            }
        }
        if (!victim) break;
        st_tokenized_doc_free(&victim->tokenized);
        victim->tokenized_loaded = false;
        victim->lru_stamp = 0;
        repo->tokenized_loaded_count--;
    }
}

static const StTokenizedDoc *ensure_tokenized_loaded(StRepository *repo, StPaperRecord *rec) {
    if (!repo || !rec || !rec->indexed) return NULL;
    if (rec->tokenized_loaded) {
        rec->lru_stamp = ++repo->lru_clock;
        return &rec->tokenized;
    }

    evict_lru_if_needed(repo, rec);

    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(
            repo->db,
            "SELECT full_text, page_spans_json FROM papers WHERE id = ?;",
            -1, &stmt, NULL) != SQLITE_OK) {
        return NULL;
    }
    sqlite3_bind_text(stmt, 1, rec->id, -1, SQLITE_STATIC);
    const StTokenizedDoc *result = NULL;
    if (sqlite3_step(stmt) == SQLITE_ROW) {
        const char *full_text = col_text(stmt, 0);
        size_t full_text_len = (size_t)sqlite3_column_bytes(stmt, 0);
        const char *spans_json = col_text(stmt, 1);
        if (full_text) {
            StPageSpan *spans = NULL;
            size_t span_cnt = 0;
            parse_page_spans_json(spans_json, &spans, &span_cnt);
            if (st_tokenize_canonical(full_text, full_text_len, spans, span_cnt, rec->id, false, false, &rec->tokenized) == 0) {
                rec->tokenized_loaded = true;
                rec->lru_stamp = ++repo->lru_clock;
                repo->tokenized_loaded_count++;
                result = &rec->tokenized;
            }
            free(spans);
        }
    }
    sqlite3_finalize(stmt);
    return result;
}

StRepository *st_repo_open(const char *db_path, const char *papers_dir, int k, int w, char *err_buf, size_t err_sz) {
    if (!db_path || !*db_path) {
        set_err(err_buf, err_sz, "Database path is required.");
        return NULL;
    }
    ensure_parent_dir(db_path);
    if (papers_dir && *papers_dir) mkdir_p(papers_dir);

    StRepository *repo = (StRepository *)calloc(1, sizeof(StRepository));
    if (!repo) return NULL;
    repo->db_path = st_strdup(db_path);
    repo->papers_dir = st_strdup(papers_dir ? papers_dir : "data/papers");
    repo->k = (k > 0) ? k : ST_DEFAULT_K;
    repo->w = (w > 0) ? w : ST_DEFAULT_W;
    repo->tokenized_lru_cap = 64;
    const char *lru_env = getenv("SCHOLARTRACE_DOC_LRU_CAP");
    if (lru_env && *lru_env) {
        int v = atoi(lru_env);
        if (v >= 8 && v <= 512) repo->tokenized_lru_cap = (size_t)v;
    }
    repo->index = st_index_create(16384);
    st_mutex_init(&repo->lock);

    if (!repo->index || sqlite3_open(db_path, &repo->db) != SQLITE_OK) {
        set_err(err_buf, err_sz, repo->db ? sqlite3_errmsg(repo->db) : "Failed opening SQLite database.");
        st_repo_close(repo);
        return NULL;
    }
    sqlite3_busy_timeout(repo->db, 10000);

    if (init_schema(repo->db, db_path, err_buf, err_sz) != 0) {
        st_repo_close(repo);
        return NULL;
    }

    if (load_all_from_db(repo) != 0) {
        set_err(err_buf, err_sz, "Failed loading persisted papers and inverted index from SQLite.");
        st_repo_close(repo);
        return NULL;
    }
    return repo;
}

void st_repo_close(StRepository *repo) {
    if (!repo) return;
    if (repo->db) {
        /* Flush WAL back into the main .db file for safe single-file Ubuntu <-> Windows portability */
        sqlite3_exec(repo->db, "PRAGMA wal_checkpoint(TRUNCATE);", NULL, NULL, NULL);
        sqlite3_close(repo->db);
    }
    st_index_destroy(repo->index);
    for (size_t i = 0; i < repo->paper_count; i++) {
        paper_record_free(&repo->papers[i]);
    }
    free(repo->papers);
    free(repo->db_path);
    free(repo->papers_dir);
    st_mutex_destroy(&repo->lock);
    free(repo);
}

void st_repo_lock(StRepository *repo) {
    if (repo) st_mutex_lock(&repo->lock);
}

void st_repo_unlock(StRepository *repo) {
    if (repo) st_mutex_unlock(&repo->lock);
}

const StInvertedIndex *st_repo_get_index(const StRepository *repo) { return repo ? repo->index : NULL; }
const char *st_repo_get_papers_dir(const StRepository *repo) { return repo ? repo->papers_dir : "data/papers"; }
const char *st_repo_get_db_path(const StRepository *repo) { return repo ? repo->db_path : "data/scholartrace.db"; }
int st_repo_get_k(const StRepository *repo) { return repo ? repo->k : ST_DEFAULT_K; }
int st_repo_get_w(const StRepository *repo) { return repo ? repo->w : ST_DEFAULT_W; }

size_t st_get_process_rss_kb(void) {
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS pmc;
    memset(&pmc, 0, sizeof(pmc));
    pmc.cb = sizeof(pmc);
    if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc))) {
        return (size_t)(pmc.WorkingSetSize / 1024);
    }
    return 0;
#else
    FILE *fp = fopen("/proc/self/status", "r");
    if (!fp) return 0;
    char line[256];
    size_t rss = 0;
    while (fgets(line, sizeof(line), fp)) {
        if (strncmp(line, "VmRSS:", 6) == 0) {
            unsigned long kb = 0;
            if (sscanf(line + 6, "%lu", &kb) == 1) rss = (size_t)kb;
            break;
        }
    }
    fclose(fp);
    return rss;
#endif
}

int st_repo_get_storage_stats(StRepository *repo, StStorageStats *out_stats) {
    if (!repo || !out_stats) return -1;
    memset(out_stats, 0, sizeof(*out_stats));
    struct stat st;
    if (repo->db_path && stat(repo->db_path, &st) == 0) {
        out_stats->db_size_bytes = (size_t)st.st_size;
    }
    /* Include WAL file if present */
    if (repo->db_path) {
        char wal_path[520];
        snprintf(wal_path, sizeof(wal_path), "%s-wal", repo->db_path);
        if (stat(wal_path, &st) == 0) out_stats->db_size_bytes += (size_t)st.st_size;
    }
    out_stats->papers_dir_bytes = st_dir_disk_usage_bytes(repo->papers_dir);
    out_stats->total_storage_bytes = out_stats->db_size_bytes + out_stats->papers_dir_bytes;
    st_mutex_lock(&repo->lock);
    out_stats->lru_cached_docs = repo->tokenized_loaded_count;
    out_stats->lru_cap = repo->tokenized_lru_cap;
    st_mutex_unlock(&repo->lock);
    out_stats->process_rss_kb = st_get_process_rss_kb();
    return 0;
}

const StPaperRecord *st_repo_find_paper(const StRepository *repo, const char *paper_id) {
    if (!repo || !paper_id) return NULL;
    for (size_t i = 0; i < repo->paper_count; i++) {
        if (strcmp(repo->papers[i].id, paper_id) == 0) return &repo->papers[i];
    }
    return NULL;
}

const StPaperRecord *st_repo_find_by_source_url(const StRepository *repo, const char *source_url) {
    if (!repo || !source_url) return NULL;
    for (size_t i = 0; i < repo->paper_count; i++) {
        if (repo->papers[i].source_url && strcmp(repo->papers[i].source_url, source_url) == 0) {
            return &repo->papers[i];
        }
    }
    return NULL;
}

const StPaperRecord *st_repo_find_by_doi(const StRepository *repo, const char *doi) {
    if (!repo || !doi || !*doi) return NULL;
    char norm[256];
    st_normalize_doi(doi, norm, sizeof(norm));
    if (!norm[0]) return NULL;
    char rec_norm[256];
    for (size_t i = 0; i < repo->paper_count; i++) {
        if (!repo->papers[i].doi) continue;
        st_normalize_doi(repo->papers[i].doi, rec_norm, sizeof(rec_norm));
        if (rec_norm[0] && strcmp(norm, rec_norm) == 0) {
            return &repo->papers[i];
        }
    }
    return NULL;
}

const StPaperRecord *st_repo_find_by_openalex_id(const StRepository *repo, const char *openalex_id) {
    if (!repo || !openalex_id || !*openalex_id) return NULL;
    for (size_t i = 0; i < repo->paper_count; i++) {
        if (repo->papers[i].openalex_id && strcasecmp(repo->papers[i].openalex_id, openalex_id) == 0) {
            return &repo->papers[i];
        }
    }
    return NULL;
}

const StPaperRecord *st_repo_find_by_arxiv_id(const StRepository *repo, const char *arxiv_id) {
    if (!repo || !arxiv_id || !*arxiv_id) return NULL;
    /* Strip trailing version suffix vN for comparison */
    char clean_q[64];
    snprintf(clean_q, sizeof(clean_q), "%s", arxiv_id);
    char *vpos = strchr(clean_q, 'v');
    if (vpos && vpos > clean_q && isdigit((unsigned char)vpos[1])) *vpos = '\0';

    for (size_t i = 0; i < repo->paper_count; i++) {
        if (!repo->papers[i].arxiv_id) continue;
        char clean_r[64];
        snprintf(clean_r, sizeof(clean_r), "%s", repo->papers[i].arxiv_id);
        char *rv = strchr(clean_r, 'v');
        if (rv && rv > clean_r && isdigit((unsigned char)rv[1])) *rv = '\0';
        if (strcasecmp(clean_q, clean_r) == 0) return &repo->papers[i];
    }
    return NULL;
}

const StPaperRecord *st_repo_find_by_pmcid(const StRepository *repo, const char *pmcid) {
    if (!repo || !pmcid || !*pmcid) return NULL;
    for (size_t i = 0; i < repo->paper_count; i++) {
        if (repo->papers[i].pmcid && strcasecmp(repo->papers[i].pmcid, pmcid) == 0) {
            return &repo->papers[i];
        }
    }
    return NULL;
}

const StPaperRecord *st_repo_find_by_core_id(const StRepository *repo, const char *core_id) {
    if (!repo || !core_id || !*core_id) return NULL;
    for (size_t i = 0; i < repo->paper_count; i++) {
        if (repo->papers[i].core_id && strcmp(repo->papers[i].core_id, core_id) == 0) {
            return &repo->papers[i];
        }
    }
    return NULL;
}

const StPaperRecord *st_repo_find_by_checksum(const StRepository *repo, const char *checksum) {
    if (!repo || !checksum || !*checksum) return NULL;
    for (size_t i = 0; i < repo->paper_count; i++) {
        if (repo->papers[i].content_checksum && strcasecmp(repo->papers[i].content_checksum, checksum) == 0) {
            return &repo->papers[i];
        }
    }
    return NULL;
}

const StPaperRecord *st_repo_find_by_title_year(const StRepository *repo, const char *title, int has_year, int year) {
    if (!repo || !title || !*title) return NULL;
    char qkey[256];
    normalize_title_key(title, qkey, sizeof(qkey));
    if (strlen(qkey) < 10) return NULL;

    char rkey[256];
    for (size_t i = 0; i < repo->paper_count; i++) {
        if (!repo->papers[i].title) continue;
        if (has_year && year > 0 && repo->papers[i].has_year && repo->papers[i].year != year) continue;
        normalize_title_key(repo->papers[i].title, rkey, sizeof(rkey));
        if (rkey[0] && strcmp(qkey, rkey) == 0) {
            return &repo->papers[i];
        }
    }
    return NULL;
}

char *st_repo_cache_get(StRepository *repo, const char *cache_key) {
    if (!repo || !cache_key || !*cache_key) return NULL;
    st_mutex_lock(&repo->lock);
    char *result = NULL;
    sqlite3_stmt *stmt = NULL;
    time_t now = time(NULL);
    if (sqlite3_prepare_v2(
            repo->db,
            "SELECT response_json FROM search_cache WHERE cache_key = ? AND expires_at > ?;",
            -1, &stmt, NULL) == SQLITE_OK) {
        sqlite3_bind_text(stmt, 1, cache_key, -1, SQLITE_STATIC);
        sqlite3_bind_int64(stmt, 2, (sqlite3_int64)now);
        if (sqlite3_step(stmt) == SQLITE_ROW) {
            const char *txt = col_text(stmt, 0);
            if (txt) result = st_strdup(txt);
        }
        sqlite3_finalize(stmt);
    }
    st_mutex_unlock(&repo->lock);
    return result;
}

int st_repo_cache_put(StRepository *repo, const char *cache_key, const char *provider, const char *response_json, int ttl_seconds) {
    if (!repo || !cache_key || !response_json) return -1;
    st_mutex_lock(&repo->lock);
    time_t now = time(NULL);
    time_t exp = now + (ttl_seconds > 0 ? ttl_seconds : 1800);
    sqlite3_stmt *stmt = NULL;
    int rc = -1;
    if (sqlite3_prepare_v2(
            repo->db,
            "INSERT OR REPLACE INTO search_cache (cache_key, provider, response_json, created_at, expires_at) "
            "VALUES (?, ?, ?, ?, ?);",
            -1, &stmt, NULL) == SQLITE_OK) {
        sqlite3_bind_text(stmt, 1, cache_key, -1, SQLITE_STATIC);
        sqlite3_bind_text(stmt, 2, provider ? provider : "unknown", -1, SQLITE_STATIC);
        sqlite3_bind_text(stmt, 3, response_json, -1, SQLITE_STATIC);
        sqlite3_bind_int64(stmt, 4, (sqlite3_int64)now);
        sqlite3_bind_int64(stmt, 5, (sqlite3_int64)exp);
        if (sqlite3_step(stmt) == SQLITE_DONE) rc = 0;
        sqlite3_finalize(stmt);
    }
    st_mutex_unlock(&repo->lock);
    return rc;
}

int st_repo_ref_cache_get(StRepository *repo, const char *ref_key, char **out_json) {
    if (out_json) *out_json = NULL;
    if (!repo || !repo->db || !ref_key || !*ref_key || !out_json) return -1;

    st_mutex_lock(&repo->lock);
    time_t now = time(NULL);
    sqlite3_stmt *stmt = NULL;
    int rc = -1;
    if (sqlite3_prepare_v2(
            repo->db,
            "SELECT resolved_json FROM ref_resolution_cache WHERE ref_key = ? AND expires_at > ? LIMIT 1;",
            -1, &stmt, NULL) == SQLITE_OK) {
        sqlite3_bind_text(stmt, 1, ref_key, -1, SQLITE_STATIC);
        sqlite3_bind_int64(stmt, 2, (sqlite3_int64)now);
        if (sqlite3_step(stmt) == SQLITE_ROW) {
            const char *txt = (const char *)sqlite3_column_text(stmt, 0);
            if (txt) {
                *out_json = st_strdup(txt);
                rc = (*out_json != NULL) ? 0 : -1;
            }
        }
        sqlite3_finalize(stmt);
    }
    st_mutex_unlock(&repo->lock);
    return rc;
}

int st_repo_ref_cache_put(StRepository *repo, const char *ref_key, const char *resolved_json, int ttl_seconds) {
    if (!repo || !repo->db || !ref_key || !*ref_key || !resolved_json) return -1;

    st_mutex_lock(&repo->lock);
    time_t now = time(NULL);
    time_t exp = now + (ttl_seconds > 0 ? ttl_seconds : (7 * 86400));
    sqlite3_stmt *stmt = NULL;
    int rc = -1;
    if (sqlite3_prepare_v2(
            repo->db,
            "INSERT OR REPLACE INTO ref_resolution_cache (ref_key, resolved_json, updated_at, expires_at) "
            "VALUES (?, ?, ?, ?);",
            -1, &stmt, NULL) == SQLITE_OK) {
        sqlite3_bind_text(stmt, 1, ref_key, -1, SQLITE_STATIC);
        sqlite3_bind_text(stmt, 2, resolved_json, -1, SQLITE_STATIC);
        sqlite3_bind_int64(stmt, 3, (sqlite3_int64)now);
        sqlite3_bind_int64(stmt, 4, (sqlite3_int64)exp);
        if (sqlite3_step(stmt) == SQLITE_DONE) rc = 0;
        sqlite3_finalize(stmt);
    }
    st_mutex_unlock(&repo->lock);
    return rc;
}

const StTokenizedDoc *st_repo_doc_lookup_cb(const char *doc_id, void *ctx) {
    StRepository *repo = (StRepository *)ctx;
    if (!repo || !doc_id) return NULL;
    for (size_t i = 0; i < repo->paper_count; i++) {
        if (strcmp(repo->papers[i].id, doc_id) == 0) {
            return ensure_tokenized_loaded(repo, &repo->papers[i]);
        }
    }
    return NULL;
}

const char *st_repo_title_lookup_cb(const char *doc_id, void *ctx) {
    const StRepository *repo = (const StRepository *)ctx;
    const StPaperRecord *rec = st_repo_find_paper(repo, doc_id);
    return rec ? rec->title : doc_id;
}

static int persist_fingerprints_for_doc(sqlite3 *db, const char *doc_id, const StFingerprint *fps, size_t fp_count, size_t *out_stored) {
    sqlite3_stmt *del_stmt = NULL;
    if (sqlite3_prepare_v2(db, "DELETE FROM fingerprints WHERE doc_id = ?;", -1, &del_stmt, NULL) != SQLITE_OK) {
        return -1;
    }
    sqlite3_bind_text(del_stmt, 1, doc_id, -1, SQLITE_STATIC);
    sqlite3_step(del_stmt);
    sqlite3_finalize(del_stmt);

    sqlite3_stmt *ins_stmt = NULL;
    if (sqlite3_prepare_v2(
            db,
            "INSERT INTO fingerprints (fingerprint_hash, doc_id, token_position) VALUES (?, ?, ?);",
            -1, &ins_stmt, NULL) != SQLITE_OK) {
        return -1;
    }

    /* Cap per-doc repeated fingerprints consistently with StInvertedIndex */
    size_t stored = 0;
    /* Simple open-addressed per-doc occurrence counter */
    size_t cap = 64;
    while (cap < fp_count * 2 + 16) cap <<= 1;
    uint64_t *keys = (uint64_t *)calloc(cap, sizeof(uint64_t));
    unsigned int *cnts = (unsigned int *)calloc(cap, sizeof(unsigned int));
    unsigned char *used = (unsigned char *)calloc(cap, 1);

    for (size_t i = 0; i < fp_count; i++) {
        uint64_t h = fps[i].hash_value;
        size_t slot = (size_t)((h ^ (h >> 30)) & (cap - 1));
        while (used[slot] && keys[slot] != h) slot = (slot + 1) & (cap - 1);
        if (!used[slot]) {
            used[slot] = 1;
            keys[slot] = h;
            cnts[slot] = 1;
        } else {
            cnts[slot]++;
        }
        if (cnts[slot] > ST_MAX_POSTINGS_PER_DOC_FP) continue;

        sqlite3_reset(ins_stmt);
        sqlite3_bind_int64(ins_stmt, 1, (sqlite3_int64)h);
        sqlite3_bind_text(ins_stmt, 2, doc_id, -1, SQLITE_STATIC);
        sqlite3_bind_int64(ins_stmt, 3, (sqlite3_int64)fps[i].position);
        if (sqlite3_step(ins_stmt) != SQLITE_DONE) {
            free(keys);
            free(cnts);
            free(used);
            sqlite3_finalize(ins_stmt);
            return -1;
        }
        stored++;
    }

    free(keys);
    free(cnts);
    free(used);
    sqlite3_finalize(ins_stmt);
    if (out_stored) *out_stored = stored;
    return 0;
}

int st_repo_add_paper_v2(
    StRepository *repo,
    const StParsedDoc *parsed,
    const StPaperAddParams *params,
    bool *out_was_duplicate,
    char *out_paper_id,
    size_t out_paper_id_sz,
    char *err_buf,
    size_t err_sz
) {
    if (out_was_duplicate) *out_was_duplicate = false;
    if (!repo || !parsed || parsed->page_count == 0 || !params) {
        set_err(err_buf, err_sz, "Invalid paper payload.");
        return -1;
    }

    char doc_id[64];
    bool is_explicit = (params->explicit_id && params->explicit_id[0] != '\0');
    if (is_explicit) {
        snprintf(doc_id, sizeof(doc_id), "%s", params->explicit_id);
    } else {
        generate_id("paper", doc_id, sizeof(doc_id));
    }

    StTokenizedDoc tok;
    if (st_tokenize_parsed_doc(parsed, doc_id, false, false, &tok) != 0 || tok.token_count == 0) {
        st_tokenized_doc_free(&tok);
        set_err(err_buf, err_sz, "Reference paper contains no extractable word tokens.");
        return -1;
    }

    /* Compute SHA-256 content checksum of canonical extracted full_text */
    char checksum[65];
    st_sha256_hex(tok.full_text, tok.full_text_len, checksum);

    char norm_doi[256] = {0};
    if (params->doi && params->doi[0]) {
        st_normalize_doi(params->doi, norm_doi, sizeof(norm_doi));
    }

    /* Primary deduplication using stable identifiers and content checksum (skip if explicit_id replacement) */
    if (!is_explicit) {
        st_mutex_lock(&repo->lock);
        const StPaperRecord *dup = NULL;
        if (norm_doi[0]) dup = st_repo_find_by_doi(repo, norm_doi);
        if (!dup && params->openalex_id && params->openalex_id[0]) {
            dup = st_repo_find_by_openalex_id(repo, params->openalex_id);
        }
        if (!dup && params->arxiv_id && params->arxiv_id[0]) {
            dup = st_repo_find_by_arxiv_id(repo, params->arxiv_id);
        }
        if (!dup && params->pmcid && params->pmcid[0]) {
            dup = st_repo_find_by_pmcid(repo, params->pmcid);
        }
        if (!dup && params->core_id && params->core_id[0]) {
            dup = st_repo_find_by_core_id(repo, params->core_id);
        }
        if (!dup) {
            dup = st_repo_find_by_checksum(repo, checksum);
        }
        if (dup) {
            if (out_was_duplicate) *out_was_duplicate = true;
            if (out_paper_id && out_paper_id_sz > 0) snprintf(out_paper_id, out_paper_id_sz, "%s", dup->id);
            st_mutex_unlock(&repo->lock);
            st_tokenized_doc_free(&tok);
            return 0;
        }
        st_mutex_unlock(&repo->lock);
    }

    StKGramHash *kgrams = NULL;
    size_t kgram_cnt = 0;
    st_compute_rolling_hashes(tok.tokens, tok.token_count, (size_t)repo->k, true, &kgrams, &kgram_cnt);

    StFingerprint *fps = NULL;
    size_t fp_cnt = 0;
    st_winnow(kgrams, kgram_cnt, (size_t)repo->w, &fps, &fp_cnt);
    free(kgrams);

    const char *clean_title = (params->title && *params->title)
                                  ? params->title
                                  : (params->original_filename ? params->original_filename : "Untitled Reference");
    const char *clean_source_type = "uploaded_reference";
    if (params->source_type && (strcmp(params->source_type, "arxiv_open_access") == 0 ||
                                strcmp(params->source_type, "openalex_open_access") == 0 ||
                                strcmp(params->source_type, "online_open_access") == 0 ||
                                strcmp(params->source_type, "synthetic_demo") == 0 ||
                                strcmp(params->source_type, "uploaded_reference") == 0)) {
        clean_source_type = params->source_type;
    }
    const char *clean_provider = (params->provider && *params->provider) ? params->provider : "local";
    const char *clean_status = (params->indexing_status && *params->indexing_status) ? params->indexing_status : "indexed";

    char *authors_json = authors_csv_to_json(params->authors_csv);
    char *spans_json = serialize_page_spans_json(tok.page_spans, tok.page_count);
    char created_at[40];
    format_utc_iso8601(created_at, sizeof(created_at));

    st_mutex_lock(&repo->lock);

    sqlite3_exec(repo->db, "BEGIN IMMEDIATE;", NULL, NULL, NULL);
    sqlite3_stmt *del_p = NULL;
    sqlite3_prepare_v2(repo->db, "DELETE FROM papers WHERE id = ?;", -1, &del_p, NULL);
    if (del_p) {
        sqlite3_bind_text(del_p, 1, doc_id, -1, SQLITE_STATIC);
        sqlite3_step(del_p);
        sqlite3_finalize(del_p);
    }

    const char *ins_sql =
        "INSERT INTO papers ("
        " id, title, authors_json, year, doi, source_url, license, source_type,"
        " file_format, original_filename, stored_file_path, page_count, token_count,"
        " fingerprint_count, full_text, page_spans_json, indexed, created_at,"
        " openalex_id, arxiv_id, semantic_scholar_id, provider, venue, abstract,"
        " open_access, oa_url, pdf_url, indexing_status, import_timestamp,"
        " content_checksum, extracted_text_path, pmcid, core_id, subject"
        ") VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, 1, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?);";

    sqlite3_stmt *stmt = NULL;
    int rc = sqlite3_prepare_v2(repo->db, ins_sql, -1, &stmt, NULL);
    if (rc != SQLITE_OK) {
        sqlite3_exec(repo->db, "ROLLBACK;", NULL, NULL, NULL);
        st_mutex_unlock(&repo->lock);
        free(fps);
        free(authors_json);
        free(spans_json);
        st_tokenized_doc_free(&tok);
        set_err(err_buf, err_sz, sqlite3_errmsg(repo->db));
        return -1;
    }

    sqlite3_bind_text(stmt, 1, doc_id, -1, SQLITE_STATIC);
    sqlite3_bind_text(stmt, 2, clean_title, -1, SQLITE_STATIC);
    sqlite3_bind_text(stmt, 3, authors_json, -1, SQLITE_STATIC);
    if (params->has_year && params->year > 0) sqlite3_bind_int(stmt, 4, params->year); else sqlite3_bind_null(stmt, 4);
    if (norm_doi[0]) sqlite3_bind_text(stmt, 5, norm_doi, -1, SQLITE_STATIC); else sqlite3_bind_null(stmt, 5);
    if (params->source_url && *params->source_url) sqlite3_bind_text(stmt, 6, params->source_url, -1, SQLITE_STATIC); else sqlite3_bind_null(stmt, 6);
    if (params->license_info && *params->license_info) sqlite3_bind_text(stmt, 7, params->license_info, -1, SQLITE_STATIC); else sqlite3_bind_null(stmt, 7);
    sqlite3_bind_text(stmt, 8, clean_source_type, -1, SQLITE_STATIC);
    sqlite3_bind_text(stmt, 9, parsed->file_format, -1, SQLITE_STATIC);
    if (params->original_filename && *params->original_filename) sqlite3_bind_text(stmt, 10, params->original_filename, -1, SQLITE_STATIC); else sqlite3_bind_null(stmt, 10);
    if (params->stored_file_path && *params->stored_file_path) sqlite3_bind_text(stmt, 11, params->stored_file_path, -1, SQLITE_STATIC); else sqlite3_bind_null(stmt, 11);
    sqlite3_bind_int(stmt, 12, (int)parsed->page_count);
    sqlite3_bind_int64(stmt, 13, (sqlite3_int64)tok.token_count);
    sqlite3_bind_int64(stmt, 14, (sqlite3_int64)fp_cnt);
    sqlite3_bind_text(stmt, 15, tok.full_text, (int)tok.full_text_len, SQLITE_STATIC);
    sqlite3_bind_text(stmt, 16, spans_json, -1, SQLITE_STATIC);
    sqlite3_bind_text(stmt, 17, created_at, -1, SQLITE_STATIC);
    if (params->openalex_id && *params->openalex_id) sqlite3_bind_text(stmt, 18, params->openalex_id, -1, SQLITE_STATIC); else sqlite3_bind_null(stmt, 18);
    if (params->arxiv_id && *params->arxiv_id) sqlite3_bind_text(stmt, 19, params->arxiv_id, -1, SQLITE_STATIC); else sqlite3_bind_null(stmt, 19);
    if (params->semantic_scholar_id && *params->semantic_scholar_id) sqlite3_bind_text(stmt, 20, params->semantic_scholar_id, -1, SQLITE_STATIC); else sqlite3_bind_null(stmt, 20);
    sqlite3_bind_text(stmt, 21, clean_provider, -1, SQLITE_STATIC);
    if (params->venue && *params->venue) sqlite3_bind_text(stmt, 22, params->venue, -1, SQLITE_STATIC); else sqlite3_bind_null(stmt, 22);
    if (params->abstract_text && *params->abstract_text) sqlite3_bind_text(stmt, 23, params->abstract_text, -1, SQLITE_STATIC); else sqlite3_bind_null(stmt, 23);
    sqlite3_bind_int(stmt, 24, params->open_access ? 1 : 0);
    if (params->oa_url && *params->oa_url) sqlite3_bind_text(stmt, 25, params->oa_url, -1, SQLITE_STATIC); else sqlite3_bind_null(stmt, 25);
    if (params->pdf_url && *params->pdf_url) sqlite3_bind_text(stmt, 26, params->pdf_url, -1, SQLITE_STATIC); else sqlite3_bind_null(stmt, 26);
    sqlite3_bind_text(stmt, 27, clean_status, -1, SQLITE_STATIC);
    sqlite3_bind_text(stmt, 28, created_at, -1, SQLITE_STATIC);
    sqlite3_bind_text(stmt, 29, checksum, -1, SQLITE_STATIC);
    if (params->extracted_text_path && *params->extracted_text_path) sqlite3_bind_text(stmt, 30, params->extracted_text_path, -1, SQLITE_STATIC); else sqlite3_bind_null(stmt, 30);
    if (params->pmcid && *params->pmcid) sqlite3_bind_text(stmt, 31, params->pmcid, -1, SQLITE_STATIC); else sqlite3_bind_null(stmt, 31);
    if (params->core_id && *params->core_id) sqlite3_bind_text(stmt, 32, params->core_id, -1, SQLITE_STATIC); else sqlite3_bind_null(stmt, 32);
    if (params->subject && *params->subject) sqlite3_bind_text(stmt, 33, params->subject, -1, SQLITE_STATIC); else sqlite3_bind_null(stmt, 33);

    int step_rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);

    size_t stored_fps = 0;
    if (step_rc != SQLITE_DONE || persist_fingerprints_for_doc(repo->db, doc_id, fps, fp_cnt, &stored_fps) != 0) {
        sqlite3_exec(repo->db, "ROLLBACK;", NULL, NULL, NULL);
        st_mutex_unlock(&repo->lock);
        free(fps);
        free(authors_json);
        free(spans_json);
        st_tokenized_doc_free(&tok);
        set_err(err_buf, err_sz, "Failed writing paper and fingerprints to SQLite.");
        return -1;
    }

    sqlite3_stmt *upd = NULL;
    if (sqlite3_prepare_v2(repo->db, "UPDATE papers SET fingerprint_count = ? WHERE id = ?;", -1, &upd, NULL) == SQLITE_OK) {
        sqlite3_bind_int64(upd, 1, (sqlite3_int64)stored_fps);
        sqlite3_bind_text(upd, 2, doc_id, -1, SQLITE_STATIC);
        sqlite3_step(upd);
        sqlite3_finalize(upd);
    }
    sqlite3_exec(repo->db, "COMMIT;", NULL, NULL, NULL);

    /* Incremental update of live in-memory inverted index (NO full index rebuild!) */
    size_t mem_inserted = 0;
    st_index_insert_document(repo->index, doc_id, fps, fp_cnt, &mem_inserted);
    free(fps);

    /* Replace if already in memory cache, else append */
    StPaperRecord *target = NULL;
    for (size_t i = 0; i < repo->paper_count; i++) {
        if (strcmp(repo->papers[i].id, doc_id) == 0) {
            if (repo->papers[i].tokenized_loaded && repo->tokenized_loaded_count > 0) {
                repo->tokenized_loaded_count--;
            }
            paper_record_free(&repo->papers[i]);
            target = &repo->papers[i];
            break;
        }
    }
    if (!target) {
        if (repo->paper_count == repo->paper_cap) {
            size_t next = (repo->paper_cap == 0) ? 32 : (repo->paper_cap * 2);
            repo->papers = (StPaperRecord *)realloc(repo->papers, next * sizeof(StPaperRecord));
            repo->paper_cap = next;
        }
        target = &repo->papers[repo->paper_count++];
        memset(target, 0, sizeof(*target));
    }

    target->id = st_strdup(doc_id);
    target->title = st_strdup(clean_title);
    target->authors_json = authors_json;
    target->has_year = params->has_year && params->year > 0;
    target->year = params->year;
    target->doi = norm_doi[0] ? st_strdup(norm_doi) : NULL;
    target->openalex_id = (params->openalex_id && *params->openalex_id) ? st_strdup(params->openalex_id) : NULL;
    target->arxiv_id = (params->arxiv_id && *params->arxiv_id) ? st_strdup(params->arxiv_id) : NULL;
    target->semantic_scholar_id = (params->semantic_scholar_id && *params->semantic_scholar_id) ? st_strdup(params->semantic_scholar_id) : NULL;
    target->pmcid = (params->pmcid && *params->pmcid) ? st_strdup(params->pmcid) : NULL;
    target->core_id = (params->core_id && *params->core_id) ? st_strdup(params->core_id) : NULL;
    target->subject = (params->subject && *params->subject) ? st_strdup(params->subject) : NULL;
    target->provider = st_strdup(clean_provider);
    target->venue = (params->venue && *params->venue) ? st_strdup(params->venue) : NULL;
    target->abstract_text = (params->abstract_text && *params->abstract_text) ? st_strdup(params->abstract_text) : NULL;
    target->open_access = params->open_access;
    target->oa_url = (params->oa_url && *params->oa_url) ? st_strdup(params->oa_url) : NULL;
    target->pdf_url = (params->pdf_url && *params->pdf_url) ? st_strdup(params->pdf_url) : NULL;
    target->indexing_status = st_strdup(clean_status);
    target->import_timestamp = st_strdup(created_at);
    target->content_checksum = st_strdup(checksum);
    target->extracted_text_path = (params->extracted_text_path && *params->extracted_text_path) ? st_strdup(params->extracted_text_path) : NULL;
    target->source_url = (params->source_url && *params->source_url) ? st_strdup(params->source_url) : NULL;
    target->license_info = (params->license_info && *params->license_info) ? st_strdup(params->license_info) : NULL;
    target->source_type = st_strdup(clean_source_type);
    target->file_format = st_strdup(parsed->file_format);
    target->original_filename = (params->original_filename && *params->original_filename) ? st_strdup(params->original_filename) : NULL;
    target->stored_file_path = (params->stored_file_path && *params->stored_file_path) ? st_strdup(params->stored_file_path) : NULL;
    target->page_count = (int)parsed->page_count;
    target->token_count = tok.token_count;
    target->fingerprint_count = mem_inserted;
    target->indexed = true;
    target->created_at = st_strdup(created_at);
    /* Keep tokenized doc in RAM only within bounded LRU budget */
    if (repo->tokenized_loaded_count < repo->tokenized_lru_cap) {
        target->tokenized = tok;
        target->tokenized_loaded = true;
        target->lru_stamp = ++repo->lru_clock;
        repo->tokenized_loaded_count++;
    } else {
        st_tokenized_doc_free(&tok);
        target->tokenized_loaded = false;
        target->lru_stamp = 0;
    }
    free(spans_json);

    st_mutex_unlock(&repo->lock);

    if (out_paper_id && out_paper_id_sz > 0) {
        snprintf(out_paper_id, out_paper_id_sz, "%s", doc_id);
    }
    return 0;
}

int st_repo_add_paper(
    StRepository *repo,
    const StParsedDoc *parsed,
    const char *title,
    const char *authors_csv,
    int has_year,
    int year,
    const char *doi,
    const char *source_url,
    const char *license_info,
    const char *source_type,
    const char *original_filename,
    const char *stored_file_path,
    const char *explicit_id,
    char *out_paper_id,
    size_t out_paper_id_sz,
    char *err_buf,
    size_t err_sz
) {
    StPaperAddParams params;
    memset(&params, 0, sizeof(params));
    params.title = title;
    params.authors_csv = authors_csv;
    params.has_year = has_year;
    params.year = year;
    params.doi = doi;
    params.provider = (source_type && strcmp(source_type, "arxiv_open_access") == 0) ? "arxiv" : "local";
    params.open_access = (source_type && strcmp(source_type, "arxiv_open_access") == 0);
    params.indexing_status = "indexed";
    params.source_url = source_url;
    params.license_info = license_info;
    params.source_type = source_type;
    params.original_filename = original_filename;
    params.stored_file_path = stored_file_path;
    params.explicit_id = explicit_id;
    return st_repo_add_paper_v2(repo, parsed, &params, NULL, out_paper_id, out_paper_id_sz, err_buf, err_sz);
}

bool st_repo_remove_paper(StRepository *repo, const char *paper_id) {
    if (!repo || !paper_id) return false;
    st_mutex_lock(&repo->lock);

    int found = -1;
    for (size_t i = 0; i < repo->paper_count; i++) {
        if (strcmp(repo->papers[i].id, paper_id) == 0) {
            found = (int)i;
            break;
        }
    }
    if (found < 0) {
        st_mutex_unlock(&repo->lock);
        return false;
    }

    sqlite3_exec(repo->db, "BEGIN IMMEDIATE;", NULL, NULL, NULL);
    sqlite3_stmt *s1 = NULL;
    if (sqlite3_prepare_v2(repo->db, "DELETE FROM fingerprints WHERE doc_id = ?;", -1, &s1, NULL) == SQLITE_OK) {
        sqlite3_bind_text(s1, 1, paper_id, -1, SQLITE_STATIC);
        sqlite3_step(s1);
        sqlite3_finalize(s1);
    }
    sqlite3_stmt *s2 = NULL;
    if (sqlite3_prepare_v2(repo->db, "DELETE FROM papers WHERE id = ?;", -1, &s2, NULL) == SQLITE_OK) {
        sqlite3_bind_text(s2, 1, paper_id, -1, SQLITE_STATIC);
        sqlite3_step(s2);
        sqlite3_finalize(s2);
    }
    sqlite3_exec(repo->db, "COMMIT;", NULL, NULL, NULL);

    st_index_remove_document(repo->index, paper_id);
    if (repo->papers[found].tokenized_loaded && repo->tokenized_loaded_count > 0) {
        repo->tokenized_loaded_count--;
    }
    paper_record_free(&repo->papers[found]);
    if ((size_t)found < repo->paper_count - 1) {
        repo->papers[found] = repo->papers[repo->paper_count - 1];
    }
    repo->paper_count--;

    st_mutex_unlock(&repo->lock);
    return true;
}

int st_repo_rebuild_index(StRepository *repo, size_t *out_docs, size_t *out_postings) {
    if (!repo) return -1;
    st_mutex_lock(&repo->lock);

    st_index_clear(repo->index);
    sqlite3_exec(repo->db, "BEGIN IMMEDIATE;", NULL, NULL, NULL);
    sqlite3_exec(repo->db, "DELETE FROM fingerprints;", NULL, NULL, NULL);

    size_t total_postings = 0;
    size_t docs_rebuilt = 0;

    sqlite3_stmt *upd = NULL;
    sqlite3_prepare_v2(repo->db, "UPDATE papers SET token_count = ?, fingerprint_count = ? WHERE id = ?;", -1, &upd, NULL);

    for (size_t i = 0; i < repo->paper_count; i++) {
        StPaperRecord *rec = &repo->papers[i];
        if (!rec->indexed) continue;
        const StTokenizedDoc *tdoc = ensure_tokenized_loaded(repo, rec);
        if (!tdoc) continue;

        StKGramHash *kgrams = NULL;
        size_t kcnt = 0;
        st_compute_rolling_hashes(tdoc->tokens, tdoc->token_count, (size_t)repo->k, true, &kgrams, &kcnt);

        StFingerprint *fps = NULL;
        size_t fcnt = 0;
        st_winnow(kgrams, kcnt, (size_t)repo->w, &fps, &fcnt);
        free(kgrams);

        size_t stored = 0;
        persist_fingerprints_for_doc(repo->db, rec->id, fps, fcnt, &stored);

        size_t inserted = 0;
        st_index_insert_document(repo->index, rec->id, fps, fcnt, &inserted);
        free(fps);

        rec->token_count = tdoc->token_count;
        rec->fingerprint_count = inserted;
        if (upd) {
            sqlite3_reset(upd);
            sqlite3_bind_int64(upd, 1, (sqlite3_int64)rec->token_count);
            sqlite3_bind_int64(upd, 2, (sqlite3_int64)inserted);
            sqlite3_bind_text(upd, 3, rec->id, -1, SQLITE_STATIC);
            sqlite3_step(upd);
        }
        total_postings += inserted;
        docs_rebuilt++;
    }
    if (upd) sqlite3_finalize(upd);
    sqlite3_exec(repo->db, "COMMIT;", NULL, NULL, NULL);

    st_mutex_unlock(&repo->lock);
    if (out_docs) *out_docs = docs_rebuilt;
    if (out_postings) *out_postings = total_postings;
    return 0;
}

/* --- SSRF-Hardened arXiv Validation & Open-Access Import --- */

static bool is_valid_arxiv_id(const char *s) {
    if (!s || !*s) return false;
    size_t len = strlen(s);
    if (len < 9 || len > 32) return false;

    /* New-style: YYMM.NNNN[N][vN] */
    if (isdigit((unsigned char)s[0]) && isdigit((unsigned char)s[1]) &&
        isdigit((unsigned char)s[2]) && isdigit((unsigned char)s[3]) && s[4] == '.') {
        size_t i = 5;
        size_t digits = 0;
        while (i < len && isdigit((unsigned char)s[i])) { i++; digits++; }
        if (digits < 4 || digits > 5) return false;
        if (i == len) return true;
        if (s[i] == 'v' && i + 1 < len) {
            i++;
            while (i < len && isdigit((unsigned char)s[i])) i++;
            return i == len;
        }
        return false;
    }

    /* Old-style: cat/NNNNNNN[vN] */
    const char *slash = strchr(s, '/');
    if (slash && slash > s) {
        for (const char *p = s; p < slash; p++) {
            if (!(islower((unsigned char)*p) || *p == '-' || *p == '.' || isupper((unsigned char)*p))) {
                return false;
            }
        }
        const char *num = slash + 1;
        size_t digits = 0;
        while (*num && isdigit((unsigned char)*num)) { num++; digits++; }
        if (digits != 7) return false;
        if (*num == '\0') return true;
        if (*num == 'v' && num[1] != '\0') {
            num++;
            while (*num && isdigit((unsigned char)*num)) num++;
            return *num == '\0';
        }
    }
    return false;
}

int st_validate_arxiv_input(const char *input, char *out_arxiv_id, size_t out_sz, char *err_buf, size_t err_sz) {
    if (!input || !*input) {
        set_err(err_buf, err_sz, "Provide an arXiv identifier (e.g., 1706.03762) or https://arxiv.org URL.");
        return -1;
    }

    /* Trim whitespace */
    while (*input && isspace((unsigned char)*input)) input++;
    char buf[512];
    snprintf(buf, sizeof(buf), "%s", input);
    size_t len = strlen(buf);
    while (len > 0 && isspace((unsigned char)buf[len - 1])) buf[--len] = '\0';

    /* Strip optional "arXiv:" prefix */
    const char *candidate = buf;
    if (len > 6 && (buf[0] == 'a' || buf[0] == 'A') && (buf[1] == 'r' || buf[1] == 'R') &&
        (buf[2] == 'x' || buf[2] == 'X') && (buf[3] == 'i' || buf[3] == 'I') &&
        (buf[4] == 'v' || buf[4] == 'V') && buf[5] == ':') {
        candidate = buf + 6;
        while (*candidate && isspace((unsigned char)*candidate)) candidate++;
    }
    if (is_valid_arxiv_id(candidate)) {
        snprintf(out_arxiv_id, out_sz, "%s", candidate);
        return 0;
    }

    /* Must be strictly https://arxiv.org/ or https://export.arxiv.org/ */
    const char *rest = NULL;
    if (strncmp(buf, "https://arxiv.org/", 18) == 0) {
        rest = buf + 18;
    } else if (strncmp(buf, "https://export.arxiv.org/", 25) == 0) {
        rest = buf + 25;
    } else if (strncmp(buf, "http://arxiv.org/", 17) == 0) {
        rest = buf + 17;
    } else {
        set_err(err_buf, err_sz,
                "Unsupported import host or URL scheme. For SSRF protection, external imports are "
                "restricted strictly to https://arxiv.org or bare arXiv identifiers.");
        return -1;
    }

    if (strncmp(rest, "abs/", 4) == 0) rest += 4;
    else if (strncmp(rest, "pdf/", 4) == 0) rest += 4;
    else if (strncmp(rest, "html/", 5) == 0) rest += 5;
    else {
        set_err(err_buf, err_sz, "Expected arXiv URL format: https://arxiv.org/abs/<id> or /pdf/<id>.pdf");
        return -1;
    }

    char id_buf[64];
    snprintf(id_buf, sizeof(id_buf), "%s", rest);
    /* Strip trailing .pdf or query string */
    char *q = strchr(id_buf, '?');
    if (q) *q = '\0';
    size_t ilen = strlen(id_buf);
    if (ilen > 4 && strcmp(id_buf + ilen - 4, ".pdf") == 0) {
        id_buf[ilen - 4] = '\0';
    }

    if (!is_valid_arxiv_id(id_buf)) {
        set_err(err_buf, err_sz, "Invalid arXiv identifier extracted from URL.");
        return -1;
    }
    snprintf(out_arxiv_id, out_sz, "%s", id_buf);
    return 0;
}

/* Cross-platform SSRF-hardened HTTPS download delegating to st_http_get(). */
static unsigned char *secure_curl_fetch(const char *url, size_t max_bytes, size_t *out_len, char *err_buf, size_t err_sz) {
    StHttpResponse resp;
    if (st_http_get(url, "arxiv", NULL, max_bytes, 40, 1, NULL, &resp) != 0 || !resp.body || resp.body_len == 0) {
        set_err(err_buf, err_sz,
                resp.error[0] ? resp.error
                              : "Failed to download from arXiv. Check network connectivity or upload the PDF locally.");
        st_http_response_free(&resp);
        return NULL;
    }
    unsigned char *buf = resp.body;
    *out_len = resp.body_len;
    resp.body = NULL;
    st_http_response_free(&resp);
    return buf;
}

static char *extract_xml_tag_text(const char *haystack, const char *open_tag, const char *close_tag) {
    const char *s = strstr(haystack, open_tag);
    if (!s) return NULL;
    s += strlen(open_tag);
    const char *e = strstr(s, close_tag);
    if (!e || e <= s) return NULL;

    size_t len = (size_t)(e - s);
    char *out = (char *)malloc(len + 1);
    if (!out) return NULL;
    size_t w = 0;
    bool prev_ws = true;
    for (size_t i = 0; i < len; i++) {
        if (isspace((unsigned char)s[i])) {
            if (!prev_ws) { out[w++] = ' '; prev_ws = true; }
        } else {
            out[w++] = s[i];
            prev_ws = false;
        }
    }
    while (w > 0 && out[w - 1] == ' ') w--;
    out[w] = '\0';
    return out;
}

int st_repo_import_arxiv(
    StRepository *repo,
    const char *identifier_or_url,
    char *out_paper_id,
    size_t out_paper_id_sz,
    char *err_buf,
    size_t err_sz
) {
    char arxiv_id[64];
    if (st_validate_arxiv_input(identifier_or_url, arxiv_id, sizeof(arxiv_id), err_buf, err_sz) != 0) {
        return -1;
    }

    char abs_url[160];
    snprintf(abs_url, sizeof(abs_url), "https://arxiv.org/abs/%s", arxiv_id);

    st_mutex_lock(&repo->lock);
    const StPaperRecord *existing = st_repo_find_by_source_url(repo, abs_url);
    if (existing) {
        if (out_paper_id && out_paper_id_sz > 0) snprintf(out_paper_id, out_paper_id_sz, "%s", existing->id);
        st_mutex_unlock(&repo->lock);
        return 0;
    }
    st_mutex_unlock(&repo->lock);

    char api_url[192];
    char pdf_url[160];
    snprintf(api_url, sizeof(api_url), "https://export.arxiv.org/api/query?id_list=%s", arxiv_id);
    snprintf(pdf_url, sizeof(pdf_url), "https://arxiv.org/pdf/%s.pdf", arxiv_id);

    size_t meta_len = 0;
    unsigned char *meta_xml = secure_curl_fetch(api_url, 2U * 1024U * 1024U, &meta_len, err_buf, err_sz);
    if (!meta_xml) return -1;

    const char *entry = strstr((const char *)meta_xml, "<entry>");
    if (!entry) {
        free(meta_xml);
        set_err(err_buf, err_sz, "arXiv metadata entry not found.");
        return -1;
    }

    char *title = extract_xml_tag_text(entry, "<title>", "</title>");
    char *published = extract_xml_tag_text(entry, "<published>", "</published>");
    char *doi = extract_xml_tag_text(entry, "<arxiv:doi", "</arxiv:doi>");
    if (doi) {
        char *gt = strchr(doi, '>');
        if (gt) {
            char *clean_doi = st_strdup(gt + 1);
            free(doi);
            doi = clean_doi;
        }
    }

    /* Collect all <author><name>...</name></author> */
    char authors_csv[2048];
    authors_csv[0] = '\0';
    const char *cur = entry;
    while ((cur = strstr(cur, "<author>")) != NULL) {
        const char *aend = strstr(cur, "</author>");
        if (!aend) break;
        char *name = extract_xml_tag_text(cur, "<name>", "</name>");
        if (name && *name) {
            if (authors_csv[0] != '\0') strncat(authors_csv, ", ", sizeof(authors_csv) - strlen(authors_csv) - 1);
            strncat(authors_csv, name, sizeof(authors_csv) - strlen(authors_csv) - 1);
        }
        free(name);
        cur = aend + 9;
    }
    free(meta_xml);

    if (!title || !*title || strcmp(title, "Error") == 0) {
        free(title);
        free(published);
        free(doi);
        set_err(err_buf, err_sz, "arXiv returned invalid paper metadata.");
        return -1;
    }

    int year = 0, has_year = 0;
    if (published && strlen(published) >= 4) {
        year = atoi(published);
        if (year >= 1900 && year <= 2100) has_year = 1;
    }
    free(published);

    /* Download FULL-TEXT PDF (never substitute abstract) */
    size_t pdf_len = 0;
    unsigned char *pdf_bytes = secure_curl_fetch(pdf_url, ST_MAX_FILE_SIZE_BYTES, &pdf_len, err_buf, err_sz);
    if (!pdf_bytes) {
        free(title);
        free(doi);
        return -1;
    }

    char safe_pdf[128];
    snprintf(safe_pdf, sizeof(safe_pdf), "arxiv_%s.pdf", arxiv_id);
    for (char *p = safe_pdf; *p; p++) {
        if (*p == '/') *p = '_';
    }

    StParsedDoc parsed;
    if (st_parse_uploaded_bytes(safe_pdf, pdf_bytes, pdf_len, &parsed, err_buf, err_sz) != 0) {
        free(pdf_bytes);
        free(title);
        free(doi);
        return -1;
    }

    /* Persist PDF to papers_dir */
    char stored_path[512];
    snprintf(stored_path, sizeof(stored_path), "%s/%s", repo->papers_dir, safe_pdf);
    FILE *out_fp = fopen(stored_path, "wb");
    if (out_fp) {
        fwrite(pdf_bytes, 1, pdf_len, out_fp);
        fclose(out_fp);
    }
    free(pdf_bytes);

    StPaperAddParams params;
    memset(&params, 0, sizeof(params));
    params.title = title;
    params.authors_csv = authors_csv;
    params.has_year = has_year;
    params.year = year;
    params.doi = doi;
    params.arxiv_id = arxiv_id;
    params.provider = "arxiv";
    params.venue = "arXiv";
    params.open_access = true;
    params.oa_url = abs_url;
    params.pdf_url = pdf_url;
    params.indexing_status = "indexed";
    params.source_url = abs_url;
    params.license_info = "arXiv Open Access (see source URL for per-paper license)";
    params.source_type = "arxiv_open_access";
    params.original_filename = safe_pdf;
    params.stored_file_path = stored_path;

    int rc = st_repo_add_paper_v2(
        repo,
        &parsed,
        &params,
        NULL,
        out_paper_id,
        out_paper_id_sz,
        err_buf,
        err_sz
    );

    st_parsed_doc_free(&parsed);
    free(title);
    free(doi);
    return rc;
}

cJSON *st_repo_paper_to_json(const StPaperRecord *rec) {
    if (!rec) return NULL;
    cJSON *obj = cJSON_CreateObject();
    cJSON_AddStringToObject(obj, "id", rec->id);
    cJSON_AddStringToObject(obj, "title", rec->title);
    cJSON *authors = cJSON_Parse(rec->authors_json ? rec->authors_json : "[]");
    cJSON_AddItemToObject(obj, "authors", authors ? authors : cJSON_CreateArray());
    if (rec->has_year) cJSON_AddNumberToObject(obj, "year", rec->year);
    else cJSON_AddNullToObject(obj, "year");
    if (rec->doi) cJSON_AddStringToObject(obj, "doi", rec->doi);
    else cJSON_AddNullToObject(obj, "doi");
    if (rec->openalex_id) cJSON_AddStringToObject(obj, "openalex_id", rec->openalex_id);
    else cJSON_AddNullToObject(obj, "openalex_id");
    if (rec->arxiv_id) cJSON_AddStringToObject(obj, "arxiv_id", rec->arxiv_id);
    else cJSON_AddNullToObject(obj, "arxiv_id");
    if (rec->semantic_scholar_id) cJSON_AddStringToObject(obj, "semantic_scholar_id", rec->semantic_scholar_id);
    else cJSON_AddNullToObject(obj, "semantic_scholar_id");
    if (rec->pmcid) cJSON_AddStringToObject(obj, "pmcid", rec->pmcid);
    else cJSON_AddNullToObject(obj, "pmcid");
    if (rec->core_id) cJSON_AddStringToObject(obj, "core_id", rec->core_id);
    else cJSON_AddNullToObject(obj, "core_id");
    if (rec->subject) cJSON_AddStringToObject(obj, "subject", rec->subject);
    else cJSON_AddNullToObject(obj, "subject");
    cJSON_AddStringToObject(obj, "provider", rec->provider ? rec->provider : "local");
    if (rec->venue) cJSON_AddStringToObject(obj, "venue", rec->venue);
    else cJSON_AddNullToObject(obj, "venue");
    if (rec->abstract_text) cJSON_AddStringToObject(obj, "abstract", rec->abstract_text);
    else cJSON_AddNullToObject(obj, "abstract");
    cJSON_AddBoolToObject(obj, "open_access", rec->open_access);
    if (rec->oa_url) cJSON_AddStringToObject(obj, "oa_url", rec->oa_url);
    else cJSON_AddNullToObject(obj, "oa_url");
    if (rec->pdf_url) cJSON_AddStringToObject(obj, "pdf_url", rec->pdf_url);
    else cJSON_AddNullToObject(obj, "pdf_url");
    cJSON_AddStringToObject(obj, "indexing_status", rec->indexing_status ? rec->indexing_status : (rec->indexed ? "indexed" : "metadata_only"));
    if (rec->import_timestamp) cJSON_AddStringToObject(obj, "import_timestamp", rec->import_timestamp);
    else cJSON_AddNullToObject(obj, "import_timestamp");
    if (rec->content_checksum) cJSON_AddStringToObject(obj, "content_checksum", rec->content_checksum);
    else cJSON_AddNullToObject(obj, "content_checksum");
    if (rec->source_url) cJSON_AddStringToObject(obj, "source_url", rec->source_url);
    else cJSON_AddNullToObject(obj, "source_url");
    if (rec->license_info) cJSON_AddStringToObject(obj, "license", rec->license_info);
    else cJSON_AddNullToObject(obj, "license");
    cJSON_AddStringToObject(obj, "source_type", rec->source_type ? rec->source_type : "uploaded_reference");
    cJSON_AddStringToObject(obj, "file_format", rec->file_format ? rec->file_format : "txt");
    if (rec->original_filename) cJSON_AddStringToObject(obj, "original_filename", rec->original_filename);
    else cJSON_AddNullToObject(obj, "original_filename");
    cJSON_AddNumberToObject(obj, "page_count", rec->page_count);
    cJSON_AddNumberToObject(obj, "token_count", (double)rec->token_count);
    cJSON_AddNumberToObject(obj, "fingerprint_count", (double)rec->fingerprint_count);
    cJSON_AddBoolToObject(obj, "indexed", rec->indexed);
    cJSON_AddStringToObject(obj, "created_at", rec->created_at ? rec->created_at : "");
    return obj;
}

static bool contains_icase(const char *hay, const char *needle) {
    if (!hay || !needle || !*needle) return false;
    size_t nlen = strlen(needle);
    for (const char *p = hay; *p; p++) {
        size_t i = 0;
        while (i < nlen && p[i] && tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) {
            i++;
        }
        if (i == nlen) return true;
    }
    return false;
}

cJSON *st_repo_list_papers_paginated_json(StRepository *repo, const char *search, const char *subject, int limit, int offset) {
    st_mutex_lock(&repo->lock);
    cJSON *root = cJSON_CreateObject();
    cJSON *arr = cJSON_CreateArray();
    size_t matched = 0;
    size_t emitted = 0;
    size_t off = offset > 0 ? (size_t)offset : 0;
    size_t lim = limit > 0 ? (size_t)limit : 0; /* 0 = unlimited */

    for (size_t i = 0; i < repo->paper_count; i++) {
        const StPaperRecord *rec = &repo->papers[i];
        if (subject && *subject && strcmp(subject, "all") != 0) {
            if (!rec->subject || strcasecmp(rec->subject, subject) != 0) continue;
        }
        if (search && *search) {
            char ybuf[16];
            ybuf[0] = '\0';
            if (rec->has_year) snprintf(ybuf, sizeof(ybuf), "%d", rec->year);
            bool ok = contains_icase(rec->title, search) ||
                      contains_icase(rec->authors_json, search) ||
                      contains_icase(rec->doi, search) ||
                      contains_icase(rec->source_type, search) ||
                      contains_icase(rec->provider, search) ||
                      contains_icase(rec->subject, search) ||
                      (ybuf[0] && strstr(ybuf, search) != NULL);
            if (!ok) continue;
        }
        if (matched >= off && (lim == 0 || emitted < lim)) {
            cJSON_AddItemToArray(arr, st_repo_paper_to_json(rec));
            emitted++;
        }
        matched++;
    }
    cJSON_AddNumberToObject(root, "total", (double)matched);
    cJSON_AddNumberToObject(root, "offset", (double)off);
    cJSON_AddNumberToObject(root, "limit", (double)lim);
    cJSON_AddItemToObject(root, "papers", arr);
    st_mutex_unlock(&repo->lock);
    return root;
}

cJSON *st_repo_list_papers_json(StRepository *repo, const char *search) {
    return st_repo_list_papers_paginated_json(repo, search, NULL, 0, 0);
}

int st_repo_get_stats(StRepository *repo, StRepoStats *out_stats) {
    if (!repo || !out_stats) return -1;
    memset(out_stats, 0, sizeof(*out_stats));

    st_mutex_lock(&repo->lock);
    out_stats->total_papers = repo->paper_count;
    for (size_t i = 0; i < repo->paper_count; i++) {
        const StPaperRecord *rec = &repo->papers[i];
        out_stats->total_tokens_indexed += rec->token_count;
        if (rec->source_type && (strcmp(rec->source_type, "arxiv_open_access") == 0 ||
                                 strcmp(rec->source_type, "openalex_open_access") == 0 ||
                                 strcmp(rec->source_type, "online_open_access") == 0)) {
            out_stats->real_academic_papers++;
        } else if (rec->source_type && strcmp(rec->source_type, "synthetic_demo") == 0) {
            out_stats->synthetic_demo_papers++;
        } else {
            out_stats->uploaded_references++;
        }
    }
    out_stats->unique_fingerprints = st_index_unique_fingerprint_count(repo->index);
    out_stats->total_fingerprint_postings = st_index_total_posting_count(repo->index);
    out_stats->default_k = repo->k;
    out_stats->default_w = repo->w;
    out_stats->default_min_passage_length = ST_DEFAULT_MIN_PASSAGE_LEN;

    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(repo->db, "SELECT COUNT(*) FROM reports;", -1, &stmt, NULL) == SQLITE_OK) {
        if (sqlite3_step(stmt) == SQLITE_ROW) {
            out_stats->saved_reports_count = (size_t)sqlite3_column_int64(stmt, 0);
        }
        sqlite3_finalize(stmt);
    }
    st_mutex_unlock(&repo->lock);
    return 0;
}

cJSON *st_repo_stats_to_json(const StRepoStats *stats) {
    cJSON *obj = cJSON_CreateObject();
    cJSON_AddNumberToObject(obj, "total_papers", (double)stats->total_papers);
    cJSON_AddNumberToObject(obj, "real_academic_papers", (double)stats->real_academic_papers);
    cJSON_AddNumberToObject(obj, "uploaded_references", (double)stats->uploaded_references);
    cJSON_AddNumberToObject(obj, "synthetic_demo_papers", (double)stats->synthetic_demo_papers);
    cJSON_AddNumberToObject(obj, "total_tokens_indexed", (double)stats->total_tokens_indexed);
    cJSON_AddNumberToObject(obj, "unique_fingerprints", (double)stats->unique_fingerprints);
    cJSON_AddNumberToObject(obj, "total_fingerprint_postings", (double)stats->total_fingerprint_postings);
    cJSON_AddNumberToObject(obj, "saved_reports_count", (double)stats->saved_reports_count);
    cJSON_AddNumberToObject(obj, "default_k", stats->default_k);
    cJSON_AddNumberToObject(obj, "default_w", stats->default_w);
    cJSON_AddNumberToObject(obj, "default_min_passage_length", stats->default_min_passage_length);
    return obj;
}

int st_repo_save_report(
    StRepository *repo,
    const char *report_id,
    const char *submission_title,
    const char *submission_format,
    double overall_sim,
    double exact_sim,
    double add_approx_sim,
    size_t source_count,
    const char *created_at,
    const char *report_json
) {
    if (!repo || !report_id || !report_json) return -1;
    st_mutex_lock(&repo->lock);
    const char *sql =
        "INSERT OR REPLACE INTO reports ("
        " id, submission_title, submission_format, overall_similarity, exact_similarity,"
        " additional_approx_similarity, source_count, created_at, report_json"
        ") VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?);";
    sqlite3_stmt *stmt = NULL;
    int rc = -1;
    if (sqlite3_prepare_v2(repo->db, sql, -1, &stmt, NULL) == SQLITE_OK) {
        sqlite3_bind_text(stmt, 1, report_id, -1, SQLITE_STATIC);
        sqlite3_bind_text(stmt, 2, submission_title ? submission_title : "Submission", -1, SQLITE_STATIC);
        sqlite3_bind_text(stmt, 3, submission_format ? submission_format : "text", -1, SQLITE_STATIC);
        sqlite3_bind_double(stmt, 4, overall_sim);
        sqlite3_bind_double(stmt, 5, exact_sim);
        sqlite3_bind_double(stmt, 6, add_approx_sim);
        sqlite3_bind_int64(stmt, 7, (sqlite3_int64)source_count);
        sqlite3_bind_text(stmt, 8, created_at, -1, SQLITE_STATIC);
        sqlite3_bind_text(stmt, 9, report_json, -1, SQLITE_STATIC);
        if (sqlite3_step(stmt) == SQLITE_DONE) rc = 0;
        sqlite3_finalize(stmt);
    }
    st_mutex_unlock(&repo->lock);
    return rc;
}

char *st_repo_get_report_json(StRepository *repo, const char *report_id) {
    if (!repo || !report_id) return NULL;
    st_mutex_lock(&repo->lock);
    char *result = NULL;
    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(repo->db, "SELECT report_json FROM reports WHERE id = ?;", -1, &stmt, NULL) == SQLITE_OK) {
        sqlite3_bind_text(stmt, 1, report_id, -1, SQLITE_STATIC);
        if (sqlite3_step(stmt) == SQLITE_ROW) {
            const char *txt = col_text(stmt, 0);
            if (txt) result = st_strdup(txt);
        }
        sqlite3_finalize(stmt);
    }
    st_mutex_unlock(&repo->lock);
    return result;
}

cJSON *st_repo_list_recent_reports_json(StRepository *repo, int limit) {
    st_mutex_lock(&repo->lock);
    cJSON *arr = cJSON_CreateArray();
    sqlite3_stmt *stmt = NULL;
    const char *sql =
        "SELECT id, submission_title, submission_format, overall_similarity, exact_similarity,"
        " additional_approx_similarity, source_count, created_at "
        "FROM reports ORDER BY created_at DESC LIMIT ?;";
    if (sqlite3_prepare_v2(repo->db, sql, -1, &stmt, NULL) == SQLITE_OK) {
        sqlite3_bind_int(stmt, 1, limit > 0 ? limit : 15);
        while (sqlite3_step(stmt) == SQLITE_ROW) {
            cJSON *o = cJSON_CreateObject();
            cJSON_AddStringToObject(o, "id", col_text(stmt, 0));
            cJSON_AddStringToObject(o, "submission_title", col_text(stmt, 1));
            cJSON_AddStringToObject(o, "submission_format", col_text(stmt, 2));
            cJSON_AddNumberToObject(o, "overall_similarity", sqlite3_column_double(stmt, 3));
            cJSON_AddNumberToObject(o, "exact_similarity", sqlite3_column_double(stmt, 4));
            cJSON_AddNumberToObject(o, "additional_approx_similarity", sqlite3_column_double(stmt, 5));
            cJSON_AddNumberToObject(o, "source_count", sqlite3_column_int(stmt, 6));
            cJSON_AddStringToObject(o, "created_at", col_text(stmt, 7));
            cJSON_AddItemToArray(arr, o);
        }
        sqlite3_finalize(stmt);
    }
    st_mutex_unlock(&repo->lock);
    return arr;
}

/* Separate-chaining hash table for aggregating frequently matched sources across saved reports */
typedef struct StHistSourceNode {
    char *doc_id;
    char *title;
    char *doi;
    char *source_url;
    size_t report_count;
    size_t total_matched_words;
    double sum_similarity_percent;
    struct StHistSourceNode *next;
} StHistSourceNode;

static uint64_t hist_hash_str(const char *s) {
    uint64_t h = UINT64_C(14695981039346656037);
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        h ^= (uint64_t)(*p);
        h *= UINT64_C(1099511628211);
    }
    return h;
}

static int compare_hist_sources(const void *a, const void *b, void *ctx) {
    (void)ctx;
    const StHistSourceNode *sa = *(const StHistSourceNode *const *)a;
    const StHistSourceNode *sb = *(const StHistSourceNode *const *)b;
    if (sa->report_count > sb->report_count) return -1;
    if (sa->report_count < sb->report_count) return 1;
    if (sa->total_matched_words > sb->total_matched_words) return -1;
    if (sa->total_matched_words < sb->total_matched_words) return 1;
    return strcmp(sa->title ? sa->title : "", sb->title ? sb->title : "");
}

cJSON *st_repo_get_history_analytics_json(StRepository *repo) {
    cJSON *root = cJSON_CreateObject();
    if (!repo) return root;

    st_mutex_lock(&repo->lock);

    cJSON *timeline = cJSON_CreateArray();
    size_t total_reports = 0;
    double sum_sim = 0.0;
    bool has_extrema = false;
    double max_sim = -1.0, min_sim = 101.0;
    char max_id[64] = {0}, max_title[256] = {0}, max_date[48] = {0};
    char min_id[64] = {0}, min_title[256] = {0}, min_date[48] = {0};

    const size_t BUCKETS = 128;
    StHistSourceNode **buckets = (StHistSourceNode **)calloc(BUCKETS, sizeof(StHistSourceNode *));
    size_t unique_sources = 0;

    sqlite3_stmt *stmt = NULL;
    const char *sql =
        "SELECT id, submission_title, submission_format, overall_similarity, exact_similarity,"
        " additional_approx_similarity, source_count, created_at, report_json "
        "FROM reports ORDER BY created_at ASC, rowid ASC;";

    if (sqlite3_prepare_v2(repo->db, sql, -1, &stmt, NULL) == SQLITE_OK) {
        while (sqlite3_step(stmt) == SQLITE_ROW) {
            const char *rid = col_text(stmt, 0);
            const char *title = col_text(stmt, 1);
            const char *fmt = col_text(stmt, 2);
            double overall = sqlite3_column_double(stmt, 3);
            double exact = sqlite3_column_double(stmt, 4);
            double approx = sqlite3_column_double(stmt, 5);
            int src_cnt = sqlite3_column_int(stmt, 6);
            const char *created = col_text(stmt, 7);
            const char *rjson = col_text(stmt, 8);

            total_reports++;
            sum_sim += overall;

            if (!has_extrema || overall > max_sim) {
                max_sim = overall;
                snprintf(max_id, sizeof(max_id), "%s", rid ? rid : "");
                snprintf(max_title, sizeof(max_title), "%s", title ? title : "");
                snprintf(max_date, sizeof(max_date), "%s", created ? created : "");
            }
            if (!has_extrema || overall < min_sim) {
                min_sim = overall;
                snprintf(min_id, sizeof(min_id), "%s", rid ? rid : "");
                snprintf(min_title, sizeof(min_title), "%s", title ? title : "");
                snprintf(min_date, sizeof(min_date), "%s", created ? created : "");
            }
            has_extrema = true;

            const char *analysis_mode = "local";
            cJSON *parsed = rjson ? cJSON_Parse(rjson) : NULL;
            if (parsed) {
                const cJSON *am = cJSON_GetObjectItemCaseSensitive(parsed, "analysis_mode");
                if (cJSON_IsString(am) && am->valuestring) analysis_mode = am->valuestring;

                const cJSON *rsrcs = cJSON_GetObjectItemCaseSensitive(parsed, "ranked_sources");
                if (cJSON_IsArray(rsrcs) && buckets) {
                    int n = cJSON_GetArraySize(rsrcs);
                    for (int i = 0; i < n; i++) {
                        const cJSON *s = cJSON_GetArrayItem(rsrcs, i);
                        const cJSON *did_j = cJSON_GetObjectItemCaseSensitive(s, "doc_id");
                        const cJSON *t_j = cJSON_GetObjectItemCaseSensitive(s, "title");
                        const cJSON *doi_j = cJSON_GetObjectItemCaseSensitive(s, "doi");
                        const cJSON *url_j = cJSON_GetObjectItemCaseSensitive(s, "source_url");
                        const cJSON *mw_j = cJSON_GetObjectItemCaseSensitive(s, "total_matched_tokens");
                        const cJSON *sp_j = cJSON_GetObjectItemCaseSensitive(s, "total_similarity_percent");
                        const char *key = (cJSON_IsString(did_j) && did_j->valuestring) ? did_j->valuestring : NULL;
                        if (!key) continue;

                        size_t b = (size_t)(hist_hash_str(key) & (BUCKETS - 1));
                        StHistSourceNode *node = buckets[b];
                        while (node && strcmp(node->doc_id, key) != 0) node = node->next;
                        if (!node) {
                            node = (StHistSourceNode *)calloc(1, sizeof(StHistSourceNode));
                            if (!node) continue;
                            node->doc_id = st_strdup(key);
                            node->title = st_strdup((cJSON_IsString(t_j) && t_j->valuestring) ? t_j->valuestring : key);
                            node->doi = (cJSON_IsString(doi_j) && doi_j->valuestring) ? st_strdup(doi_j->valuestring) : NULL;
                            node->source_url = (cJSON_IsString(url_j) && url_j->valuestring) ? st_strdup(url_j->valuestring) : NULL;
                            node->next = buckets[b];
                            buckets[b] = node;
                            unique_sources++;
                        }
                        node->report_count++;
                        node->total_matched_words += (cJSON_IsNumber(mw_j) ? (size_t)mw_j->valuedouble : 0);
                        node->sum_similarity_percent += (cJSON_IsNumber(sp_j) ? sp_j->valuedouble : 0.0);
                    }
                }
            }

            cJSON *pt = cJSON_CreateObject();
            cJSON_AddStringToObject(pt, "report_id", rid ? rid : "");
            cJSON_AddStringToObject(pt, "submission_title", title ? title : "");
            cJSON_AddStringToObject(pt, "submission_format", fmt ? fmt : "text");
            cJSON_AddStringToObject(pt, "analysis_mode", analysis_mode);
            cJSON_AddNumberToObject(pt, "overall_similarity", overall);
            cJSON_AddNumberToObject(pt, "exact_similarity", exact);
            cJSON_AddNumberToObject(pt, "additional_approx_similarity", approx);
            cJSON_AddNumberToObject(pt, "source_count", src_cnt);
            cJSON_AddStringToObject(pt, "created_at", created ? created : "");
            cJSON_AddItemToArray(timeline, pt);

            cJSON_Delete(parsed);
        }
        sqlite3_finalize(stmt);
    }

    st_mutex_unlock(&repo->lock);

    cJSON_AddNumberToObject(root, "total_reports", (double)total_reports);
    double avg_sim = (total_reports > 0) ? (floor((sum_sim / (double)total_reports) * 100.0 + 0.5) / 100.0) : 0.0;
    cJSON_AddNumberToObject(root, "average_similarity_percent", avg_sim);

    if (has_extrema) {
        cJSON *hi = cJSON_AddObjectToObject(root, "highest_similarity");
        cJSON_AddNumberToObject(hi, "percent", floor(max_sim * 100.0 + 0.5) / 100.0);
        cJSON_AddStringToObject(hi, "report_id", max_id);
        cJSON_AddStringToObject(hi, "submission_title", max_title);
        cJSON_AddStringToObject(hi, "created_at", max_date);

        cJSON *lo = cJSON_AddObjectToObject(root, "lowest_similarity");
        cJSON_AddNumberToObject(lo, "percent", floor(min_sim * 100.0 + 0.5) / 100.0);
        cJSON_AddStringToObject(lo, "report_id", min_id);
        cJSON_AddStringToObject(lo, "submission_title", min_title);
        cJSON_AddStringToObject(lo, "created_at", min_date);
    } else {
        cJSON_AddNullToObject(root, "highest_similarity");
        cJSON_AddNullToObject(root, "lowest_similarity");
    }

    cJSON_AddItemToObject(root, "timeline", timeline);

    /* Sort frequently matched sources via explicit st_merge_sort */
    cJSON *freq_arr = cJSON_AddArrayToObject(root, "frequently_matched_sources");
    if (buckets && unique_sources > 0) {
        StHistSourceNode **list = (StHistSourceNode **)malloc(unique_sources * sizeof(StHistSourceNode *));
        size_t idx = 0;
        for (size_t b = 0; b < BUCKETS; b++) {
            for (StHistSourceNode *n = buckets[b]; n; n = n->next) {
                list[idx++] = n;
            }
        }
        if (idx > 1) {
            st_merge_sort(list, idx, sizeof(StHistSourceNode *), compare_hist_sources, NULL);
        }
        size_t cap_out = idx > 15 ? 15 : idx;
        for (size_t i = 0; i < cap_out; i++) {
            StHistSourceNode *n = list[i];
            cJSON *so = cJSON_CreateObject();
            cJSON_AddStringToObject(so, "doc_id", n->doc_id);
            cJSON_AddStringToObject(so, "title", n->title ? n->title : n->doc_id);
            if (n->doi) cJSON_AddStringToObject(so, "doi", n->doi);
            else cJSON_AddNullToObject(so, "doi");
            if (n->source_url) cJSON_AddStringToObject(so, "source_url", n->source_url);
            else cJSON_AddNullToObject(so, "source_url");
            cJSON_AddNumberToObject(so, "matched_report_count", (double)n->report_count);
            cJSON_AddNumberToObject(so, "total_matched_words", (double)n->total_matched_words);
            double avg_src_pct = (n->report_count > 0)
                                     ? floor((n->sum_similarity_percent / (double)n->report_count) * 100.0 + 0.5) / 100.0
                                     : 0.0;
            cJSON_AddNumberToObject(so, "average_similarity_percent", avg_src_pct);
            cJSON_AddItemToArray(freq_arr, so);
        }
        free(list);
    }

    if (buckets) {
        for (size_t b = 0; b < BUCKETS; b++) {
            StHistSourceNode *n = buckets[b];
            while (n) {
                StHistSourceNode *nxt = n->next;
                free(n->doc_id);
                free(n->title);
                free(n->doi);
                free(n->source_url);
                free(n);
                n = nxt;
            }
        }
        free(buckets);
    }

    return root;
}

StInvertedIndex *st_repo_build_transient_index(StRepository *repo, int k, int w) {
    if (!repo) return NULL;
    StInvertedIndex *tmp = st_index_create(8192);
    if (!tmp) return NULL;
    for (size_t i = 0; i < repo->paper_count; i++) {
        StPaperRecord *rec = &repo->papers[i];
        if (!rec->indexed) continue;
        const StTokenizedDoc *tdoc = ensure_tokenized_loaded(repo, rec);
        if (!tdoc) continue;
        StKGramHash *kgrams = NULL;
        size_t kcnt = 0;
        st_compute_rolling_hashes(tdoc->tokens, tdoc->token_count, (size_t)k, true, &kgrams, &kcnt);
        StFingerprint *fps = NULL;
        size_t fcnt = 0;
        st_winnow(kgrams, kcnt, (size_t)w, &fps, &fcnt);
        free(kgrams);
        st_index_insert_document(tmp, rec->id, fps, fcnt, NULL);
        free(fps);
    }
    return tmp;
}

/* --- Bulk Import Checkpoint & Deduplication Ledger Persistence --- */

bool st_repo_bulk_seen_exists(StRepository *repo, const char *key_hash) {
    if (!repo || !key_hash || !*key_hash) return false;
    st_mutex_lock(&repo->lock);
    bool exists = false;
    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(repo->db, "SELECT 1 FROM bulk_import_seen WHERE key_hash = ? LIMIT 1;", -1, &stmt, NULL) == SQLITE_OK) {
        sqlite3_bind_text(stmt, 1, key_hash, -1, SQLITE_STATIC);
        if (sqlite3_step(stmt) == SQLITE_ROW) exists = true;
        sqlite3_finalize(stmt);
    }
    st_mutex_unlock(&repo->lock);
    return exists;
}

int st_repo_bulk_seen_mark(StRepository *repo, const char *key_hash, const char *provider, const char *outcome) {
    if (!repo || !key_hash || !*key_hash) return -1;
    st_mutex_lock(&repo->lock);
    int rc = -1;
    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(
            repo->db,
            "INSERT OR REPLACE INTO bulk_import_seen (key_hash, provider, outcome, updated_at) VALUES (?, ?, ?, ?);",
            -1, &stmt, NULL) == SQLITE_OK) {
        sqlite3_bind_text(stmt, 1, key_hash, -1, SQLITE_STATIC);
        sqlite3_bind_text(stmt, 2, provider ? provider : "unknown", -1, SQLITE_STATIC);
        sqlite3_bind_text(stmt, 3, outcome ? outcome : "seen", -1, SQLITE_STATIC);
        sqlite3_bind_int64(stmt, 4, (sqlite3_int64)time(NULL));
        if (sqlite3_step(stmt) == SQLITE_DONE) rc = 0;
        sqlite3_finalize(stmt);
    }
    st_mutex_unlock(&repo->lock);
    return rc;
}

int st_repo_bulk_job_save(
    StRepository *repo,
    const char *job_id,
    const char *status,
    int target_count,
    const char *subjects_json,
    const char *providers_json,
    int discovered_count,
    int downloaded_count,
    int indexed_count,
    int failed_count,
    int duplicate_count,
    const char *cursor_json,
    const char *started_at,
    const char *updated_at,
    long long elapsed_ms,
    const char *last_error
) {
    if (!repo || !job_id) return -1;
    st_mutex_lock(&repo->lock);
    int rc = -1;
    sqlite3_stmt *stmt = NULL;
    const char *sql =
        "INSERT OR REPLACE INTO bulk_import_jobs ("
        " job_id, status, target_count, subjects_json, providers_json,"
        " discovered_count, downloaded_count, indexed_count, failed_count, duplicate_count,"
        " cursor_json, started_at, updated_at, elapsed_ms, last_error"
        ") VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?);";
    if (sqlite3_prepare_v2(repo->db, sql, -1, &stmt, NULL) == SQLITE_OK) {
        sqlite3_bind_text(stmt, 1, job_id, -1, SQLITE_STATIC);
        sqlite3_bind_text(stmt, 2, status ? status : "running", -1, SQLITE_STATIC);
        sqlite3_bind_int(stmt, 3, target_count);
        sqlite3_bind_text(stmt, 4, subjects_json ? subjects_json : "[]", -1, SQLITE_STATIC);
        sqlite3_bind_text(stmt, 5, providers_json ? providers_json : "[]", -1, SQLITE_STATIC);
        sqlite3_bind_int(stmt, 6, discovered_count);
        sqlite3_bind_int(stmt, 7, downloaded_count);
        sqlite3_bind_int(stmt, 8, indexed_count);
        sqlite3_bind_int(stmt, 9, failed_count);
        sqlite3_bind_int(stmt, 10, duplicate_count);
        sqlite3_bind_text(stmt, 11, cursor_json ? cursor_json : "{}", -1, SQLITE_STATIC);
        sqlite3_bind_text(stmt, 12, started_at ? started_at : "", -1, SQLITE_STATIC);
        sqlite3_bind_text(stmt, 13, updated_at ? updated_at : "", -1, SQLITE_STATIC);
        sqlite3_bind_int64(stmt, 14, (sqlite3_int64)elapsed_ms);
        if (last_error && *last_error) sqlite3_bind_text(stmt, 15, last_error, -1, SQLITE_STATIC);
        else sqlite3_bind_null(stmt, 15);
        if (sqlite3_step(stmt) == SQLITE_DONE) rc = 0;
        sqlite3_finalize(stmt);
    }
    st_mutex_unlock(&repo->lock);
    return rc;
}

static cJSON *bulk_job_row_to_json(sqlite3_stmt *stmt) {
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "job_id", col_text(stmt, 0) ? col_text(stmt, 0) : "");
    cJSON_AddStringToObject(o, "status", col_text(stmt, 1) ? col_text(stmt, 1) : "");
    cJSON_AddNumberToObject(o, "target_count", sqlite3_column_int(stmt, 2));
    cJSON *sub = col_text(stmt, 3) ? cJSON_Parse(col_text(stmt, 3)) : cJSON_CreateArray();
    cJSON_AddItemToObject(o, "subjects", sub ? sub : cJSON_CreateArray());
    cJSON *prv = col_text(stmt, 4) ? cJSON_Parse(col_text(stmt, 4)) : cJSON_CreateArray();
    cJSON_AddItemToObject(o, "providers", prv ? prv : cJSON_CreateArray());
    cJSON_AddNumberToObject(o, "discovered_count", sqlite3_column_int(stmt, 5));
    cJSON_AddNumberToObject(o, "downloaded_count", sqlite3_column_int(stmt, 6));
    cJSON_AddNumberToObject(o, "indexed_count", sqlite3_column_int(stmt, 7));
    cJSON_AddNumberToObject(o, "failed_count", sqlite3_column_int(stmt, 8));
    cJSON_AddNumberToObject(o, "duplicate_count", sqlite3_column_int(stmt, 9));
    cJSON *cur = col_text(stmt, 10) ? cJSON_Parse(col_text(stmt, 10)) : cJSON_CreateObject();
    cJSON_AddItemToObject(o, "cursor", cur ? cur : cJSON_CreateObject());
    cJSON_AddStringToObject(o, "started_at", col_text(stmt, 11) ? col_text(stmt, 11) : "");
    cJSON_AddStringToObject(o, "updated_at", col_text(stmt, 12) ? col_text(stmt, 12) : "");
    cJSON_AddNumberToObject(o, "elapsed_ms", (double)sqlite3_column_int64(stmt, 13));
    if (col_text(stmt, 14)) cJSON_AddStringToObject(o, "last_error", col_text(stmt, 14));
    else cJSON_AddNullToObject(o, "last_error");
    return o;
}

cJSON *st_repo_bulk_job_load_json(StRepository *repo, const char *job_id) {
    if (!repo || !job_id) return NULL;
    st_mutex_lock(&repo->lock);
    cJSON *res = NULL;
    sqlite3_stmt *stmt = NULL;
    const char *sql =
        "SELECT job_id, status, target_count, subjects_json, providers_json,"
        " discovered_count, downloaded_count, indexed_count, failed_count, duplicate_count,"
        " cursor_json, started_at, updated_at, elapsed_ms, last_error "
        "FROM bulk_import_jobs WHERE job_id = ?;";
    if (sqlite3_prepare_v2(repo->db, sql, -1, &stmt, NULL) == SQLITE_OK) {
        sqlite3_bind_text(stmt, 1, job_id, -1, SQLITE_STATIC);
        if (sqlite3_step(stmt) == SQLITE_ROW) res = bulk_job_row_to_json(stmt);
        sqlite3_finalize(stmt);
    }
    st_mutex_unlock(&repo->lock);
    return res;
}

cJSON *st_repo_bulk_jobs_list_json(StRepository *repo, int limit) {
    cJSON *arr = cJSON_CreateArray();
    if (!repo) return arr;
    st_mutex_lock(&repo->lock);
    sqlite3_stmt *stmt = NULL;
    const char *sql =
        "SELECT job_id, status, target_count, subjects_json, providers_json,"
        " discovered_count, downloaded_count, indexed_count, failed_count, duplicate_count,"
        " cursor_json, started_at, updated_at, elapsed_ms, last_error "
        "FROM bulk_import_jobs ORDER BY updated_at DESC LIMIT ?;";
    if (sqlite3_prepare_v2(repo->db, sql, -1, &stmt, NULL) == SQLITE_OK) {
        sqlite3_bind_int(stmt, 1, limit > 0 ? limit : 10);
        while (sqlite3_step(stmt) == SQLITE_ROW) {
            cJSON_AddItemToArray(arr, bulk_job_row_to_json(stmt));
        }
        sqlite3_finalize(stmt);
    }
    st_mutex_unlock(&repo->lock);
    return arr;
}
