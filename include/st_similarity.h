#ifndef ST_SIMILARITY_H
#define ST_SIMILARITY_H

#include "st_lcs.h"
#include "st_types.h"
#include "cJSON.h"

typedef struct {
    char *doc_id;
    size_t exact_matched_tokens;
    size_t additional_approx_tokens;
    size_t total_matched_tokens;
    double exact_similarity_percent;
    double additional_approx_percent;
    double total_similarity_percent;
    size_t exact_passage_count;
    size_t modified_passage_count;
    size_t rejected_collisions;
    StInterval *exact_intervals;
    size_t exact_interval_count;
} StSourceSimilarity;

typedef struct {
    double overall_similarity_percent;
    double exact_similarity_percent;
    double additional_approx_similarity_percent;
    size_t total_query_tokens;
    size_t eligible_query_tokens;
    size_t excluded_bib_tokens;
    size_t excluded_quote_tokens;
    size_t unique_exact_matched_tokens;
    size_t unique_additional_approx_tokens;
    size_t unique_total_matched_tokens;
    StInterval *merged_exact_intervals;
    size_t merged_exact_count;
    StInterval *additional_approx_intervals;
    size_t additional_approx_count;
    StSourceSimilarity *ranked_sources;
    size_t ranked_source_count;
    StMatchedPassage *all_passages;
    size_t all_passage_count;
    size_t query_fingerprint_count;
    size_t candidate_doc_count;
    size_t total_indexed_docs;
    size_t filtered_noisy_fingerprints;
    size_t total_rejected_collisions;
    double execution_time_ms;
    StAnalysisConfig config;
} StSimilarityResult;

typedef const StTokenizedDoc *(*StDocLookupFn)(const char *doc_id, void *ctx);
typedef const char *(*StTitleLookupFn)(const char *doc_id, void *ctx);

int st_analyze_document(
    const StTokenizedDoc *query_doc,
    const StInvertedIndex *index,
    StDocLookupFn doc_lookup,
    void *lookup_ctx,
    const StAnalysisConfig *config,
    StSimilarityResult *out_result
);

void st_similarity_result_free(StSimilarityResult *res);

/* Run full 7-stage DSA trace and return a freshly allocated cJSON object (caller frees via cJSON_Delete). */
cJSON *st_trace_algorithm_pipeline(
    const StTokenizedDoc *query_doc,
    const StInvertedIndex *index,
    StDocLookupFn doc_lookup,
    StTitleLookupFn title_lookup,
    void *lookup_ctx,
    const StAnalysisConfig *config
);

#endif /* ST_SIMILARITY_H */
