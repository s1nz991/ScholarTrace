#include "st_passage_matcher.h"
#include "st_analytics.h"
#include "st_merge_sort.h"
#include "st_rolling_hash.h"

#include <stdlib.h>
#include <string.h>

typedef struct {
    size_t q_start;
    size_t q_end;
    size_t s_start;
    size_t s_end;
} StRawSpan;

static int compare_anchor_pair(const void *a, const void *b, void *ctx) {
    (void)ctx;
    const StAnchorMatch *aa = (const StAnchorMatch *)a;
    const StAnchorMatch *ab = (const StAnchorMatch *)b;
    if (aa->query_pos < ab->query_pos) return -1;
    if (aa->query_pos > ab->query_pos) return 1;
    if (aa->source_pos < ab->source_pos) return -1;
    if (aa->source_pos > ab->source_pos) return 1;
    return 0;
}

static int compare_anchor_diagonal(const void *a, const void *b, void *ctx) {
    (void)ctx;
    const StAnchorMatch *aa = (const StAnchorMatch *)a;
    const StAnchorMatch *ab = (const StAnchorMatch *)b;
    int64_t da = (int64_t)aa->query_pos - (int64_t)aa->source_pos;
    int64_t db = (int64_t)ab->query_pos - (int64_t)ab->source_pos;
    if (da < db) return -1;
    if (da > db) return 1;
    if (aa->query_pos < ab->query_pos) return -1;
    if (aa->query_pos > ab->query_pos) return 1;
    return 0;
}

static int compare_span_longest_first(const void *a, const void *b, void *ctx) {
    (void)ctx;
    const StRawSpan *sa = (const StRawSpan *)a;
    const StRawSpan *sb = (const StRawSpan *)b;
    size_t la = sa->q_end - sa->q_start;
    size_t lb = sb->q_end - sb->q_start;
    if (la > lb) return -1;
    if (la < lb) return 1;
    if (sa->q_start < sb->q_start) return -1;
    if (sa->q_start > sb->q_start) return 1;
    if (sa->s_start < sb->s_start) return -1;
    if (sa->s_start > sb->s_start) return 1;
    return 0;
}

static int compare_span_position(const void *a, const void *b, void *ctx) {
    (void)ctx;
    const StRawSpan *sa = (const StRawSpan *)a;
    const StRawSpan *sb = (const StRawSpan *)b;
    if (sa->q_start < sb->q_start) return -1;
    if (sa->q_start > sb->q_start) return 1;
    if (sa->s_start < sb->s_start) return -1;
    if (sa->s_start > sb->s_start) return 1;
    return 0;
}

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
) {
    if (!doc_id || !query_doc || !source_doc || !out_passage || q_end <= q_start || s_end <= s_start) {
        return -1;
    }
    memset(out_passage, 0, sizeof(*out_passage));

    const StToken *q_first = &query_doc->tokens[q_start];
    const StToken *q_last = &query_doc->tokens[q_end - 1];
    const StToken *s_first = &source_doc->tokens[s_start];
    const StToken *s_last = &source_doc->tokens[s_end - 1];

    out_passage->doc_id = st_strdup(doc_id);
    out_passage->match_type = match_type;
    out_passage->query_start_token = q_start;
    out_passage->query_end_token = q_end;
    out_passage->source_start_token = s_start;
    out_passage->source_end_token = s_end;
    out_passage->query_char_start = q_first->char_start;
    out_passage->query_char_end = q_last->char_end;
    out_passage->source_char_start = s_first->char_start;
    out_passage->source_char_end = s_last->char_end;
    out_passage->query_page_start = q_first->page;
    out_passage->query_page_end = q_last->page;
    out_passage->source_page_start = s_first->page;
    out_passage->source_page_end = s_last->page;
    out_passage->matched_token_count = aligned_count;
    out_passage->aligned_count = aligned_count;
    out_passage->alignment_ratio = alignment_ratio;

    if (aligned_count > 0 && aligned_q && aligned_s) {
        out_passage->aligned_query_positions = (size_t *)malloc(aligned_count * sizeof(size_t));
        out_passage->aligned_source_positions = (size_t *)malloc(aligned_count * sizeof(size_t));
        if (!out_passage->aligned_query_positions || !out_passage->aligned_source_positions) {
            st_passage_free(out_passage);
            return -1;
        }
        memcpy(out_passage->aligned_query_positions, aligned_q, aligned_count * sizeof(size_t));
        memcpy(out_passage->aligned_source_positions, aligned_s, aligned_count * sizeof(size_t));
    }

    size_t q_len = (q_last->char_end >= q_first->char_start && q_last->char_end <= query_doc->full_text_len)
                       ? (q_last->char_end - q_first->char_start)
                       : 0;
    size_t s_len = (s_last->char_end >= s_first->char_start && s_last->char_end <= source_doc->full_text_len)
                       ? (s_last->char_end - s_first->char_start)
                       : 0;

    out_passage->query_excerpt = st_strndup(query_doc->full_text + q_first->char_start, q_len);
    out_passage->source_excerpt = st_strndup(source_doc->full_text + s_first->char_start, s_len);
    if (!out_passage->doc_id || !out_passage->query_excerpt || !out_passage->source_excerpt) {
        st_passage_free(out_passage);
        return -1;
    }
    return 0;
}

