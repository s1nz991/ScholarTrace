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
    int max_queries;              /* 0 = config default (6), clamped 1..8 */
    int max_candidates_per_query; /* 0 = config default (10), clamped 1..15 */
    int max_downloads;            /* 0 = config default (12), clamped 1..12 */
    int timeout_sec;              /* 0 = config default (120), clamped 5..180 */
    const char *provider_filter;  /* NULL/"auto" or a specific provider, including "all" */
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

/* Run online-assisted analysis synchronously (for CLI and tests).
 * Returns newly allocated report cJSON* on success (caller frees via cJSON_Delete), or NULL on error/cancel.
 */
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

/* Non-blocking background job manager for CivetWeb HTTP server */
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

/* Get live status snapshot of a background online analysis job (caller frees cJSON*). Returns NULL if not found. */
cJSON *st_online_job_status_json(const char *job_id);

/* Cooperatively cancel a running online analysis job. Returns true if job found. */
bool st_online_job_cancel(const char *job_id);

/* Shutdown hook to cancel and join any active background jobs cleanly on server exit. */
void st_online_jobs_shutdown(void);

#endif /* ST_ONLINE_ANALYSIS_H */
