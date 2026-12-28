#ifndef ST_HYBRID_ENGINE_H
#define ST_HYBRID_ENGINE_H

#include "st_repository.h"
#include "st_similarity.h"
#include "st_types.h"
#include "cJSON.h"

#include <stdbool.h>
#include <stddef.h>

typedef struct {
    cJSON *semantic_review;   /* Summary object (embedding_backend, counts, semantic_similarity_percent, ...) */
    cJSON *semantic_matches;  /* Array of semantic review passage objects */
    size_t added_modified_passages;
} StHybridEnrichment;

void st_hybrid_enrichment_free(StHybridEnrichment *enr);

/* Run hybrid NLP enhancement (priority-source sentence alignment + semantic embeddings)
 * via scripts/hybrid_nlp_engine.py, merge any new verified modified passages into `analysis`
 * using deduplicated interval coverage (st_compute_coverage), and output separate semantic review JSON.
 * Safe no-op (returns 0 with empty enrichment) if Python script is unavailable or cancelled.
 */
int st_run_hybrid_nlp_enrichment(
    StRepository *repo,
    const StTokenizedDoc *query_doc,
    StSimilarityResult *analysis,
    const char *const *cited_doc_ids,
    size_t cited_doc_count,
    const char *const *priority_doc_ids,
    size_t priority_doc_count,
    bool enable_semantic,
    int timeout_sec,
    const volatile int *cancel_flag,
    StHybridEnrichment *out_enr
);

#endif /* ST_HYBRID_ENGINE_H */
