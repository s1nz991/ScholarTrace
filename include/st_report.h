#ifndef ST_REPORT_H
#define ST_REPORT_H

#include "st_repository.h"
#include "st_similarity.h"
#include "cJSON.h"

#include <stdio.h>

/* Build complete structured similarity report JSON (including multi-source sweep-line highlight_segments)
 * and persist it to SQLite. Caller owns returned cJSON* and must free with cJSON_Delete.
 */
cJSON *st_create_and_save_report(
    StRepository *repo,
    const char *submission_title,
    const char *submission_format,
    const StTokenizedDoc *query_doc,
    const StSimilarityResult *analysis
);

/* Pretty-print a complete similarity report to terminal (standalone CLI mode). */
void st_print_terminal_report(FILE *out, const cJSON *report);

/* Pretty-print a 7-stage DSA trace to terminal (standalone CLI mode). */
void st_print_terminal_trace(FILE *out, const cJSON *trace);

#endif /* ST_REPORT_H */