void st_passage_free(StMatchedPassage *p) {
    if (!p) return;
    free(p->doc_id);
    free(p->aligned_query_positions);
    free(p->aligned_source_positions);
    free(p->query_excerpt);
    free(p->source_excerpt);
    memset(p, 0, sizeof(*p));
}

void st_source_match_outcome_free(StSourceMatchOutcome *outcome) {
    if (!outcome) return;
    free(outcome->doc_id);
    for (size_t i = 0; i < outcome->passage_count; i++) {
        st_passage_free(&outcome->passages[i]);
    }
    free(outcome->passages);
    free(outcome->verified_anchors);
    memset(outcome, 0, sizeof(*outcome));
}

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
) {
    if (!doc_id || !query_doc || !source_doc || !out_outcome) return -1;
    memset(out_outcome, 0, sizeof(*out_outcome));
    out_outcome->doc_id = st_strdup(doc_id);
    if (!out_outcome->doc_id) return -1;

    if (!anchors || anchor_count == 0 || query_doc->token_count == 0 || source_doc->token_count == 0) {
        return 0;
    }

    /* Deduplicate identical (query_pos, source_pos) candidate anchors via Merge Sort */
    StAnchorMatch *sorted = (StAnchorMatch *)malloc(anchor_count * sizeof(StAnchorMatch));
    if (!sorted) {
        st_source_match_outcome_free(out_outcome);
        return -1;
    }
    memcpy(sorted, anchors, anchor_count * sizeof(StAnchorMatch));
    if (st_merge_sort(sorted, anchor_count, sizeof(StAnchorMatch), compare_anchor_pair, NULL) != 0) {
        free(sorted);
        st_source_match_outcome_free(out_outcome);
        return -1;
    }

    /* Step 1: Verify exact k-gram equality to reject hash collisions */
    StAnchorMatch *verified = (StAnchorMatch *)malloc(anchor_count * sizeof(StAnchorMatch));
    if (!verified) {
        free(sorted);
        st_source_match_outcome_free(out_outcome);
        return -1;
    }
    size_t verified_count = 0;
    for (size_t i = 0; i < anchor_count; i++) {
        if (i > 0 && sorted[i].query_pos == sorted[i - 1].query_pos &&
            sorted[i].source_pos == sorted[i - 1].source_pos) {
            continue;
        }
        if (st_verify_kgram_match(
                query_doc->tokens,
                query_doc->token_count,
                sorted[i].query_pos,
                source_doc->tokens,
                source_doc->token_count,
                sorted[i].source_pos,
                k)) {
            verified[verified_count++] = sorted[i];
        } else {
            out_outcome->rejected_collisions++;
        }
    }
    free(sorted);

    out_outcome->verified_anchors = verified;
    out_outcome->verified_anchor_count = verified_count;
    if (verified_count == 0) return 0;

    /* Step 2: Sort verified anchors by diagonal d = query_pos - source_pos, then query_pos */
    if (st_merge_sort(verified, verified_count, sizeof(StAnchorMatch), compare_anchor_diagonal, NULL) != 0) {
        st_source_match_outcome_free(out_outcome);
        return -1;
    }

    StRawSpan *raw_spans = (StRawSpan *)malloc(verified_count * sizeof(StRawSpan));
    if (!raw_spans) {
        st_source_match_outcome_free(out_outcome);
        return -1;
    }
    size_t raw_count = 0;

    /* Step 3: Bidirectional extension along each diagonal without redundant re-scanning */
    bool has_diag = false;
    int64_t current_diag = 0;
    size_t current_diag_end = 0;

    for (size_t i = 0; i < verified_count; i++) {
        int64_t diag = (int64_t)verified[i].query_pos - (int64_t)verified[i].source_pos;
        if (has_diag && diag == current_diag && verified[i].query_pos < current_diag_end) {
            continue;
        }

        size_t ql = verified[i].query_pos;
        size_t sl = verified[i].source_pos;
        size_t qr = verified[i].query_pos + k;
        size_t sr = verified[i].source_pos + k;

        while (ql > 0 && sl > 0 &&
               query_doc->tokens[ql - 1].eligible &&
               source_doc->tokens[sl - 1].eligible &&
               strcmp(query_doc->tokens[ql - 1].normalized, source_doc->tokens[sl - 1].normalized) == 0) {
            ql--;
            sl--;
        }

        while (qr < query_doc->token_count && sr < source_doc->token_count &&
               query_doc->tokens[qr].eligible &&
               source_doc->tokens[sr].eligible &&
               strcmp(query_doc->tokens[qr].normalized, source_doc->tokens[sr].normalized) == 0) {
            qr++;
            sr++;
        }

        has_diag = true;
        current_diag = diag;
        current_diag_end = qr;
        out_outcome->raw_extended_count++;

        size_t span_len = qr - ql;
        size_t eff_min_len = (min_passage_length >= 2) ? min_passage_length : 2;
        if (span_len >= eff_min_len) {
            size_t total_meaningful = 0;
            size_t distinct_meaningful = st_count_distinct_meaningful_range(
                query_doc->tokens, ql, qr, &total_meaningful
            );
            /* Always reject stop-word-only / non-meaningful-only spans; when insignificant-match
             * filtering is enabled (default), also require >= min_distinct_meaningful_words (default 4). */
            bool acceptable = (total_meaningful > 0);
            if (acceptable && exclude_insignificant_matches) {
                size_t req_distinct = (min_distinct_meaningful_words > 0)
                                          ? min_distinct_meaningful_words
                                          : ST_DEFAULT_MIN_DISTINCT_MEANINGFUL_WORDS;
                if (distinct_meaningful < req_distinct) {
                    acceptable = false;
                } else if (st_is_common_academic_phrase_range(query_doc->tokens, ql, qr)) {
                    acceptable = false;
                }
            }
            if (acceptable) {
                raw_spans[raw_count].q_start = ql;
                raw_spans[raw_count].q_end = qr;
                raw_spans[raw_count].s_start = sl;
                raw_spans[raw_count].s_end = sr;
                raw_count++;
            }
        }
    }

    if (raw_count == 0) {
        free(raw_spans);
        return 0;
    }

    /* Step 4: Deduplicate overlapping spans within this source (keep longest canonical match) */
    if (st_merge_sort(raw_spans, raw_count, sizeof(StRawSpan), compare_span_longest_first, NULL) != 0) {
        free(raw_spans);
        st_source_match_outcome_free(out_outcome);
        return -1;
    }

    StRawSpan *accepted = (StRawSpan *)malloc(raw_count * sizeof(StRawSpan));
    if (!accepted) {
        free(raw_spans);
        st_source_match_outcome_free(out_outcome);
        return -1;
    }
    size_t acc_count = 0;

    for (size_t i = 0; i < raw_count; i++) {
        bool subsumed = false;
        size_t cq_s = raw_spans[i].q_start;
        size_t cq_e = raw_spans[i].q_end;
        size_t c_len = cq_e - cq_s;

        for (size_t j = 0; j < acc_count; j++) {
            size_t aq_s = accepted[j].q_start;
            size_t aq_e = accepted[j].q_end;
            if (aq_s <= cq_s && cq_e <= aq_e) {
                subsumed = true;
                break;
            }
            size_t ov_s = (cq_s > aq_s) ? cq_s : aq_s;
            size_t ov_e = (cq_e < aq_e) ? cq_e : aq_e;
            if (ov_e > ov_s && ((double)(ov_e - ov_s) / (double)c_len) >= 0.7) {
                subsumed = true;
                break;
            }
        }
        if (!subsumed) {
            accepted[acc_count++] = raw_spans[i];
        }
    }
    free(raw_spans);

    if (st_merge_sort(accepted, acc_count, sizeof(StRawSpan), compare_span_position, NULL) != 0) {
        free(accepted);
        st_source_match_outcome_free(out_outcome);
        return -1;
    }

    out_outcome->passages = (StMatchedPassage *)calloc(acc_count, sizeof(StMatchedPassage));
    if (!out_outcome->passages) {
        free(accepted);
        st_source_match_outcome_free(out_outcome);
        return -1;
    }

    for (size_t i = 0; i < acc_count; i++) {
        size_t len = accepted[i].q_end - accepted[i].q_start;
        size_t *aq = (size_t *)malloc(len * sizeof(size_t));
        size_t *as = (size_t *)malloc(len * sizeof(size_t));
        if (!aq || !as) {
            free(aq);
            free(as);
            free(accepted);
            st_source_match_outcome_free(out_outcome);
            return -1;
        }
        for (size_t t = 0; t < len; t++) {
            aq[t] = accepted[i].q_start + t;
            as[t] = accepted[i].s_start + t;
        }
        int rc = st_build_passage(
            doc_id,
            ST_MATCH_EXACT,
            query_doc,
            source_doc,
            accepted[i].q_start,
            accepted[i].q_end,
            accepted[i].s_start,
            accepted[i].s_end,
            aq,
            as,
            len,
            1.0,
            &out_outcome->passages[out_outcome->passage_count]
        );
        free(aq);
        free(as);
        if (rc != 0) {
            free(accepted);
            st_source_match_outcome_free(out_outcome);
            return -1;
        }
        out_outcome->passage_count++;
    }

    free(accepted);
    return 0;
}

int st_match_exact_passages_for_source(
    const char *doc_id,
    const StTokenizedDoc *query_doc,
    const StTokenizedDoc *source_doc,
    const StAnchorMatch *anchors,
    size_t anchor_count,
    size_t k,
    size_t min_passage_length,
    StSourceMatchOutcome *out_outcome
) {
    return st_match_exact_passages_for_source_ex(
        doc_id,
        query_doc,
        source_doc,
        anchors,
        anchor_count,
        k,
        min_passage_length,
        true,
        ST_DEFAULT_MIN_DISTINCT_MEANINGFUL_WORDS,
        out_outcome
    );
}
