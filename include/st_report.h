#ifndef ST_REPORT_H
#define ST_REPORT_H

#include "st_repository.h"
#include "st_similarity.h"
#include "cJSON.h"

#include <stdio.h>

/* Build complete structured similarity report JSON (including multi-source sweep-line highlight_segments
 * and full document/similarity analytics) and persist it to SQLite.
 * Caller owns returned cJSON* and must free with cJSON_Delete.
 */
cJSON *st_create_and_save_report(
    StRepository *repo,
    const char *submission_title,
    const char *submission_format,
    const StTokenizedDoc *query_doc,
    const StSimilarityResult *analysis
);

/* Extended report builder supporting analysis_mode ("local" | "online_assisted" | "unified"),
 * coverage metadata, reference retrieval coverage, and separate semantic review matches.
 */
cJSON *st_create_and_save_report_v3(
    StRepository *repo,
    const char *submission_title,
    const char *submission_format,
    const StTokenizedDoc *query_doc,
    const StSimilarityResult *analysis,
    const char *analysis_mode,
    const cJSON *coverage_json,
    const cJSON *references_coverage_json,
    const cJSON *semantic_review_json,
    const cJSON *semantic_matches_json
);

/* Extended report builder supporting analysis_mode ("local" | "online_assisted")
 * and optional coverage transparency metadata JSON (cloned into report).
 */
cJSON *st_create_and_save_report_ex(
    StRepository *repo,
    const char *submission_title,
    const char *submission_format,
    const StTokenizedDoc *query_doc,
    const StSimilarityResult *analysis,
    const char *analysis_mode,
    const cJSON *coverage_json
);

/* Pretty-print a complete similarity report to terminal (standalone CLI mode). */
void st_print_terminal_report(FILE *out, const cJSON *report);

/* Pretty-print a 7-stage DSA trace to terminal (standalone CLI mode). */
void st_print_terminal_trace(FILE *out, const cJSON *trace);

#endif /* ST_REPORT_H */
