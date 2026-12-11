#define _POSIX_C_SOURCE 200809L

#include "st_similarity.h"
#include "st_intervals.h"
#include "st_merge_sort.h"
#include "st_rolling_hash.h"
#include "st_winnowing.h"

#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static double now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

static double safe_percent(size_t numerator, size_t denominator) {
    if (denominator == 0) return 0.0;
    double raw = ((double)numerator / (double)denominator) * 100.0;
    if (raw < 0.0) raw = 0.0;
    if (raw > 100.0) raw = 100.0;
    return floor(raw * 100.0 + 0.5) / 100.0;
}

/* Deterministic Merge Sort comparator: total matched desc, exact matched desc, doc_id asc */
static int compare_source_rank(const void *a, const void *b, void *ctx) {
    (void)ctx;
    const StSourceSimilarity *sa = (const StSourceSimilarity *)a;
    const StSourceSimilarity *sb = (const StSourceSimilarity *)b;
    if (sa->total_matched_tokens > sb->total_matched_tokens) return -1;
    if (sa->total_matched_tokens < sb->total_matched_tokens) return 1;
    if (sa->exact_matched_tokens > sb->exact_matched_tokens) return -1;
    if (sa->exact_matched_tokens < sb->exact_matched_tokens) return 1;
    return strcmp(sa->doc_id, sb->doc_id);
}

static int compare_all_passages(const void *a, const void *b, void *ctx) {
    (void)ctx;
    const StMatchedPassage *pa = (const StMatchedPassage *)a;
    const StMatchedPassage *pb = (const StMatchedPassage *)b;
    if (pa->query_start_token < pb->query_start_token) return -1;
    if (pa->query_start_token > pb->query_start_token) return 1;
    if (pa->match_type < pb->match_type) return -1;
    if (pa->match_type > pb->match_type) return 1;
    int dc = strcmp(pa->doc_id, pb->doc_id);
    if (dc != 0) return dc;
    if (pa->source_start_token < pb->source_start_token) return -1;
    if (pa->source_start_token > pb->source_start_token) return 1;
    return 0;
}

static int append_intervals(StInterval **arr, size_t *count, size_t *cap, const StInterval *src, size_t n) {
    if (n == 0) return 0;
    if (*count + n > *cap) {
        size_t next_cap = (*cap == 0) ? 32 : *cap;
        while (next_cap < *count + n) next_cap *= 2;
        StInterval *grown = (StInterval *)realloc(*arr, next_cap * sizeof(StInterval));
        if (!grown) return -1;
        *arr = grown;
        *cap = next_cap;
    }
    memcpy(*arr + *count, src, n * sizeof(StInterval));
    *count += n;
    return 0;
}

static int append_positions(size_t **arr, size_t *count, size_t *cap, const size_t *src, size_t n) {
    if (n == 0) return 0;
    if (*count + n > *cap) {
        size_t next_cap = (*cap == 0) ? 64 : *cap;
        while (next_cap < *count + n) next_cap *= 2;
        size_t *grown = (size_t *)realloc(*arr, next_cap * sizeof(size_t));
        if (!grown) return -1;
        *arr = grown;
        *cap = next_cap;
    }
    memcpy(*arr + *count, src, n * sizeof(size_t));
    *count += n;
    return 0;
}

