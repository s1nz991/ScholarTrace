#ifndef ST_ONLINE_ANALYSIS_H
#define ST_ONLINE_ANALYSIS_H

#include "st_doc_parser.h"
#include "st_repository.h"
#include "st_types.h"
#include "cJSON.h"

#include <stdbool.h>
#include <stddef.h>

typedef struct {
    bool consent_external_search;
    bool unified_mode;            /* true = full unified Analyze Document workflow */
    bool enable_online_discovery; /* true = resolve references + discover uncited online sources */
    bool enable_reference_check;  /* true = parse & resolve submitted paper bibliography */
    bool enable_semantic;         /* true = run hybrid sequence alignment + semantic embeddings */
    int max_queries;              /* 0 = default (4 legacy / 6 unified), clamped 1..10 */
    int max_candidates_per_query; /* 0 = default (6), clamped 1..15 */
    int max_downloads;            /* 0 = default (5 legacy / 8 unified) for uncited sources, clamped 1..15 */
    int max_ref_downloads;        /* 0 = default (25) for cited references, clamped 0..50 */
    int timeout_sec;              /* 0 = default (60 legacy / 180 unified), clamped 5..300 */
    const char *provider_filter;  /* NULL or "all" | "openalex" | "arxiv" | "crossref" */
} StOnlineAnalysisOptions;

/* Extract a bounded set of short academic search queries (keyword + distinctive passage phrases)
 * from a tokenized document without exposing the full document.
 * Caller frees each string and the array via st_free_search_queries.
 */
int st_generate_search_queries(
    const StTokenizedDoc *qdoc,
    int max_queries,
    char ***out_queries,
    size_t *out_count
);

void st_free_search_queries(char **queries, size_t count);

/* Run online-assisted analysis synchronously (legacy CLI and unit tests). */
cJSON *st_run_online_analysis_sync(
    StRepository *repo,
    const StParsedDoc *parsed,
    const char *submission_title,
    const StAnalysisConfig *analysis_cfg,
    const StOnlineAnalysisOptions *online_opts,
    const volatile int *cancel_flag,
    char *err_buf,
    size_t err_sz
);

/* Run unified Analyze Document pipeline synchronously (local + references + online + hybrid NLP). */
cJSON *st_run_unified_analysis_sync(
    StRepository *repo,
    const StParsedDoc *parsed,
    const char *submission_title,
    const StAnalysisConfig *analysis_cfg,
    const StOnlineAnalysisOptions *online_opts,
    const volatile int *cancel_flag,
    char *err_buf,
    size_t err_sz
);

/* Non-blocking background job manager for CivetWeb HTTP server (supports both unified & legacy jobs) */
int st_online_job_start(
    StRepository *repo,
    StParsedDoc *parsed_take_ownership, /* ownership transferred to job on success */
    const char *submission_title,
    const StAnalysisConfig *analysis_cfg,
    const StOnlineAnalysisOptions *online_opts,
    char *out_job_id,
    size_t out_job_id_sz,
    char *err_buf,
    size_t err_sz
);

/* Get live status snapshot of a background analysis job (caller frees cJSON*). Returns NULL if not found. */
cJSON *st_online_job_status_json(const char *job_id);

/* Cooperatively cancel a running analysis job. Returns true if job found. */
bool st_online_job_cancel(const char *job_id);

/* Shutdown hook to cancel and join any active background jobs cleanly on server exit. */
void st_online_jobs_shutdown(void);

#endif /* ST_ONLINE_ANALYSIS_H */
