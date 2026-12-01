#ifndef ST_REPOSITORY_H
#define ST_REPOSITORY_H

#include "st_doc_parser.h"
#include "st_inverted_index.h"
#include "st_types.h"
#include "cJSON.h"

typedef struct {
    char *id;
    char *title;
    char *authors_json;
    int has_year;
    int year;
    char *doi;
    char *openalex_id;
    char *arxiv_id;
    char *semantic_scholar_id;
    char *provider;
    char *venue;
    char *abstract_text;
    bool open_access;
    char *oa_url;
    char *pdf_url;
    char *indexing_status;
    char *import_timestamp;
    char *content_checksum;
    char *extracted_text_path;
    char *source_url;
    char *license_info;
    char *source_type;
    char *file_format;
    char *original_filename;
    char *stored_file_path;
    int page_count;
    size_t token_count;
    size_t fingerprint_count;
    bool indexed;
    char *created_at;
    StTokenizedDoc tokenized;
} StPaperRecord;

typedef struct {
    const char *title;
    const char *authors_csv;
    int has_year;
    int year;
    const char *doi;
    const char *openalex_id;
    const char *arxiv_id;
    const char *semantic_scholar_id;
    const char *provider;
    const char *venue;
    const char *abstract_text;
    bool open_access;
    const char *oa_url;
    const char *pdf_url;
    const char *indexing_status;
    const char *source_url;
    const char *license_info;
    const char *source_type;
    const char *original_filename;
    const char *stored_file_path;
    const char *extracted_text_path;
    const char *explicit_id;
} StPaperAddParams;

typedef struct {
    size_t total_papers;
    size_t real_academic_papers;
    size_t uploaded_references;
    size_t synthetic_demo_papers;
    size_t total_tokens_indexed;
    size_t unique_fingerprints;
    size_t total_fingerprint_postings;
    size_t saved_reports_count;
    int default_k;
    int default_w;
    int default_min_passage_length;
} StRepoStats;

typedef struct StRepository StRepository;

StRepository *st_repo_open(const char *db_path, const char *papers_dir, int k, int w, char *err_buf, size_t err_sz);
void st_repo_close(StRepository *repo);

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
);

int st_repo_add_paper_v2(
    StRepository *repo,
    const StParsedDoc *parsed,
    const StPaperAddParams *params,
    bool *out_was_duplicate,
    char *out_paper_id,
    size_t out_paper_id_sz,
    char *err_buf,
    size_t err_sz
);

bool st_repo_remove_paper(StRepository *repo, const char *paper_id);
int st_repo_rebuild_index(StRepository *repo, size_t *out_docs, size_t *out_postings);

/* Validate arXiv identifier/URL strictly (SSRF protection) and import full-text PDF via curl + pdftotext. */
int st_validate_arxiv_input(const char *input, char *out_arxiv_id, size_t out_sz, char *err_buf, size_t err_sz);
int st_repo_import_arxiv(
    StRepository *repo,
    const char *identifier_or_url,
    char *out_paper_id,
    size_t out_paper_id_sz,
    char *err_buf,
    size_t err_sz
);

/* Normalize DOI (strip https://doi.org/ prefix, lowercase). */
void st_normalize_doi(const char *raw, char *out_buf, size_t out_sz);

const StPaperRecord *st_repo_find_paper(const StRepository *repo, const char *paper_id);
const StPaperRecord *st_repo_find_by_source_url(const StRepository *repo, const char *source_url);
const StPaperRecord *st_repo_find_by_doi(const StRepository *repo, const char *doi);
const StPaperRecord *st_repo_find_by_openalex_id(const StRepository *repo, const char *openalex_id);
const StPaperRecord *st_repo_find_by_arxiv_id(const StRepository *repo, const char *arxiv_id);
const StPaperRecord *st_repo_find_by_checksum(const StRepository *repo, const char *checksum);
const StPaperRecord *st_repo_find_by_title_year(const StRepository *repo, const char *title, int has_year, int year);
const StInvertedIndex *st_repo_get_index(const StRepository *repo);
const char *st_repo_get_papers_dir(const StRepository *repo);
int st_repo_get_k(const StRepository *repo);
int st_repo_get_w(const StRepository *repo);

/* Persistent SQLite response cache for external academic search providers */
char *st_repo_cache_get(StRepository *repo, const char *cache_key);
int st_repo_cache_put(StRepository *repo, const char *cache_key, const char *provider, const char *response_json, int ttl_seconds);

/* Lookup callbacks compatible with st_analyze_document / st_trace_algorithm_pipeline */
const StTokenizedDoc *st_repo_doc_lookup_cb(const char *doc_id, void *ctx);
const char *st_repo_title_lookup_cb(const char *doc_id, void *ctx);

/* Thread-safe JSON builders for API and CLI */
cJSON *st_repo_paper_to_json(const StPaperRecord *rec);
cJSON *st_repo_list_papers_json(StRepository *repo, const char *search);
int st_repo_get_stats(StRepository *repo, StRepoStats *out_stats);
cJSON *st_repo_stats_to_json(const StRepoStats *stats);

/* Report persistence in SQLite */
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
);
char *st_repo_get_report_json(StRepository *repo, const char *report_id);
cJSON *st_repo_list_recent_reports_json(StRepository *repo, int limit);
cJSON *st_repo_get_history_analytics_json(StRepository *repo);

/* Build a transient inverted index when caller requests non-default k/w */
StInvertedIndex *st_repo_build_transient_index(StRepository *repo, int k, int w);

/* Thread-safety mutex hooks for concurrent HTTP requests */
void st_repo_lock(StRepository *repo);
void st_repo_unlock(StRepository *repo);

#endif /* ST_REPOSITORY_H */