int st_analyze_document(
    const StTokenizedDoc *query_doc,
    const StInvertedIndex *index,
    StDocLookupFn doc_lookup,
    void *lookup_ctx,
    const StAnalysisConfig *config,
    StSimilarityResult *out_result
) {
    if (!query_doc || !index || !doc_lookup || !out_result) return -1;
    memset(out_result, 0, sizeof(*out_result));

    StAnalysisConfig cfg = config ? *config : st_default_config();
    out_result->config = cfg;
    out_result->total_query_tokens = query_doc->token_count;
    out_result->eligible_query_tokens = query_doc->eligible_token_count;
    out_result->excluded_bib_tokens = query_doc->excluded_bib_count;
    out_result->excluded_quote_tokens = query_doc->excluded_quote_count;

    if (query_doc->eligible_token_count == 0) {
        return -2; /* Empty / no eligible tokens */
    }

    double t_start = now_ms();

    /* Step 1 & 2: Rolling hash k-grams + Winnowing fingerprints */
    StKGramHash *kgrams = NULL;
    size_t kgram_count = 0;
    if (st_compute_rolling_hashes(query_doc->tokens, query_doc->token_count, (size_t)cfg.k, true, &kgrams, &kgram_count) != 0) {
        return -1;
    }

    StFingerprint *q_fps = NULL;
    size_t q_fp_count = 0;
    if (st_winnow(kgrams, kgram_count, (size_t)cfg.w, &q_fps, &q_fp_count) != 0) {
        free(kgrams);
        return -1;
    }
    free(kgrams);
    out_result->query_fingerprint_count = q_fp_count;

    /* Step 3: Inverted index candidate retrieval */
    StCandidateRetrievalResult retrieval;
    if (st_index_retrieve_candidates(index, q_fps, q_fp_count, false, 0, &retrieval) != 0) {
        free(q_fps);
        return -1;
    }
    free(q_fps);

    out_result->candidate_doc_count = retrieval.candidate_count;
    out_result->total_indexed_docs = retrieval.total_indexed_docs;
    out_result->filtered_noisy_fingerprints = retrieval.filtered_noisy_fingerprints;

    StInterval *global_exact_ivs = NULL;
    size_t global_exact_cnt = 0, global_exact_cap = 0;

    size_t *global_approx_pos = NULL;
    size_t global_approx_cnt = 0, global_approx_cap = 0;

    StSourceSimilarity *sources = NULL;
    size_t source_count = 0, source_cap = 0;

    StMatchedPassage *all_passages = NULL;
    size_t all_passage_count = 0, all_passage_cap = 0;

    /* Step 4 & 5: Per-candidate exact verification + bounded LCS */
    for (size_t c = 0; c < retrieval.candidate_count; c++) {
        const StCandidateDoc *cand = &retrieval.candidates[c];
        const StTokenizedDoc *ref_doc = doc_lookup(cand->doc_id, lookup_ctx);
        if (!ref_doc) continue;

        StSourceMatchOutcome exact_out;
        if (st_match_exact_passages_for_source_ex(
                cand->doc_id,
                query_doc,
                ref_doc,
                cand->anchors,
                cand->count,
                (size_t)cfg.k,
                (size_t)cfg.min_passage_length,
                cfg.exclude_insignificant_matches,
                (size_t)cfg.min_distinct_meaningful_words,
                &exact_out) != 0) {
            continue;
        }
        out_result->total_rejected_collisions += exact_out.rejected_collisions;

        StMatchedPassage *mod_passages = NULL;
        size_t mod_count = 0;
        if (cfg.enable_lcs && exact_out.verified_anchor_count > 0) {
            st_find_modified_passages_for_source_ex(
                cand->doc_id,
                query_doc,
                ref_doc,
                exact_out.verified_anchors,
                exact_out.verified_anchor_count,
                exact_out.passages,
                exact_out.passage_count,
                (size_t)cfg.k,
                (size_t)cfg.min_passage_length,
                (size_t)cfg.min_modified_passage_length,
                (size_t)cfg.max_lcs_window,
                cfg.min_lcs_ratio,
                cfg.exclude_insignificant_matches,
                (size_t)cfg.min_distinct_meaningful_words,
                &mod_passages,
                &mod_count
            );
        }

        if (exact_out.passage_count == 0 && mod_count == 0) {
            st_source_match_outcome_free(&exact_out);
            free(mod_passages);
            continue;
        }

        /* Per-source interval merging (no double counting within one paper) */
        StInterval *src_raw_ivs = NULL;
        if (exact_out.passage_count > 0) {
            src_raw_ivs = (StInterval *)malloc(exact_out.passage_count * sizeof(StInterval));
            for (size_t i = 0; i < exact_out.passage_count; i++) {
                src_raw_ivs[i].start = exact_out.passages[i].query_start_token;
                src_raw_ivs[i].end = exact_out.passages[i].query_end_token;
            }
        }

        size_t *src_approx_pos = NULL;
        size_t src_approx_cnt = 0, src_approx_cap = 0;
        for (size_t i = 0; i < mod_count; i++) {
            append_positions(
                &src_approx_pos,
                &src_approx_cnt,
                &src_approx_cap,
                mod_passages[i].aligned_query_positions,
                mod_passages[i].aligned_count
            );
        }

        StInterval *src_merged_exact = NULL;
        size_t src_merged_exact_cnt = 0;
        size_t src_exact_unique = 0, src_add_approx_unique = 0;
        st_compute_coverage(
            src_raw_ivs,
            exact_out.passage_count,
            src_approx_pos,
            src_approx_cnt,
            query_doc->tokens,
            query_doc->token_count,
            &src_merged_exact,
            &src_merged_exact_cnt,
            NULL,
            NULL,
            &src_exact_unique,
            &src_add_approx_unique
        );
        free(src_raw_ivs);

        size_t src_total = src_exact_unique + src_add_approx_unique;
        if (src_total == 0) {
            free(src_merged_exact);
            free(src_approx_pos);
            st_source_match_outcome_free(&exact_out);
            for (size_t i = 0; i < mod_count; i++) st_passage_free(&mod_passages[i]);
            free(mod_passages);
            continue;
        }

        append_intervals(&global_exact_ivs, &global_exact_cnt, &global_exact_cap, src_merged_exact, src_merged_exact_cnt);
        append_positions(&global_approx_pos, &global_approx_cnt, &global_approx_cap, src_approx_pos, src_approx_cnt);
        free(src_approx_pos);

        if (source_count == source_cap) {
            source_cap = (source_cap == 0) ? 8 : (source_cap * 2);
            sources = (StSourceSimilarity *)realloc(sources, source_cap * sizeof(StSourceSimilarity));
        }
        StSourceSimilarity *ss = &sources[source_count++];
        memset(ss, 0, sizeof(*ss));
        ss->doc_id = st_strdup(cand->doc_id);
        ss->exact_matched_tokens = src_exact_unique;
        ss->additional_approx_tokens = src_add_approx_unique;
        ss->total_matched_tokens = src_total;
        ss->exact_similarity_percent = safe_percent(src_exact_unique, query_doc->eligible_token_count);
        ss->additional_approx_percent = safe_percent(src_add_approx_unique, query_doc->eligible_token_count);
        ss->total_similarity_percent = safe_percent(src_total, query_doc->eligible_token_count);
        ss->exact_passage_count = exact_out.passage_count;
        ss->modified_passage_count = mod_count;
        ss->rejected_collisions = exact_out.rejected_collisions;
        ss->exact_intervals = src_merged_exact;
        ss->exact_interval_count = src_merged_exact_cnt;

        /* Move passages into global all_passages array */
        size_t need = all_passage_count + exact_out.passage_count + mod_count;
        if (need > all_passage_cap) {
            size_t next_cap = (all_passage_cap == 0) ? 16 : all_passage_cap;
            while (next_cap < need) next_cap *= 2;
            all_passages = (StMatchedPassage *)realloc(all_passages, next_cap * sizeof(StMatchedPassage));
            all_passage_cap = next_cap;
        }
        for (size_t i = 0; i < exact_out.passage_count; i++) {
            all_passages[all_passage_count++] = exact_out.passages[i];
            memset(&exact_out.passages[i], 0, sizeof(StMatchedPassage));
        }
        for (size_t i = 0; i < mod_count; i++) {
            all_passages[all_passage_count++] = mod_passages[i];
            memset(&mod_passages[i], 0, sizeof(StMatchedPassage));
        }
        st_source_match_outcome_free(&exact_out);
        free(mod_passages);
    }

    st_retrieval_result_free(&retrieval);

    /* Step 6: Global interval merging across ALL sources (zero double counting) */
    st_compute_coverage(
        global_exact_ivs,
        global_exact_cnt,
        global_approx_pos,
        global_approx_cnt,
        query_doc->tokens,
        query_doc->token_count,
        &out_result->merged_exact_intervals,
        &out_result->merged_exact_count,
        &out_result->additional_approx_intervals,
        &out_result->additional_approx_count,
        &out_result->unique_exact_matched_tokens,
        &out_result->unique_additional_approx_tokens
    );
    free(global_exact_ivs);
    free(global_approx_pos);

    out_result->unique_total_matched_tokens =
        out_result->unique_exact_matched_tokens + out_result->unique_additional_approx_tokens;
    out_result->exact_similarity_percent =
        safe_percent(out_result->unique_exact_matched_tokens, query_doc->eligible_token_count);
    out_result->additional_approx_similarity_percent =
        safe_percent(out_result->unique_additional_approx_tokens, query_doc->eligible_token_count);
    out_result->overall_similarity_percent =
        safe_percent(out_result->unique_total_matched_tokens, query_doc->eligible_token_count);

    /* Step 7: Explicit Merge Sort ranking with deterministic doc_id tie-breaking */
    if (source_count > 1) {
        st_merge_sort(sources, source_count, sizeof(StSourceSimilarity), compare_source_rank, NULL);
    }
    if (all_passage_count > 1) {
        st_merge_sort(all_passages, all_passage_count, sizeof(StMatchedPassage), compare_all_passages, NULL);
    }

    out_result->ranked_sources = sources;
    out_result->ranked_source_count = source_count;
    out_result->all_passages = all_passages;
    out_result->all_passage_count = all_passage_count;
    out_result->execution_time_ms = floor((now_ms() - t_start) * 1000.0 + 0.5) / 1000.0;
    return 0;
}

