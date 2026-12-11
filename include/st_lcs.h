#ifndef ST_LCS_H
#define ST_LCS_H

#include "st_passage_matcher.h"

typedef struct {
    size_t length;
    size_t *aligned_a;
    size_t *aligned_b;
} StLCSResult;

/* Explicit 2D DP recurrence + traceback token-level LCS over normalized string arrays. */
int st_compute_token_lcs(
    const char *const *seq_a,
    size_t len_a,
    const char *const *seq_b,
    size_t len_b,
    StLCSResult *out_res
);

void st_lcs_result_free(StLCSResult *res);

/* Bounded candidate-window LCS for lightly modified passages (max window <= 120 tokens). */
int st_find_modified_passages_for_source_ex(
    const char *doc_id,
    const StTokenizedDoc *query_doc,
    const StTokenizedDoc *source_doc,
    const StAnchorMatch *verified_anchors,
    size_t verified_anchor_count,
    const StMatchedPassage *exact_passages,
    size_t exact_passage_count,
    size_t k,
    size_t min_passage_length,
    size_t min_modified_passage_length,
    size_t max_window_tokens,
    double min_alignment_ratio,
    bool exclude_insignificant_matches,
    size_t min_distinct_meaningful_words,
    StMatchedPassage **out_modified,
    size_t *out_modified_count
);

int st_find_modified_passages_for_source(
    const char *doc_id,
    const StTokenizedDoc *query_doc,
    const StTokenizedDoc *source_doc,
    const StAnchorMatch *verified_anchors,
    size_t verified_anchor_count,
    const StMatchedPassage *exact_passages,
    size_t exact_passage_count,
    size_t k,
    size_t min_passage_length,
    size_t max_window_tokens,
    double min_alignment_ratio,
    StMatchedPassage **out_modified,
    size_t *out_modified_count
);

#endif /* ST_LCS_H */
