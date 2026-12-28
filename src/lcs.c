#include "st_lcs.h"
#include "st_analytics.h"
#include "st_merge_sort.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

#define LCS_ANCHOR_PADDING 24
#define LCS_MAX_ANCHOR_GAP 35
#define LCS_MAX_DIAGONAL_DRIFT 18
#define LCS_MAX_WINDOWS_PER_SOURCE 20
#define LCS_MAX_STEP_GAP 4

typedef struct {
    size_t q_start;
    size_t q_end;
    size_t s_start;
    size_t s_end;
    size_t uncovered_tokens;
} StCandidateWindow;

typedef struct {
    size_t q_idx;
    size_t s_idx;
} StDocPair;

int st_compute_token_lcs(
    const char *const *seq_a,
    size_t len_a,
    const char *const *seq_b,
    size_t len_b,
    StLCSResult *out_res
) {
    if (!out_res) return -1;
    memset(out_res, 0, sizeof(*out_res));
    if (!seq_a || !seq_b || len_a == 0 || len_b == 0) return 0;

    size_t cols = len_b + 1;
    uint32_t *dp = (uint32_t *)calloc((len_a + 1) * cols, sizeof(uint32_t));
    if (!dp) return -1;

    /* Explicit bottom-up 2D DP recurrence fill */
    for (size_t i = 1; i <= len_a; i++) {
        uint32_t *row_cur = dp + i * cols;
        uint32_t *row_prev = dp + (i - 1) * cols;
        const char *wa = seq_a[i - 1];
        for (size_t j = 1; j <= len_b; j++) {
            if (strcmp(wa, seq_b[j - 1]) == 0) {
                row_cur[j] = row_prev[j - 1] + 1;
            } else if (row_prev[j] >= row_cur[j - 1]) {
                row_cur[j] = row_prev[j];
            } else {
                row_cur[j] = row_cur[j - 1];
            }
        }
    }

    size_t lcs_len = (size_t)dp[len_a * cols + len_b];
    if (lcs_len == 0) {
        free(dp);
        return 0;
    }

    size_t *aligned_a = (size_t *)malloc(lcs_len * sizeof(size_t));
    size_t *aligned_b = (size_t *)malloc(lcs_len * sizeof(size_t));
    if (!aligned_a || !aligned_b) {
        free(dp);
        free(aligned_a);
        free(aligned_b);
        return -1;
    }

    /* Explicit traceback from (len_a, len_b) back to (0, 0) */
    size_t i = len_a;
    size_t j = len_b;
    size_t write_pos = lcs_len;
    while (i > 0 && j > 0) {
        if (strcmp(seq_a[i - 1], seq_b[j - 1]) == 0) {
            write_pos--;
            aligned_a[write_pos] = i - 1;
            aligned_b[write_pos] = j - 1;
            i--;
            j--;
        } else if (dp[(i - 1) * cols + j] >= dp[i * cols + (j - 1)]) {
            i--;
        } else {
            j--;
        }
    }

    free(dp);
    out_res->length = lcs_len;
    out_res->aligned_a = aligned_a;
    out_res->aligned_b = aligned_b;
    return 0;
}

void st_lcs_result_free(StLCSResult *res) {
    if (!res) return;
    free(res->aligned_a);
    free(res->aligned_b);
    memset(res, 0, sizeof(*res));
}

static int compare_anchor_pos(const void *a, const void *b, void *ctx) {
    (void)ctx;
    const StAnchorMatch *aa = (const StAnchorMatch *)a;
    const StAnchorMatch *ab = (const StAnchorMatch *)b;
    if (aa->query_pos < ab->query_pos) return -1;
    if (aa->query_pos > ab->query_pos) return 1;
    if (aa->source_pos < ab->source_pos) return -1;
    if (aa->source_pos > ab->source_pos) return 1;
    return 0;
}

static int compare_window_uncovered_desc(const void *a, const void *b, void *ctx) {
    (void)ctx;
    const StCandidateWindow *wa = (const StCandidateWindow *)a;
    const StCandidateWindow *wb = (const StCandidateWindow *)b;
    if (wa->uncovered_tokens > wb->uncovered_tokens) return -1;
    if (wa->uncovered_tokens < wb->uncovered_tokens) return 1;
    if (wa->q_start < wb->q_start) return -1;
    if (wa->q_start > wb->q_start) return 1;
    return 0;
}