void st_similarity_result_free(StSimilarityResult *res) {
    if (!res) return;
    free(res->merged_exact_intervals);
    free(res->additional_approx_intervals);
    for (size_t i = 0; i < res->ranked_source_count; i++) {
        free(res->ranked_sources[i].doc_id);
        free(res->ranked_sources[i].exact_intervals);
    }
    free(res->ranked_sources);
    for (size_t i = 0; i < res->all_passage_count; i++) {
        st_passage_free(&res->all_passages[i]);
    }
    free(res->all_passages);
    memset(res, 0, sizeof(*res));
}

static void format_kgram_text(const StTokenizedDoc *doc, size_t pos, size_t k, char *buf, size_t buf_sz) {
    size_t cur = 0;
    buf[0] = '\0';
    for (size_t j = 0; j < k && pos + j < doc->token_count; j++) {
        const char *w = doc->tokens[pos + j].normalized;
        size_t wl = strlen(w);
        if (cur + wl + 2 >= buf_sz) break;
        if (j > 0) buf[cur++] = ' ';
        memcpy(buf + cur, w, wl);
        cur += wl;
    }
    buf[cur] = '\0';
}

static cJSON *passage_to_trace_json(const StMatchedPassage *p, const char *title) {
    cJSON *obj = cJSON_CreateObject();
    cJSON_AddStringToObject(obj, "doc_id", p->doc_id);
    cJSON_AddStringToObject(obj, "paper_title", title ? title : p->doc_id);
    cJSON_AddStringToObject(obj, "match_type", p->match_type == ST_MATCH_EXACT ? "exact" : "potential_modified");
    cJSON_AddNumberToObject(obj, "query_start_token", (double)p->query_start_token);
    cJSON_AddNumberToObject(obj, "query_end_token", (double)p->query_end_token);
    cJSON_AddNumberToObject(obj, "source_start_token", (double)p->source_start_token);
    cJSON_AddNumberToObject(obj, "source_end_token", (double)p->source_end_token);
    cJSON_AddNumberToObject(obj, "matched_token_count", (double)p->matched_token_count);
    cJSON_AddNumberToObject(obj, "alignment_ratio", floor(p->alignment_ratio * 10000.0 + 0.5) / 10000.0);
    cJSON_AddStringToObject(obj, "query_excerpt", p->query_excerpt ? p->query_excerpt : "");
    cJSON_AddStringToObject(obj, "source_excerpt", p->source_excerpt ? p->source_excerpt : "");
    return obj;
}

