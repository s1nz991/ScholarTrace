#ifndef ST_BULK_IMPORTER_H
#define ST_BULK_IMPORTER_H

#include "st_repository.h"
#include "cJSON.h"

#include <stdbool.h>
#include <stddef.h>

typedef struct {
    int target_count;          /* 1..10000 (presets: 100, 500, 1000, 5000, 10000) */
    const char **subjects;     /* NULL or empty => all 10 disciplines */
    size_t subject_count;
    const char **providers;    /* NULL or empty => all suitable providers */
    size_t provider_count;
    int max_disk_mb;           /* 0 => SCHOLARTRACE_BULK_MAX_DISK_MB (default 2048 MB) */
    int worker_threads;        /* 0 => SCHOLARTRACE_BULK_WORKERS (default 4) */
} StBulkImportOptions;

/* Return metadata JSON: supported 10 disciplines, providers, preset targets, and storage stats. */
cJSON *st_bulk_import_meta_json(StRepository *repo);

/* Start a new resumable bulk import job in a background thread.
 * Returns 0 on success (writes job_id), -1 if another bulk import is already running or invalid input.
 */
int st_bulk_import_start(
    StRepository *repo,
    const StBulkImportOptions *opts,
    char *out_job_id,
    size_t out_job_id_sz,
    char *err_buf,
    size_t err_sz
);

/* Pause an active bulk import job (saves exact SQLite checkpoint). */
int st_bulk_import_pause(StRepository *repo, const char *job_id, char *err_buf, size_t err_sz);

/* Resume a paused or interrupted bulk import job from its persistent SQLite checkpoint. */
int st_bulk_import_resume(StRepository *repo, const char *job_id, char *err_buf, size_t err_sz);

/* Cancel an active or paused bulk import job permanently (keeps already-indexed papers). */
int st_bulk_import_cancel(StRepository *repo, const char *job_id, char *err_buf, size_t err_sz);

/* Get live status JSON of the active (or most recent) bulk import job + storage/index metrics. */
cJSON *st_bulk_import_status_json(StRepository *repo, const char *job_id);

/* Run bulk import synchronously for CLI usage (supports starting new or resuming existing job_id).
 * Prints periodic progress lines to stdout. Returns 0 when finished/paused cleanly, -1 on error.
 */
int st_bulk_import_run_cli(
    StRepository *repo,
    const StBulkImportOptions *opts,
    const char *resume_job_id,
    int print_progress
);

/* Graceful shutdown hook called when HTTP server stops (pauses active bulk job cleanly). */
void st_bulk_importer_shutdown(void);

#endif /* ST_BULK_IMPORTER_H */