static int compare_passage_pos(const void *a, const void *b, void *ctx) {
    (void)ctx;
    const StMatchedPassage *pa = (const StMatchedPassage *)a;
    const StMatchedPassage *pb = (const StMatchedPassage *)b;
    if (pa->query_start_token < pb->query_start_token) return -1;
    if (pa->query_start_token > pb->query_start_token) return 1;
    if (pa->source_start_token < pb->source_start_token) return -1;
    if (pa->source_start_token > pb->source_start_token) return 1;
    return 0;
}

static bool is_sentence_break_between(const StTokenizedDoc *doc, size_t idx_a, size_t idx_b) {
    if (!doc || !doc->full_text || idx_a >= doc->token_count || idx_b >= doc->token_count || idx_b <= idx_a) {
        return false;
    }
    size_t cs = doc->tokens[idx_a].char_end;
    size_t ce = doc->tokens[idx_b].char_start;
    if (ce > doc->full_text_len) ce = doc->full_text_len;
    if (ce <= cs) return false;

    const char *text = doc->full_text;
    for (size_t i = cs; i < ce; i++) {
        char c = text[i];
        if (c == '\f') return true;
        if (c == '\n') {
            size_t j = i + 1;
            while (j < ce && (text[j] == ' ' || text[j] == '\t' || text[j] == '\r')) j++;
            if (j < ce && text[j] == '\n') return true;
        }
        if (c == '.' || c == '!' || c == '?') {
            if (c == '.' && i > 0 && i + 1 < doc->full_text_len &&
                isdigit((unsigned char)text[i - 1]) && isdigit((unsigned char)text[i + 1])) {
                continue;
            }
            /* Ignore single-letter initials / short abbreviations right before '.' */
            if (c == '.' && i > 0) {
                size_t ws = i;
                while (ws > 0 && isalpha((unsigned char)text[ws - 1])) ws--;
                size_t wlen = i - ws;
                if (wlen == 1) continue;
                if (wlen >= 2 && wlen <= 4) {
                    char lw[8];
                    for (size_t k = 0; k < wlen; k++) lw[k] = (char)tolower((unsigned char)text[ws + k]);
                    lw[wlen] = '\0';
                    if (strcmp(lw, "al") == 0 || strcmp(lw, "fig") == 0 || strcmp(lw, "eq") == 0 ||
                        strcmp(lw, "sec") == 0 || strcmp(lw, "vol") == 0 || strcmp(lw, "pp") == 0 ||
                        strcmp(lw, "dr") == 0 || strcmp(lw, "mr") == 0 || strcmp(lw, "vs") == 0 ||
                        strcmp(lw, "etc") == 0 || strcmp(lw, "proc") == 0 || strcmp(lw, "conf") == 0) {
                        continue;
                    }
                }
            }
            size_t j = i + 1;
            while (j < ce && (text[j] == '"' || text[j] == '\'' || text[j] == ')' || text[j] == ']')) j++;
            if (j >= ce || isspace((unsigned char)text[j])) {
                return true;
            }
        }
    }
    return false;
}

