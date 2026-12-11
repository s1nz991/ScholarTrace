#ifndef ST_PASSAGE_MATCHER_H
#define ST_PASSAGE_MATCHER_H

#include "st_inverted_index.h"
#include "st_types.h"

typedef struct {
    char *doc_id;
    StMatchType match_type;
    size_t query_start_token;
    size_t query_end_token;
    size_t source_start_token;
    size_t source_end_token;
    size_t query_char_start;
    size_t query_char_end;
    size_t source_char_start;
    size_t source_char_end;
    int query_page_start;
    int query_page_end;
    int source_page_start;
    int source_page_end;
    size_t matched_token_count;
    size_t *aligned_query_positions;
    size_t *aligned_source_positions;
    size_t aligned_count;
    double alignment_ratio;
    char *query_excerpt;
    char *source_excerpt;
} StMatchedPassage;

typedef struct {
    char *doc_id;
    StMatchedPassage *passages;
    size_t passage_count;
    StAnchorMatch *verified_anchors;
    size_t verified_anchor_count;
    size_t rejected_collisions;
    size_t raw_extended_count;
} StSourceMatchOutcome;

int st_build_passage(
    const char *doc_id,
    StMatchType match_type,
    const StTokenizedDoc *query_doc,
    const StTokenizedDoc *source_doc,
    size_t q_start,
    size_t q_end,
    size_t s_start,
    size_t s_end,
    const size_t *aligned_q,
    const size_t *aligned_s,
    size_t aligned_count,
    double alignment_ratio,
    StMatchedPassage *out_passage
);

void st_passage_free(StMatchedPassage *p);
void st_source_match_outcome_free(StSourceMatchOutcome *outcome);

int st_match_exact_passages_for_source_ex(
    const char *doc_id,
    const StTokenizedDoc *query_doc,
    const StTokenizedDoc *source_doc,
    const StAnchorMatch *anchors,
    size_t anchor_count,
    size_t k,
    size_t min_passage_length,
    bool exclude_insignificant_matches,
    size_t min_distinct_meaningful_words,
    StSourceMatchOutcome *out_outcome
);

int st_match_exact_passages_for_source(
    const char *doc_id,
    const StTokenizedDoc *query_doc,
    const StTokenizedDoc *source_doc,
    const StAnchorMatch *anchors,
    size_t anchor_count,
    size_t k,
    size_t min_passage_length,
    StSourceMatchOutcome *out_outcome
);

#endif /* ST_PASSAGE_MATCHER_H */