cJSON *st_trace_algorithm_pipeline(
    const StTokenizedDoc *query_doc,
    const StInvertedIndex *index,
    StDocLookupFn doc_lookup,
    StTitleLookupFn title_lookup,
    void *lookup_ctx,
    const StAnalysisConfig *config
) {
    if (!query_doc || !index || !doc_lookup) return NULL;
    StAnalysisConfig cfg = config ? *config : st_default_config();

    cJSON *root = cJSON_CreateObject();
    cJSON *params = cJSON_AddObjectToObject(root, "parameters");
    cJSON_AddNumberToObject(params, "k", cfg.k);
    cJSON_AddNumberToObject(params, "w", cfg.w);
    cJSON_AddNumberToObject(params, "min_passage_length", cfg.min_passage_length);
    cJSON_AddNumberToObject(params, "min_modified_passage_length", cfg.min_modified_passage_length);
    cJSON_AddNumberToObject(params, "min_lcs_ratio", cfg.min_lcs_ratio);
    cJSON_AddBoolToObject(params, "enable_lcs", cfg.enable_lcs);
    cJSON_AddBoolToObject(params, "exclude_bibliography", cfg.exclude_bibliography);
    cJSON_AddBoolToObject(params, "exclude_quotes", cfg.exclude_quotes);
    cJSON_AddBoolToObject(params, "exclude_insignificant_matches", cfg.exclude_insignificant_matches);
    cJSON_AddNumberToObject(params, "min_distinct_meaningful_words", cfg.min_distinct_meaningful_words);

    /* Stage 1: Tokenization */
    cJSON *st1 = cJSON_AddObjectToObject(root, "stage_1_tokenization");
    cJSON_AddNumberToObject(st1, "total_tokens", (double)query_doc->token_count);
    cJSON_AddNumberToObject(st1, "eligible_tokens", (double)query_doc->eligible_token_count);
    cJSON *toks_arr = cJSON_AddArrayToObject(st1, "tokens");
    size_t tok_lim = query_doc->token_count < 200 ? query_doc->token_count : 200;
    for (size_t i = 0; i < tok_lim; i++) {
        const StToken *t = &query_doc->tokens[i];
        cJSON *to = cJSON_CreateObject();
        cJSON_AddStringToObject(to, "normalized", t->normalized);
        cJSON_AddStringToObject(to, "original", t->original);
        cJSON_AddNumberToObject(to, "index", (double)t->index);
        cJSON_AddNumberToObject(to, "char_start", (double)t->char_start);
        cJSON_AddNumberToObject(to, "char_end", (double)t->char_end);
        cJSON_AddNumberToObject(to, "page", t->page);
        cJSON_AddBoolToObject(to, "eligible", t->eligible);
        cJSON_AddItemToArray(toks_arr, to);
    }

    /* Stage 2: Rolling Hash */
    StKGramHash *kgrams = NULL;
    size_t kgram_count = 0;
    st_compute_rolling_hashes(query_doc->tokens, query_doc->token_count, (size_t)cfg.k, true, &kgrams, &kgram_count);

    cJSON *st2 = cJSON_AddObjectToObject(root, "stage_2_rolling_hash");
    cJSON_AddNumberToObject(st2, "k", cfg.k);
    cJSON_AddNumberToObject(st2, "kgram_count", (double)kgram_count);
    cJSON *kg_arr = cJSON_AddArrayToObject(st2, "kgrams");
    char gram_buf[512];
    char num_buf[32];
    char hex_buf[32];
    size_t kg_lim = kgram_count < 150 ? kgram_count : 150;
    for (size_t i = 0; i < kg_lim; i++) {
        cJSON *go = cJSON_CreateObject();
        cJSON_AddNumberToObject(go, "position", (double)kgrams[i].position);
        snprintf(num_buf, sizeof(num_buf), "%" PRIu64, kgrams[i].hash_value);
        snprintf(hex_buf, sizeof(hex_buf), "0x%016" PRIx64, kgrams[i].hash_value);
        format_kgram_text(query_doc, kgrams[i].position, (size_t)cfg.k, gram_buf, sizeof(gram_buf));
        cJSON_AddStringToObject(go, "hash_value", num_buf);
        cJSON_AddStringToObject(go, "hash_hex", hex_buf);
        cJSON_AddStringToObject(go, "kgram_text", gram_buf);
        cJSON_AddItemToArray(kg_arr, go);
    }

    /* Stage 3: Winnowing */
    StFingerprint *fps = NULL;
    size_t fp_count = 0;
    StWinnowStep *steps = NULL;
    size_t step_count = 0;
    st_winnow_with_trace(kgrams, kgram_count, (size_t)cfg.w, &fps, &fp_count, &steps, &step_count);
    free(kgrams);

    cJSON *st3 = cJSON_AddObjectToObject(root, "stage_3_winnowing");
    cJSON_AddNumberToObject(st3, "window_size", cfg.w);
    cJSON_AddNumberToObject(st3, "fingerprint_count", (double)fp_count);
    double comp = (fp_count > 0) ? (floor(((double)kgram_count / (double)fp_count) * 100.0 + 0.5) / 100.0) : 0.0;
    cJSON_AddNumberToObject(st3, "compression_ratio", comp);
    cJSON *fp_arr = cJSON_AddArrayToObject(st3, "fingerprints");
    size_t fp_lim = fp_count < 150 ? fp_count : 150;
    for (size_t i = 0; i < fp_lim; i++) {
        cJSON *fo = cJSON_CreateObject();
        cJSON_AddNumberToObject(fo, "position", (double)fps[i].position);
        snprintf(num_buf, sizeof(num_buf), "%" PRIu64, fps[i].hash_value);
        snprintf(hex_buf, sizeof(hex_buf), "0x%016" PRIx64, fps[i].hash_value);
        format_kgram_text(query_doc, fps[i].position, (size_t)cfg.k, gram_buf, sizeof(gram_buf));
        cJSON_AddStringToObject(fo, "hash_value", num_buf);
        cJSON_AddStringToObject(fo, "hash_hex", hex_buf);
        cJSON_AddStringToObject(fo, "kgram_text", gram_buf);
        cJSON_AddItemToArray(fp_arr, fo);
    }
    cJSON *step_arr = cJSON_AddArrayToObject(st3, "window_steps");
    size_t step_lim = step_count < 120 ? step_count : 120;
    for (size_t i = 0; i < step_lim; i++) {
        cJSON *so = cJSON_CreateObject();
        cJSON_AddNumberToObject(so, "window_index", (double)steps[i].window_index);
        cJSON_AddNumberToObject(so, "start_kgram_pos", (double)steps[i].start_kgram_pos);
        cJSON_AddNumberToObject(so, "end_kgram_pos", (double)steps[i].end_kgram_pos);
        cJSON_AddNumberToObject(so, "selected_position", (double)steps[i].selected_position);
        snprintf(hex_buf, sizeof(hex_buf), "0x%016" PRIx64, steps[i].selected_hash);
        cJSON_AddStringToObject(so, "selected_hash_hex", hex_buf);
        cJSON_AddBoolToObject(so, "newly_emitted", steps[i].newly_emitted);
        cJSON_AddItemToArray(step_arr, so);
    }
    free(steps);

    /* Stage 4: Inverted Index Lookup */
    StCandidateRetrievalResult retrieval;
    st_index_retrieve_candidates(index, fps, fp_count, true, 120, &retrieval);
    free(fps);

    cJSON *st4 = cJSON_AddObjectToObject(root, "stage_4_inverted_index");
    cJSON_AddNumberToObject(st4, "total_indexed_docs", (double)retrieval.total_indexed_docs);
    cJSON_AddNumberToObject(st4, "candidate_docs_found", (double)retrieval.candidate_count);
    cJSON_AddNumberToObject(st4, "matched_query_fingerprints", (double)retrieval.matched_query_fingerprints);
    cJSON_AddNumberToObject(st4, "filtered_noisy_fingerprints", (double)retrieval.filtered_noisy_fingerprints);
    cJSON_AddNumberToObject(st4, "total_candidate_anchors", (double)retrieval.total_candidate_anchors);
    cJSON *lt_arr = cJSON_AddArrayToObject(st4, "lookup_trace");
    for (size_t i = 0; i < retrieval.trace_count; i++) {
        const StLookupTraceEntry *te = &retrieval.trace_entries[i];
        cJSON *lo = cJSON_CreateObject();
        cJSON_AddNumberToObject(lo, "query_pos", (double)te->query_pos);
        snprintf(hex_buf, sizeof(hex_buf), "0x%016" PRIx64, te->hash_value);
        format_kgram_text(query_doc, te->query_pos, (size_t)cfg.k, gram_buf, sizeof(gram_buf));
        cJSON_AddStringToObject(lo, "hash_hex", hex_buf);
        cJSON_AddStringToObject(lo, "kgram_text", gram_buf);
        cJSON_AddNumberToObject(lo, "hit_count", (double)te->hit_count);
        cJSON_AddBoolToObject(lo, "filtered", te->filtered);
        cJSON *hits_arr = cJSON_AddArrayToObject(lo, "hits");
        if (te->hits) {
            for (size_t h = 0; h < te->hit_count; h++) {
                cJSON *ho = cJSON_CreateObject();
                const char *ptitle = title_lookup ? title_lookup(te->hits[h].doc_id, lookup_ctx) : te->hits[h].doc_id;
                cJSON_AddStringToObject(ho, "doc_id", te->hits[h].doc_id);
                cJSON_AddStringToObject(ho, "paper_title", ptitle ? ptitle : te->hits[h].doc_id);
                cJSON_AddNumberToObject(ho, "source_pos", (double)te->hits[h].position);
                cJSON_AddItemToArray(hits_arr, ho);
            }
        }
        cJSON_AddItemToArray(lt_arr, lo);
    }

    /* Stage 5: Verified Passage Extension & Bounded LCS */
    cJSON *st5 = cJSON_AddObjectToObject(root, "stage_5_passage_matching");
    cJSON *exact_arr = cJSON_AddArrayToObject(st5, "exact_matches");
    cJSON *mod_arr = cJSON_AddArrayToObject(st5, "modified_matches");
    size_t total_verified = 0, total_rejected = 0;

    StInterval *raw_ivs = NULL;
    size_t raw_iv_cnt = 0, raw_iv_cap = 0;
    size_t *approx_pos = NULL;
    size_t approx_cnt = 0, approx_cap = 0;

    for (size_t c = 0; c < retrieval.candidate_count; c++) {
        const StCandidateDoc *cand = &retrieval.candidates[c];
        const StTokenizedDoc *ref_doc = doc_lookup(cand->doc_id, lookup_ctx);
        if (!ref_doc) continue;
        const char *ptitle = title_lookup ? title_lookup(cand->doc_id, lookup_ctx) : cand->doc_id;

        StSourceMatchOutcome out;
        if (st_match_exact_passages_for_source_ex(
                cand->doc_id, query_doc, ref_doc, cand->anchors, cand->count,
                (size_t)cfg.k, (size_t)cfg.min_passage_length,
                cfg.exclude_insignificant_matches, (size_t)cfg.min_distinct_meaningful_words, &out) == 0) {
            total_verified += out.verified_anchor_count;
            total_rejected += out.rejected_collisions;
            for (size_t i = 0; i < out.passage_count; i++) {
                StInterval iv = { out.passages[i].query_start_token, out.passages[i].query_end_token };
                append_intervals(&raw_ivs, &raw_iv_cnt, &raw_iv_cap, &iv, 1);
                cJSON_AddItemToArray(exact_arr, passage_to_trace_json(&out.passages[i], ptitle));
            }
            if (cfg.enable_lcs && out.verified_anchor_count > 0) {
                StMatchedPassage *mods = NULL;
                size_t mcnt = 0;
                if (st_find_modified_passages_for_source_ex(
                        cand->doc_id, query_doc, ref_doc,
                        out.verified_anchors, out.verified_anchor_count,
                        out.passages, out.passage_count,
                        (size_t)cfg.k, (size_t)cfg.min_passage_length,
                        (size_t)cfg.min_modified_passage_length,
                        (size_t)cfg.max_lcs_window, cfg.min_lcs_ratio,
                        cfg.exclude_insignificant_matches, (size_t)cfg.min_distinct_meaningful_words,
                        &mods, &mcnt) == 0) {
                    for (size_t i = 0; i < mcnt; i++) {
                        append_positions(&approx_pos, &approx_cnt, &approx_cap,
                                         mods[i].aligned_query_positions, mods[i].aligned_count);
                        cJSON_AddItemToArray(mod_arr, passage_to_trace_json(&mods[i], ptitle));
                        st_passage_free(&mods[i]);
                    }
                    free(mods);
                }
            }
            st_source_match_outcome_free(&out);
        }
    }
    st_retrieval_result_free(&retrieval);

    cJSON_AddNumberToObject(st5, "verified_anchors", (double)total_verified);
    cJSON_AddNumberToObject(st5, "rejected_collisions", (double)total_rejected);

    /* Stage 6: Interval Merging */
    StInterval *merged_exact = NULL, *add_approx = NULL;
    size_t merged_cnt = 0, add_cnt = 0, exact_toks = 0, add_toks = 0;
    st_compute_coverage(
        raw_ivs, raw_iv_cnt, approx_pos, approx_cnt,
        query_doc->tokens, query_doc->token_count,
        &merged_exact, &merged_cnt, &add_approx, &add_cnt,
        &exact_toks, &add_toks
    );

    cJSON *st6 = cJSON_AddObjectToObject(root, "stage_6_interval_merging");
    cJSON *raw_arr = cJSON_AddArrayToObject(st6, "raw_exact_intervals");
    for (size_t i = 0; i < raw_iv_cnt; i++) {
        cJSON *o = cJSON_CreateObject();
        cJSON_AddNumberToObject(o, "start", (double)raw_ivs[i].start);
        cJSON_AddNumberToObject(o, "end", (double)raw_ivs[i].end);
        cJSON_AddNumberToObject(o, "length", (double)(raw_ivs[i].end - raw_ivs[i].start));
        cJSON_AddItemToArray(raw_arr, o);
    }
    cJSON *m_arr = cJSON_AddArrayToObject(st6, "merged_exact_intervals");
    for (size_t i = 0; i < merged_cnt; i++) {
        cJSON *o = cJSON_CreateObject();
        cJSON_AddNumberToObject(o, "start", (double)merged_exact[i].start);
        cJSON_AddNumberToObject(o, "end", (double)merged_exact[i].end);
        cJSON_AddNumberToObject(o, "length", (double)(merged_exact[i].end - merged_exact[i].start));
        cJSON_AddItemToArray(m_arr, o);
    }
    cJSON *a_arr = cJSON_AddArrayToObject(st6, "additional_approx_intervals");
    for (size_t i = 0; i < add_cnt; i++) {
        cJSON *o = cJSON_CreateObject();
        cJSON_AddNumberToObject(o, "start", (double)add_approx[i].start);
        cJSON_AddNumberToObject(o, "end", (double)add_approx[i].end);
        cJSON_AddNumberToObject(o, "length", (double)(add_approx[i].end - add_approx[i].start));
        cJSON_AddItemToArray(a_arr, o);
    }
    free(raw_ivs);
    free(approx_pos);
    free(merged_exact);
    free(add_approx);

    /* Stage 7: Similarity Calculation */
    size_t total_matched = exact_toks + add_toks;
    cJSON *st7 = cJSON_AddObjectToObject(root, "stage_7_similarity");
    cJSON_AddNumberToObject(st7, "eligible_query_tokens", (double)query_doc->eligible_token_count);
    cJSON_AddNumberToObject(st7, "unique_exact_matched_tokens", (double)exact_toks);
    cJSON_AddNumberToObject(st7, "unique_additional_approx_tokens", (double)add_toks);
    cJSON_AddNumberToObject(st7, "unique_total_matched_tokens", (double)total_matched);
    cJSON_AddNumberToObject(st7, "exact_similarity_percent", safe_percent(exact_toks, query_doc->eligible_token_count));
    cJSON_AddNumberToObject(st7, "additional_approx_similarity_percent", safe_percent(add_toks, query_doc->eligible_token_count));
    cJSON_AddNumberToObject(st7, "overall_similarity_percent", safe_percent(total_matched, query_doc->eligible_token_count));
    cJSON_AddStringToObject(st7, "formula", "unique_matched_eligible_query_tokens / total_eligible_query_tokens * 100");

    return root;
}