/* Validate local coherence, meaningful non-stop word overlap, and sentence boundary integrity. */
static bool validate_modified_subregion(
    const StTokenizedDoc *query_doc,
    const StDocPair *pairs,
    size_t left,
    size_t right,
    size_t min_aligned,
    double min_ratio,
    bool exclude_insignificant,
    size_t min_distinct_meaningful
) {
    if (right < left) return false;
    size_t aligned_cnt = right - left + 1;
    if (aligned_cnt < min_aligned || aligned_cnt < 2) return false;

    size_t q_span = pairs[right].q_idx - pairs[left].q_idx + 1;
    size_t s_span = pairs[right].s_idx - pairs[left].s_idx + 1;
    size_t denom = (q_span > s_span) ? q_span : s_span;
    if (denom == 0 || (((double)aligned_cnt / (double)denom) + 1e-9) < min_ratio) {
        return false;
    }

    /* Count distinct and total meaningful non-stop words among ALIGNED query tokens */
    size_t stack_idx[128];
    size_t *idx_buf = (aligned_cnt <= 128) ? stack_idx : (size_t *)malloc(aligned_cnt * sizeof(size_t));
    if (!idx_buf) return false;
    for (size_t i = 0; i < aligned_cnt; i++) {
        idx_buf[i] = pairs[left + i].q_idx;
    }
    size_t total_meaningful = 0;
    size_t distinct_meaningful = st_count_distinct_meaningful_indices(
        query_doc->tokens, query_doc->token_count, idx_buf, aligned_cnt, &total_meaningful
    );
    bool is_boilerplate = exclude_insignificant &&
        st_is_common_academic_phrase_indices(query_doc->tokens, query_doc->token_count, idx_buf, aligned_cnt);
    if (idx_buf != stack_idx) free(idx_buf);

    /* Never accept stop-word-only / non-meaningful-only alignments */
    if (total_meaningful == 0) return false;
    if (is_boilerplate) return false;

    if (!exclude_insignificant) return true;

    size_t req_distinct = (min_distinct_meaningful > ST_DEFAULT_MIN_LCS_DISTINCT_MEANINGFUL_WORDS)
                              ? min_distinct_meaningful
                              : ST_DEFAULT_MIN_LCS_DISTINCT_MEANINGFUL_WORDS;
    if (distinct_meaningful < req_distinct) return false;
    if (total_meaningful < ST_DEFAULT_MIN_LCS_MEANINGFUL_WORDS) return false;
    /* At least 35% of aligned tokens must be meaningful non-stop words */
    if (total_meaningful * 100 < aligned_cnt * 35) return false;

    /* Require a locally coherent core (contiguous exact run >= 4 with >= 2 meaningful words,
     * OR tight local run >= 5 with step <= 2 and >= 3 meaningful words) so scattered common words fail. */
    bool has_coherent_core = false;
    size_t exact_run = 1;
    size_t exact_run_meaningful = st_is_meaningful_word(query_doc->tokens[pairs[left].q_idx].normalized) ? 1 : 0;
    size_t tight_run = 1;
    size_t tight_run_meaningful = exact_run_meaningful;

    /* Also enforce sentence-boundary coherence: if crossing a sentence break, every sentence chunk
     * inside [left..right] must carry >= 2 aligned meaningful words and cross with tight gap <= 3. */
    size_t chunk_meaningful = exact_run_meaningful;
    bool crossed_sentence = false;

    for (size_t i = left + 1; i <= right; i++) {
        size_t dq = pairs[i].q_idx - pairs[i - 1].q_idx;
        size_t ds = pairs[i].s_idx - pairs[i - 1].s_idx;
        bool is_m = st_is_meaningful_word(query_doc->tokens[pairs[i].q_idx].normalized);

        if (is_sentence_break_between(query_doc, pairs[i - 1].q_idx, pairs[i].q_idx)) {
            if (dq > 3 || ds > 3) return false;
            if (chunk_meaningful < 2) return false;
            crossed_sentence = true;
            chunk_meaningful = is_m ? 1 : 0;
        } else {
            if (is_m) chunk_meaningful++;
        }

        if (dq == 1 && ds == 1) {
            exact_run++;
            if (is_m) exact_run_meaningful++;
        } else {
            exact_run = 1;
            exact_run_meaningful = is_m ? 1 : 0;
        }
        if (exact_run >= 4 && exact_run_meaningful >= 2) {
            has_coherent_core = true;
        }

        if (dq <= 2 && ds <= 2) {
            tight_run++;
            if (is_m) tight_run_meaningful++;
        } else {
            tight_run = 1;
            tight_run_meaningful = is_m ? 1 : 0;
        }
        if (tight_run >= 5 && tight_run_meaningful >= 3) {
            has_coherent_core = true;
        }
    }

    if (crossed_sentence && chunk_meaningful < 2) return false;
    if (!has_coherent_core) return false;

    return true;
}

static bool find_dense_subregion(
    const StTokenizedDoc *query_doc,
    const StDocPair *pairs,
    size_t m,
    size_t min_aligned,
    double min_ratio,
    bool exclude_insignificant,
    size_t min_distinct_meaningful,
    size_t *out_left,
    size_t *out_right
) {
    if (m < min_aligned) return false;

    bool found = false;
    size_t best_count = 0;
    size_t best_l = 0;
    size_t best_r = 0;

    /* Split on gaps > LCS_MAX_STEP_GAP so stray distant words never stretch a match */
    size_t run_start = 0;
    while (run_start < m) {
        size_t run_end = run_start;
        while (run_end + 1 < m) {
            size_t dq = pairs[run_end + 1].q_idx - pairs[run_end].q_idx;
            size_t ds = pairs[run_end + 1].s_idx - pairs[run_end].s_idx;
            if (dq > LCS_MAX_STEP_GAP || ds > LCS_MAX_STEP_GAP) break;
            run_end++;
        }

        if (run_end - run_start + 1 >= min_aligned) {
            for (size_t left = run_start; left + min_aligned - 1 <= run_end; left++) {
                for (size_t right = run_end; right >= left + min_aligned - 1; right--) {
                    size_t aligned_cnt = right - left + 1;
                    if (aligned_cnt <= best_count) break;
                    if (validate_modified_subregion(
                            query_doc,
                            pairs,
                            left,
                            right,
                            min_aligned,
                            min_ratio,
                            exclude_insignificant,
                            min_distinct_meaningful)) {
                        best_count = aligned_cnt;
                        best_l = left;
                        best_r = right;
                        found = true;
                        break;
                    }
                    if (right == 0) break;
                }
            }
        }
        run_start = run_end + 1;
    }

    if (found) {
        *out_left = best_l;
        *out_right = best_r;
    }
    return found;
}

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
) {
    if (!out_modified || !out_modified_count) return -1;
    *out_modified = NULL;
    *out_modified_count = 0;

    if (!verified_anchors || verified_anchor_count == 0 ||
        query_doc->token_count == 0 || source_doc->token_count == 0) {
        return 0;
    }

    size_t eff_min_mod = min_passage_length;
    if (exclude_insignificant_matches) {
        size_t mod_floor = (min_modified_passage_length > 0)
                               ? min_modified_passage_length
                               : ST_DEFAULT_MIN_LCS_PASSAGE_LEN;
        if (eff_min_mod < mod_floor) eff_min_mod = mod_floor;
    }
    if (eff_min_mod < 3) eff_min_mod = 3;

    /* Mark query token indices already covered by exact matches for this source */
    unsigned char *exact_mask = (unsigned char *)calloc(query_doc->token_count, 1);
    if (!exact_mask) return -1;
    for (size_t i = 0; i < exact_passage_count; i++) {
        size_t s = exact_passages[i].query_start_token;
        size_t e = exact_passages[i].query_end_token;
        if (e > query_doc->token_count) e = query_doc->token_count;
        for (size_t p = s; p < e; p++) exact_mask[p] = 1;
    }

    /* Sort anchors by (query_pos, source_pos) and cluster nearby monotonically consistent anchors */
    StAnchorMatch *ordered = (StAnchorMatch *)malloc(verified_anchor_count * sizeof(StAnchorMatch));
    if (!ordered) {
        free(exact_mask);
        return -1;
    }
    memcpy(ordered, verified_anchors, verified_anchor_count * sizeof(StAnchorMatch));
    if (st_merge_sort(ordered, verified_anchor_count, sizeof(StAnchorMatch), compare_anchor_pos, NULL) != 0) {
        free(ordered);
        free(exact_mask);
        return -1;
    }

    typedef struct {
        size_t q_min, q_max, s_min, s_max;
        size_t last_q, last_s;
    } Cluster;

    Cluster *clusters = (Cluster *)malloc(verified_anchor_count * sizeof(Cluster));
    if (!clusters) {
        free(ordered);
        free(exact_mask);
        return -1;
    }
    size_t cluster_count = 0;

    for (size_t i = 0; i < verified_anchor_count; i++) {
        size_t aq = ordered[i].query_pos;
        size_t as = ordered[i].source_pos;
        bool placed = false;

        for (size_t ci = cluster_count; ci > 0; ci--) {
            Cluster *c = &clusters[ci - 1];
            if (aq >= c->last_q && as >= c->last_s) {
                size_t dq = aq - c->last_q;
                size_t ds = as - c->last_s;
                size_t drift = (dq > ds) ? (dq - ds) : (ds - dq);
                if (dq <= LCS_MAX_ANCHOR_GAP && ds <= LCS_MAX_ANCHOR_GAP && drift <= LCS_MAX_DIAGONAL_DRIFT) {
                    size_t new_q_max = (aq + k > c->q_max) ? (aq + k) : c->q_max;
                    size_t new_s_max = (as + k > c->s_max) ? (as + k) : c->s_max;
                    if ((new_q_max - c->q_min) <= max_window_tokens &&
                        (new_s_max - c->s_min) <= max_window_tokens) {
                        c->q_max = new_q_max;
                        c->s_max = new_s_max;
                        c->last_q = aq;
                        c->last_s = as;
                        placed = true;
                        break;
                    }
                }
            }
        }
        if (!placed) {
            clusters[cluster_count].q_min = aq;
            clusters[cluster_count].q_max = aq + k;
            clusters[cluster_count].s_min = as;
            clusters[cluster_count].s_max = as + k;
            clusters[cluster_count].last_q = aq;
            clusters[cluster_count].last_s = as;
            cluster_count++;
        }
    }
    free(ordered);

    StCandidateWindow *windows = (StCandidateWindow *)malloc(cluster_count * sizeof(StCandidateWindow));
    if (!windows) {
        free(clusters);
        free(exact_mask);
        return -1;
    }

    for (size_t i = 0; i < cluster_count; i++) {
        Cluster *c = &clusters[i];
        size_t rem_q = (max_window_tokens > (c->q_max - c->q_min)) ? (max_window_tokens - (c->q_max - c->q_min)) : 0;
        size_t rem_s = (max_window_tokens > (c->s_max - c->s_min)) ? (max_window_tokens - (c->s_max - c->s_min)) : 0;
        size_t pad_q = (LCS_ANCHOR_PADDING < rem_q / 2) ? LCS_ANCHOR_PADDING : (rem_q / 2);
        size_t pad_s = (LCS_ANCHOR_PADDING < rem_s / 2) ? LCS_ANCHOR_PADDING : (rem_s / 2);

        size_t qs = (c->q_min > pad_q) ? (c->q_min - pad_q) : 0;
        size_t qe = (c->q_max + pad_q < query_doc->token_count) ? (c->q_max + pad_q) : query_doc->token_count;
        size_t ss = (c->s_min > pad_s) ? (c->s_min - pad_s) : 0;
        size_t se = (c->s_max + pad_s < source_doc->token_count) ? (c->s_max + pad_s) : source_doc->token_count;

        if (qe - qs > max_window_tokens) qe = qs + max_window_tokens;
        if (se - ss > max_window_tokens) se = ss + max_window_tokens;

        size_t uncov = 0;
        for (size_t p = qs; p < qe; p++) {
            if (!exact_mask[p]) uncov++;
        }
        windows[i].q_start = qs;
        windows[i].q_end = qe;
        windows[i].s_start = ss;
        windows[i].s_end = se;
        windows[i].uncovered_tokens = uncov;
    }
    free(clusters);

    if (st_merge_sort(windows, cluster_count, sizeof(StCandidateWindow), compare_window_uncovered_desc, NULL) != 0) {
        free(windows);
        free(exact_mask);
        return -1;
    }

    size_t max_w = (cluster_count < LCS_MAX_WINDOWS_PER_SOURCE) ? cluster_count : LCS_MAX_WINDOWS_PER_SOURCE;
    StMatchedPassage *results = (StMatchedPassage *)calloc(max_w > 0 ? max_w : 1, sizeof(StMatchedPassage));
    size_t res_count = 0;

    size_t *q_indices = (size_t *)malloc(max_window_tokens * sizeof(size_t));
    size_t *s_indices = (size_t *)malloc(max_window_tokens * sizeof(size_t));
    const char **q_words = (const char **)malloc(max_window_tokens * sizeof(const char *));
    const char **s_words = (const char **)malloc(max_window_tokens * sizeof(const char *));
    StDocPair *doc_pairs = (StDocPair *)malloc(max_window_tokens * sizeof(StDocPair));

    if (!results || !q_indices || !s_indices || !q_words || !s_words || !doc_pairs) {
        free(results);
        free(q_indices);
        free(s_indices);
        free(q_words);
        free(s_words);
        free(doc_pairs);
        free(windows);
        free(exact_mask);
        return -1;
    }

    for (size_t wi = 0; wi < max_w; wi++) {
        StCandidateWindow *w = &windows[wi];
        if (w->uncovered_tokens < 3) continue;

        size_t q_len = 0;
        for (size_t p = w->q_start; p < w->q_end && q_len < max_window_tokens; p++) {
            if (query_doc->tokens[p].eligible) {
                q_indices[q_len] = p;
                q_words[q_len] = query_doc->tokens[p].normalized;
                q_len++;
            }
        }
        size_t s_len = 0;
        for (size_t p = w->s_start; p < w->s_end && s_len < max_window_tokens; p++) {
            if (source_doc->tokens[p].eligible) {
                s_indices[s_len] = p;
                s_words[s_len] = source_doc->tokens[p].normalized;
                s_len++;
            }
        }
        if (q_len < eff_min_mod || s_len < eff_min_mod) continue;

        StLCSResult lcs;
        if (st_compute_token_lcs(q_words, q_len, s_words, s_len, &lcs) != 0) continue;
        if (lcs.length < eff_min_mod) {
            st_lcs_result_free(&lcs);
            continue;
        }

        for (size_t i = 0; i < lcs.length; i++) {
            doc_pairs[i].q_idx = q_indices[lcs.aligned_a[i]];
            doc_pairs[i].s_idx = s_indices[lcs.aligned_b[i]];
        }

        size_t dl = 0, dr = 0;
        bool has_dense = find_dense_subregion(
            query_doc,
            doc_pairs,
            lcs.length,
            eff_min_mod,
            min_alignment_ratio,
            exclude_insignificant_matches,
            min_distinct_meaningful_words,
            &dl,
            &dr
        );
        st_lcs_result_free(&lcs);
        if (!has_dense) continue;

        size_t aligned_cnt = dr - dl + 1;
        size_t q_start = doc_pairs[dl].q_idx;
        size_t q_end = doc_pairs[dr].q_idx + 1;
        size_t s_start = doc_pairs[dl].s_idx;
        size_t s_end = doc_pairs[dr].s_idx + 1;
        size_t q_span = q_end - q_start;
        size_t s_span = s_end - s_start;

        /* Skip if purely exact (already captured by exact matcher) */
        if (aligned_cnt == q_span && q_span == s_span) continue;

        size_t new_aligned = 0;
        size_t new_meaningful = 0;
        for (size_t i = dl; i <= dr; i++) {
            size_t qi = doc_pairs[i].q_idx;
            if (!exact_mask[qi]) {
                new_aligned++;
                if (st_is_meaningful_word(query_doc->tokens[qi].normalized)) {
                    new_meaningful++;
                }
            }
        }
        if (new_aligned < 3) continue;
        if (exclude_insignificant_matches && new_meaningful < 2) continue;

        /* Deduplicate overlapping modified passages within the same source */
        bool overlaps = false;
        for (size_t r = 0; r < res_count; r++) {
            size_t ps = results[r].query_start_token;
            size_t pe = results[r].query_end_token;
            size_t ov_s = (q_start > ps) ? q_start : ps;
            size_t ov_e = (q_end < pe) ? q_end : pe;
            if (ov_e > ov_s && ((double)(ov_e - ov_s) / (double)q_span) >= 0.6) {
                overlaps = true;
                break;
            }
        }
        if (overlaps) continue;

        size_t *aq = (size_t *)malloc(aligned_cnt * sizeof(size_t));
        size_t *as = (size_t *)malloc(aligned_cnt * sizeof(size_t));
        if (!aq || !as) {
            free(aq);
            free(as);
            continue;
        }
        for (size_t i = 0; i < aligned_cnt; i++) {
            aq[i] = doc_pairs[dl + i].q_idx;
            as[i] = doc_pairs[dl + i].s_idx;
        }
        size_t denom = (q_span > s_span) ? q_span : s_span;
        double ratio = denom > 0 ? ((double)aligned_cnt / (double)denom) : 0.0;

        if (st_build_passage(
                doc_id,
                ST_MATCH_MODIFIED,
                query_doc,
                source_doc,
                q_start,
                q_end,
                s_start,
                s_end,
                aq,
                as,
                aligned_cnt,
                ratio,
                &results[res_count]) == 0) {
            res_count++;
        }
        free(aq);
        free(as);
    }

    free(q_indices);
    free(s_indices);
    free(q_words);
    free(s_words);
    free(doc_pairs);
    free(windows);
    free(exact_mask);

    if (res_count > 1) {
        st_merge_sort(results, res_count, sizeof(StMatchedPassage), compare_passage_pos, NULL);
    }

    *out_modified = results;
    *out_modified_count = res_count;
    return 0;
}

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
) {
    return st_find_modified_passages_for_source_ex(
        doc_id,
        query_doc,
        source_doc,
        verified_anchors,
        verified_anchor_count,
        exact_passages,
        exact_passage_count,
        k,
        min_passage_length,
        ST_DEFAULT_MIN_LCS_PASSAGE_LEN,
        max_window_tokens,
        min_alignment_ratio,
        true,
        ST_DEFAULT_MIN_LCS_DISTINCT_MEANINGFUL_WORDS,
        out_modified,
        out_modified_count
    );
}
