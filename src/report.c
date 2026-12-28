#define _POSIX_C_SOURCE 200809L

#include "st_report.h"
#include "st_analytics.h"
#include "st_merge_sort.h"
#include "st_reference_extractor.h"

#include <ctype.h>

#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static const char *DISCLAIMER_TEXT =
    "Similarity scores measure lexical overlap against papers indexed in this local ScholarTrace "
    "repository. Textual similarity can include properly cited definitions, standard methodology "
    "phrasing, or quotations, and must NOT be interpreted as definitive evidence of plagiarism or "
    "proof that a matching reference is the original author of a passage.";

static const char *HIGHLIGHTING_NOTE =
    "Highlights are mapped onto extracted document text using tracked token character offsets and "
    "page numbers (not original PDF canvas coordinate overlays).";

static void format_utc_now(char *buf, size_t sz) {
    time_t now = time(NULL);
    struct tm tm_utc;
    gmtime_r(&now, &tm_utc);
    strftime(buf, sz, "%Y-%m-%dT%H:%M:%SZ", &tm_utc);
}

static void generate_report_id(char *buf, size_t sz) {
    static unsigned int seq = 0;
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    uint64_t r = ((uint64_t)ts.tv_sec << 20) ^ (uint64_t)ts.tv_nsec ^ ((uint64_t)getpid() << 10) ^ (++seq);
    snprintf(buf, sz, "rep_%012" PRIx64, r & UINT64_C(0xFFFFFFFFFFFF));
}

static int compare_size_t(const void *a, const void *b, void *ctx) {
    (void)ctx;
    size_t sa = *(const size_t *)a;
    size_t sb = *(const size_t *)b;
    if (sa < sb) return -1;
    if (sa > sb) return 1;
    return 0;
}

typedef struct {
    size_t passage_idx;
    StMatchType match_type;
    int source_rank;
    int color_index;
    const char *doc_id;
    char passage_id[24];
    size_t char_start;
    size_t char_end;
} StSegPassageMeta;

static int compare_covering_passages(const void *a, const void *b, void *ctx) {
    (void)ctx;
    const StSegPassageMeta *pa = *(const StSegPassageMeta *const *)a;
    const StSegPassageMeta *pb = *(const StSegPassageMeta *const *)b;
    if (pa->match_type < pb->match_type) return -1;
    if (pa->match_type > pb->match_type) return 1;
    if (pa->source_rank < pb->source_rank) return -1;
    if (pa->source_rank > pb->source_rank) return 1;
    return strcmp(pa->passage_id, pb->passage_id);
}

static cJSON *build_highlight_segments_json(
    const char *full_text,
    size_t text_len,
    const StSegPassageMeta *pmeta,
    size_t pcount
) {
    cJSON *segs = cJSON_CreateArray();
    if (text_len == 0) return segs;

    if (pcount == 0) {
        cJSON *s = cJSON_CreateObject();
        cJSON_AddNumberToObject(s, "start", 0);
        cJSON_AddNumberToObject(s, "end", (double)text_len);
        cJSON_AddStringToObject(s, "text", full_text);
        cJSON_AddArrayToObject(s, "passage_ids");
        cJSON_AddNullToObject(s, "primary_passage_id");
        cJSON_AddNullToObject(s, "primary_match_type");
        cJSON_AddNullToObject(s, "primary_color_index");
        cJSON_AddNumberToObject(s, "source_count", 0);
        cJSON_AddItemToArray(segs, s);
        return segs;
    }

    size_t *pts = (size_t *)malloc((pcount * 2 + 2) * sizeof(size_t));
    if (!pts) return segs;
    size_t pt_cnt = 0;
    pts[pt_cnt++] = 0;
    pts[pt_cnt++] = text_len;
    for (size_t i = 0; i < pcount; i++) {
        size_t cs = pmeta[i].char_start < text_len ? pmeta[i].char_start : text_len;
        size_t ce = pmeta[i].char_end < text_len ? pmeta[i].char_end : text_len;
        if (ce > cs) {
            pts[pt_cnt++] = cs;
            pts[pt_cnt++] = ce;
        }
    }
    st_merge_sort(pts, pt_cnt, sizeof(size_t), compare_size_t, NULL);

    /* Deduplicate sorted boundary points */
    size_t unique_pts = 0;
    for (size_t i = 0; i < pt_cnt; i++) {
        if (i == 0 || pts[i] != pts[i - 1]) {
            pts[unique_pts++] = pts[i];
        }
    }

    const StSegPassageMeta **covering = (const StSegPassageMeta **)malloc(pcount * sizeof(const StSegPassageMeta *));
    for (size_t i = 0; i + 1 < unique_pts; i++) {
        size_t seg_s = pts[i];
        size_t seg_e = pts[i + 1];
        if (seg_e <= seg_s) continue;

        size_t cov_cnt = 0;
        for (size_t p = 0; p < pcount; p++) {
            if (pmeta[p].char_start <= seg_s && seg_e <= pmeta[p].char_end) {
                covering[cov_cnt++] = &pmeta[p];
            }
        }
        if (cov_cnt > 1) {
            st_merge_sort(covering, cov_cnt, sizeof(const StSegPassageMeta *), compare_covering_passages, NULL);
        }

        /* Count distinct covering source doc_ids */
        size_t distinct_srcs = 0;
        for (size_t c = 0; c < cov_cnt; c++) {
            bool seen = false;
            for (size_t prev = 0; prev < c; prev++) {
                if (strcmp(covering[c]->doc_id, covering[prev]->doc_id) == 0) {
                    seen = true;
                    break;
                }
            }
            if (!seen) distinct_srcs++;
        }

        char *slice = st_strndup(full_text + seg_s, seg_e - seg_s);
        cJSON *seg = cJSON_CreateObject();
        cJSON_AddNumberToObject(seg, "start", (double)seg_s);
        cJSON_AddNumberToObject(seg, "end", (double)seg_e);
        cJSON_AddStringToObject(seg, "text", slice ? slice : "");
        free(slice);

        cJSON *pids = cJSON_AddArrayToObject(seg, "passage_ids");
        for (size_t c = 0; c < cov_cnt; c++) {
            cJSON_AddItemToArray(pids, cJSON_CreateString(covering[c]->passage_id));
        }

        if (cov_cnt > 0) {
            cJSON_AddStringToObject(seg, "primary_passage_id", covering[0]->passage_id);
            cJSON_AddStringToObject(seg, "primary_match_type",
                                    covering[0]->match_type == ST_MATCH_EXACT ? "exact" : "potential_modified");
            cJSON_AddNumberToObject(seg, "primary_color_index", covering[0]->color_index);
        } else {
            cJSON_AddNullToObject(seg, "primary_passage_id");
            cJSON_AddNullToObject(seg, "primary_match_type");
            cJSON_AddNullToObject(seg, "primary_color_index");
        }
        cJSON_AddNumberToObject(seg, "source_count", (double)distinct_srcs);
        cJSON_AddItemToArray(segs, seg);
    }

    free(covering);
    free(pts);
    return segs;
}

static cJSON *intervals_to_json(const StInterval *ivs, size_t count) {
    cJSON *arr = cJSON_CreateArray();
    for (size_t i = 0; i < count; i++) {
        cJSON *o = cJSON_CreateObject();
        cJSON_AddNumberToObject(o, "start", (double)ivs[i].start);
        cJSON_AddNumberToObject(o, "end", (double)ivs[i].end);
        cJSON_AddNumberToObject(o, "length", (double)(ivs[i].end - ivs[i].start));
        cJSON_AddItemToArray(arr, o);
    }
    return arr;
}

static int find_ref_num_for_doc(const cJSON *references_coverage_json, const char *doc_id) {
    if (!references_coverage_json || !doc_id || !*doc_id) return 0;
    const cJSON *items = cJSON_GetObjectItemCaseSensitive(references_coverage_json, "references");
    if (!cJSON_IsArray(items)) return 0;
    int n = cJSON_GetArraySize(items);
    for (int i = 0; i < n; i++) {
        const cJSON *it = cJSON_GetArrayItem(items, i);
        const cJSON *pid = cJSON_GetObjectItemCaseSensitive(it, "local_paper_id");
        if (cJSON_IsString(pid) && pid->valuestring && strcmp(pid->valuestring, doc_id) == 0) {
            const cJSON *rnum = cJSON_GetObjectItemCaseSensitive(it, "ref_number");
            if (cJSON_IsNumber(rnum)) return rnum->valueint;
        }
    }
    return 0;
}

static void extract_surname_from_authors_json(const cJSON *authors_arr, char *out_buf, size_t out_sz) {
    if (!out_buf || out_sz == 0) return;
    out_buf[0] = '\0';
    if (!cJSON_IsArray(authors_arr) || cJSON_GetArraySize(authors_arr) == 0) return;
    const cJSON *first = cJSON_GetArrayItem(authors_arr, 0);
    if (!cJSON_IsString(first) || !first->valuestring) return;
    const char *s = first->valuestring;
    /* Last whitespace-separated alpha token is typically surname */
    const char *best_s = NULL;
    size_t best_l = 0;
    const char *p = s;
    while (*p) {
        while (*p && !isalpha((unsigned char)*p)) p++;
        if (!*p) break;
        const char *ws = p;
        while (*p && (isalpha((unsigned char)*p) || *p == '-' || (unsigned char)*p >= 0x80)) p++;
        if ((size_t)(p - ws) >= 2) {
            best_s = ws;
            best_l = (size_t)(p - ws);
        }
    }
    if (best_s && best_l > 0) {
        if (best_l >= out_sz) best_l = out_sz - 1;
        memcpy(out_buf, best_s, best_l);
        out_buf[best_l] = '\0';
    }
}

static double round2_pct(size_t num, size_t den) {
    if (den == 0) return 0.0;
    double raw = ((double)num / (double)den) * 100.0;
    if (raw < 0.0) raw = 0.0;
    if (raw > 100.0) raw = 100.0;
    return floor(raw * 100.0 + 0.5) / 100.0;
}

/* Compute 4-way mutually exclusive percentages (exact, modified, semantic_only, unmatched) summing to 100.00% */
static void compute_4way_distribution(
    size_t exact_t, size_t mod_t, size_t sem_t, size_t unm_t,
    double *out_exact, double *out_mod, double *out_sem, double *out_unm
) {
    size_t total = exact_t + mod_t + sem_t + unm_t;
    if (total == 0) {
        *out_exact = *out_mod = *out_sem = *out_unm = 0.0;
        return;
    }
    size_t counts[4] = { exact_t, mod_t, sem_t, unm_t };
    long bp[4];
    double rem[4];
    long sum_bp = 0;
    for (int i = 0; i < 4; i++) {
        double exact_bp = ((double)counts[i] * 10000.0) / (double)total;
        bp[i] = (long)floor(exact_bp);
        rem[i] = exact_bp - (double)bp[i];
        sum_bp += bp[i];
    }
    long diff = 10000L - sum_bp;
    while (diff > 0) {
        int best = 0;
        for (int i = 1; i < 4; i++) {
            if (rem[i] > rem[best]) best = i;
        }
        bp[best]++;
        rem[best] = -1.0;
        diff--;
    }
    *out_exact = (double)bp[0] / 100.0;
    *out_mod = (double)bp[1] / 100.0;
    *out_sem = (double)bp[2] / 100.0;
    *out_unm = (double)bp[3] / 100.0;
}

static size_t find_tok_for_char_report(const StTokenizedDoc *doc, size_t char_off, bool is_end) {
    if (!doc || doc->token_count == 0) return 0;
    size_t lo = 0, hi = doc->token_count;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (is_end) {
            if (doc->tokens[mid].char_start < char_off) lo = mid + 1;
            else hi = mid;
        } else {
            if (doc->tokens[mid].char_end <= char_off) lo = mid + 1;
            else hi = mid;
        }
    }
    return lo;
}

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
) {
    if (!repo || !query_doc || !analysis) return NULL;

    char report_id[64];
    char created_at[40];
    generate_report_id(report_id, sizeof(report_id));
    format_utc_now(created_at, sizeof(created_at));

    const char *mode = (analysis_mode && *analysis_mode) ? analysis_mode : "unified";

    cJSON *root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "report_id", report_id);
    cJSON_AddStringToObject(root, "created_at", created_at);
    cJSON_AddStringToObject(root, "submission_title", submission_title ? submission_title : "Academic Submission");
    cJSON_AddStringToObject(root, "submission_format", submission_format ? submission_format : "text");
    cJSON_AddStringToObject(root, "analysis_mode", mode);
    cJSON_AddNumberToObject(root, "page_count", (double)query_doc->page_count);
    cJSON_AddStringToObject(root, "disclaimer", DISCLAIMER_TEXT);
    cJSON_AddStringToObject(root, "highlighting_note", HIGHLIGHTING_NOTE);

    size_t exact_p_cnt = 0, mod_p_cnt = 0;
    for (size_t i = 0; i < analysis->all_passage_count; i++) {
        if (analysis->all_passages[i].match_type == ST_MATCH_EXACT) exact_p_cnt++;
        else mod_p_cnt++;
    }

    char denom_note[160];
    snprintf(denom_note, sizeof(denom_note),
             "Denominator is %zu eligible normalized words (out of %zu total tokens).",
             analysis->eligible_query_tokens, analysis->total_query_tokens);

    cJSON *summary = cJSON_AddObjectToObject(root, "summary");
    cJSON_AddNumberToObject(summary, "overall_similarity_percent", analysis->overall_similarity_percent);
    cJSON_AddNumberToObject(summary, "exact_similarity_percent", analysis->exact_similarity_percent);
    cJSON_AddNumberToObject(summary, "additional_approx_similarity_percent", analysis->additional_approx_similarity_percent);
    cJSON_AddNumberToObject(summary, "matching_sources_count", (double)analysis->ranked_source_count);
    cJSON_AddNumberToObject(summary, "exact_passage_count", (double)exact_p_cnt);
    cJSON_AddNumberToObject(summary, "modified_passage_count", (double)mod_p_cnt);
    cJSON_AddNumberToObject(summary, "total_query_tokens", (double)analysis->total_query_tokens);
    cJSON_AddNumberToObject(summary, "eligible_query_tokens", (double)analysis->eligible_query_tokens);
    cJSON_AddNumberToObject(summary, "excluded_bibliography_tokens", (double)analysis->excluded_bib_tokens);
    cJSON_AddNumberToObject(summary, "excluded_quote_tokens", (double)analysis->excluded_quote_tokens);
    cJSON_AddNumberToObject(summary, "unique_exact_matched_tokens", (double)analysis->unique_exact_matched_tokens);
    cJSON_AddNumberToObject(summary, "unique_additional_approx_tokens", (double)analysis->unique_additional_approx_tokens);
    cJSON_AddNumberToObject(summary, "unique_total_matched_tokens", (double)analysis->unique_total_matched_tokens);
    cJSON_AddStringToObject(summary, "formula", "unique_matched_eligible_query_tokens / total_eligible_query_tokens * 100");
    cJSON_AddStringToObject(summary, "denominator_note", denom_note);

    cJSON *excl = cJSON_AddObjectToObject(root, "exclusions");
    cJSON_AddBoolToObject(excl, "exclude_bibliography", analysis->config.exclude_bibliography);
    cJSON_AddBoolToObject(excl, "exclude_quotes", analysis->config.exclude_quotes);
    cJSON_AddBoolToObject(excl, "exclude_insignificant_matches", analysis->config.exclude_insignificant_matches);
    cJSON_AddNumberToObject(excl, "excluded_bibliography_tokens", (double)analysis->excluded_bib_tokens);
    cJSON_AddNumberToObject(excl, "excluded_quote_tokens", (double)analysis->excluded_quote_tokens);

    cJSON *metrics = cJSON_AddObjectToObject(root, "algorithm_metrics");
    cJSON_AddNumberToObject(metrics, "k", analysis->config.k);
    cJSON_AddNumberToObject(metrics, "w", analysis->config.w);
    cJSON_AddNumberToObject(metrics, "min_passage_length", analysis->config.min_passage_length);
    cJSON_AddNumberToObject(metrics, "min_modified_passage_length", analysis->config.min_modified_passage_length);
    cJSON_AddNumberToObject(metrics, "min_lcs_ratio", analysis->config.min_lcs_ratio);
    cJSON_AddNumberToObject(metrics, "min_distinct_meaningful_words", analysis->config.min_distinct_meaningful_words);
    cJSON_AddBoolToObject(metrics, "exclude_insignificant_matches", analysis->config.exclude_insignificant_matches);
    cJSON_AddBoolToObject(metrics, "enable_lcs", analysis->config.enable_lcs);
    cJSON_AddNumberToObject(metrics, "query_fingerprint_count", (double)analysis->query_fingerprint_count);
    cJSON_AddNumberToObject(metrics, "candidate_doc_count", (double)analysis->candidate_doc_count);
    cJSON_AddNumberToObject(metrics, "total_indexed_docs", (double)analysis->total_indexed_docs);
    cJSON_AddNumberToObject(metrics, "filtered_noisy_fingerprints", (double)analysis->filtered_noisy_fingerprints);
    cJSON_AddNumberToObject(metrics, "total_rejected_collisions", (double)analysis->total_rejected_collisions);
    cJSON_AddNumberToObject(metrics, "execution_time_ms", analysis->execution_time_ms);
    cJSON_AddItemToObject(metrics, "merged_exact_intervals",
                          intervals_to_json(analysis->merged_exact_intervals, analysis->merged_exact_count));
    cJSON_AddItemToObject(metrics, "additional_approx_intervals",
                          intervals_to_json(analysis->additional_approx_intervals, analysis->additional_approx_count));

    /* Ranked sources */
    cJSON *ranked_arr = cJSON_AddArrayToObject(root, "ranked_sources");
    for (size_t i = 0; i < analysis->ranked_source_count; i++) {
        const StSourceSimilarity *src = &analysis->ranked_sources[i];
        const StPaperRecord *meta = st_repo_find_paper(repo, src->doc_id);
        int ref_num = find_ref_num_for_doc(references_coverage_json, src->doc_id);
        cJSON *so = cJSON_CreateObject();
        cJSON_AddNumberToObject(so, "rank", (double)(i + 1));
        cJSON_AddNumberToObject(so, "color_index", (double)(i % 8));
        cJSON_AddStringToObject(so, "doc_id", src->doc_id);
        cJSON_AddStringToObject(so, "title", meta ? meta->title : src->doc_id);
        cJSON *authors = meta && meta->authors_json ? cJSON_Parse(meta->authors_json) : cJSON_CreateArray();
        cJSON_AddItemToObject(so, "authors", authors ? authors : cJSON_CreateArray());
        if (meta && meta->has_year) cJSON_AddNumberToObject(so, "year", meta->year);
        else cJSON_AddNullToObject(so, "year");
        if (meta && meta->doi) cJSON_AddStringToObject(so, "doi", meta->doi);
        else cJSON_AddNullToObject(so, "doi");
        if (meta && meta->source_url) cJSON_AddStringToObject(so, "source_url", meta->source_url);
        else cJSON_AddNullToObject(so, "source_url");
        if (meta && meta->license_info) cJSON_AddStringToObject(so, "license", meta->license_info);
        else cJSON_AddNullToObject(so, "license");
        cJSON_AddStringToObject(so, "source_type", meta && meta->source_type ? meta->source_type : "uploaded_reference");
        cJSON_AddBoolToObject(so, "is_cited_reference", ref_num > 0);
        if (ref_num > 0) cJSON_AddNumberToObject(so, "cited_ref_number", ref_num);
        else cJSON_AddNullToObject(so, "cited_ref_number");
        cJSON_AddNumberToObject(so, "exact_matched_tokens", (double)src->exact_matched_tokens);
        cJSON_AddNumberToObject(so, "additional_approx_tokens", (double)src->additional_approx_tokens);
        cJSON_AddNumberToObject(so, "total_matched_tokens", (double)src->total_matched_tokens);
        cJSON_AddNumberToObject(so, "exact_similarity_percent", src->exact_similarity_percent);
        cJSON_AddNumberToObject(so, "additional_approx_percent", src->additional_approx_percent);
        cJSON_AddNumberToObject(so, "total_similarity_percent", src->total_similarity_percent);
        cJSON_AddNumberToObject(so, "exact_passage_count", (double)src->exact_passage_count);
        cJSON_AddNumberToObject(so, "modified_passage_count", (double)src->modified_passage_count);
        cJSON_AddNumberToObject(so, "rejected_collisions", (double)src->rejected_collisions);
        cJSON_AddItemToArray(ranked_arr, so);
    }

    /* Enriched passages + citation classification + segment metadata */
    StSegPassageMeta *pmeta = NULL;
    if (analysis->all_passage_count > 0) {
        pmeta = (StSegPassageMeta *)calloc(analysis->all_passage_count, sizeof(StSegPassageMeta));
    }

    size_t cited_p_cnt = 0, uncited_p_cnt = 0;
    cJSON *passages_arr = cJSON_AddArrayToObject(root, "passages");
    for (size_t i = 0; i < analysis->all_passage_count; i++) {
        const StMatchedPassage *p = &analysis->all_passages[i];
        const StPaperRecord *meta = st_repo_find_paper(repo, p->doc_id);
        int ref_num = find_ref_num_for_doc(references_coverage_json, p->doc_id);

        int rank = 999;
        int color_idx = 0;
        for (size_t r = 0; r < analysis->ranked_source_count; r++) {
            if (strcmp(analysis->ranked_sources[r].doc_id, p->doc_id) == 0) {
                rank = (int)(r + 1);
                color_idx = (int)(r % 8);
                break;
            }
        }

        char pid[24];
        snprintf(pid, sizeof(pid), "m_%zu", i + 1);
        if (pmeta) {
            pmeta[i].passage_idx = i;
            pmeta[i].match_type = p->match_type;
            pmeta[i].source_rank = rank;
            pmeta[i].color_index = color_idx;
            pmeta[i].doc_id = p->doc_id;
            snprintf(pmeta[i].passage_id, sizeof(pmeta[i].passage_id), "%s", pid);
            pmeta[i].char_start = p->query_char_start;
            pmeta[i].char_end = p->query_char_end;
        }

        double contrib_pct = (analysis->eligible_query_tokens > 0)
                                 ? (floor(((double)p->matched_token_count / (double)analysis->eligible_query_tokens) * 10000.0 + 0.5) / 100.0)
                                 : 0.0;

        cJSON *authors = meta && meta->authors_json ? cJSON_Parse(meta->authors_json) : cJSON_CreateArray();
        if (!authors) authors = cJSON_CreateArray();
        char surname[96] = {0};
        extract_surname_from_authors_json(authors, surname, sizeof(surname));
        char cite_marker[64] = {0};
        bool is_cited = st_detect_passage_citation(
            query_doc->full_text, query_doc->full_text_len,
            p->query_char_start, p->query_char_end,
            ref_num, surname, (meta && meta->has_year) ? meta->year : 0,
            cite_marker, sizeof(cite_marker)
        );
        if (is_cited) cited_p_cnt++;
        else uncited_p_cnt++;

        cJSON *po = cJSON_CreateObject();
        cJSON_AddStringToObject(po, "passage_id", pid);
        cJSON_AddStringToObject(po, "doc_id", p->doc_id);
        cJSON_AddStringToObject(po, "match_type", p->match_type == ST_MATCH_EXACT ? "exact" : "potential_modified");
        cJSON_AddStringToObject(po, "citation_status", is_cited ? "cited" : "uncited");
        if (is_cited && cite_marker[0]) cJSON_AddStringToObject(po, "citation_marker", cite_marker);
        else cJSON_AddNullToObject(po, "citation_marker");
        cJSON_AddNumberToObject(po, "source_rank", rank);
        cJSON_AddNumberToObject(po, "color_index", color_idx);
        cJSON_AddStringToObject(po, "paper_title", meta ? meta->title : p->doc_id);
        cJSON_AddItemToObject(po, "authors", authors);
        if (meta && meta->has_year) cJSON_AddNumberToObject(po, "year", meta->year);
        else cJSON_AddNullToObject(po, "year");
        if (meta && meta->doi) cJSON_AddStringToObject(po, "doi", meta->doi);
        else cJSON_AddNullToObject(po, "doi");
        if (meta && meta->source_url) cJSON_AddStringToObject(po, "source_url", meta->source_url);
        else cJSON_AddNullToObject(po, "source_url");
        cJSON_AddStringToObject(po, "source_type", meta && meta->source_type ? meta->source_type : "uploaded_reference");
        cJSON_AddNumberToObject(po, "query_start_token", (double)p->query_start_token);
        cJSON_AddNumberToObject(po, "query_end_token", (double)p->query_end_token);
        cJSON_AddNumberToObject(po, "source_start_token", (double)p->source_start_token);
        cJSON_AddNumberToObject(po, "source_end_token", (double)p->source_end_token);
        cJSON_AddNumberToObject(po, "query_char_start", (double)p->query_char_start);
        cJSON_AddNumberToObject(po, "query_char_end", (double)p->query_char_end);
        cJSON_AddNumberToObject(po, "source_char_start", (double)p->source_char_start);
        cJSON_AddNumberToObject(po, "source_char_end", (double)p->source_char_end);
        cJSON_AddNumberToObject(po, "query_page_start", p->query_page_start);
        cJSON_AddNumberToObject(po, "query_page_end", p->query_page_end);
        cJSON_AddNumberToObject(po, "source_page_start", p->source_page_start);
        cJSON_AddNumberToObject(po, "source_page_end", p->source_page_end);
        cJSON_AddNumberToObject(po, "matched_token_count", (double)p->matched_token_count);
        cJSON_AddNumberToObject(po, "similarity_contribution_percent", contrib_pct);
        cJSON_AddNumberToObject(po, "alignment_ratio", floor(p->alignment_ratio * 10000.0 + 0.5) / 10000.0);
        cJSON_AddStringToObject(po, "query_excerpt", p->query_excerpt ? p->query_excerpt : "");
        cJSON_AddStringToObject(po, "source_excerpt", p->source_excerpt ? p->source_excerpt : "");
        cJSON_AddItemToArray(passages_arr, po);
    }

    cJSON_AddNumberToObject(summary, "cited_passage_count", (double)cited_p_cnt);
    cJSON_AddNumberToObject(summary, "uncited_passage_count", (double)uncited_p_cnt);

    /* Separate semantic review & passages (enriched with citation status) + union token coverage */
    unsigned char *tok_cat = (query_doc->token_count > 0) ? (unsigned char *)calloc(query_doc->token_count, 1) : NULL;
    if (tok_cat) {
        for (size_t i = 0; i < analysis->merged_exact_count; i++) {
            size_t s = analysis->merged_exact_intervals[i].start;
            size_t e = analysis->merged_exact_intervals[i].end;
            if (e > query_doc->token_count) e = query_doc->token_count;
            for (size_t t = s; t < e; t++) {
                if (query_doc->tokens[t].eligible) tok_cat[t] = 1;
            }
        }
        for (size_t i = 0; i < analysis->additional_approx_count; i++) {
            size_t s = analysis->additional_approx_intervals[i].start;
            size_t e = analysis->additional_approx_intervals[i].end;
            if (e > query_doc->token_count) e = query_doc->token_count;
            for (size_t t = s; t < e; t++) {
                if (query_doc->tokens[t].eligible && tok_cat[t] == 0) tok_cat[t] = 2;
            }
        }
    }

    size_t unique_sem_only_tokens = 0;
    size_t sem_passage_cnt = 0;
    size_t distinct_sem_only_sources = 0;
    char **seen_all_docs = NULL;
    size_t seen_all_cnt = 0;
    for (size_t i = 0; i < analysis->ranked_source_count; i++) {
        char **g = (char **)realloc(seen_all_docs, (seen_all_cnt + 1) * sizeof(char *));
        if (g) { seen_all_docs = g; seen_all_docs[seen_all_cnt++] = analysis->ranked_sources[i].doc_id; }
    }

    cJSON *sem_matches_copy = cJSON_CreateArray();
    if (cJSON_IsArray(semantic_matches_json)) {
        int smn = cJSON_GetArraySize(semantic_matches_json);
        for (int i = 0; i < smn; i++) {
            cJSON *item = cJSON_Duplicate(cJSON_GetArrayItem(semantic_matches_json, i), true);
            if (!item) continue;
            const cJSON *jdoc = cJSON_GetObjectItemCaseSensitive(item, "doc_id");
            const cJSON *jcs = cJSON_GetObjectItemCaseSensitive(item, "query_char_start");
            const cJSON *jce = cJSON_GetObjectItemCaseSensitive(item, "query_char_end");
            const cJSON *jauths = cJSON_GetObjectItemCaseSensitive(item, "authors");
            const cJSON *jyr = cJSON_GetObjectItemCaseSensitive(item, "year");
            int rnum = cJSON_IsString(jdoc) ? find_ref_num_for_doc(references_coverage_json, jdoc->valuestring) : 0;
            char sname[96] = {0};
            extract_surname_from_authors_json(jauths, sname, sizeof(sname));
            char cmarker[64] = {0};
            size_t cs_off = cJSON_IsNumber(jcs) ? (size_t)jcs->valuedouble : 0;
            size_t ce_off = cJSON_IsNumber(jce) ? (size_t)jce->valuedouble : 0;
            bool cited = st_detect_passage_citation(
                query_doc->full_text, query_doc->full_text_len,
                cs_off, ce_off,
                rnum, sname, cJSON_IsNumber(jyr) ? jyr->valueint : 0,
                cmarker, sizeof(cmarker)
            );
            cJSON_AddStringToObject(item, "citation_status", cited ? "cited" : "uncited");
            if (cited && cmarker[0]) cJSON_AddStringToObject(item, "citation_marker", cmarker);
            else cJSON_AddNullToObject(item, "citation_marker");

            /* Union-deduplicated semantic-only eligible token coverage (zero double counting) */
            size_t sem_only_here = 0;
            if (tok_cat && ce_off > cs_off) {
                size_t ts = find_tok_for_char_report(query_doc, cs_off, false);
                size_t te = find_tok_for_char_report(query_doc, ce_off, true);
                if (te > query_doc->token_count) te = query_doc->token_count;
                for (size_t t = ts; t < te; t++) {
                    if (query_doc->tokens[t].eligible && tok_cat[t] == 0) {
                        tok_cat[t] = 3;
                        unique_sem_only_tokens++;
                        sem_only_here++;
                    }
                }
            }
            cJSON_AddNumberToObject(item, "semantic_only_token_count", (double)sem_only_here);

            if (cJSON_IsString(jdoc) && jdoc->valuestring) {
                bool seen = false;
                for (size_t k = 0; k < seen_all_cnt; k++) {
                    if (strcmp(seen_all_docs[k], jdoc->valuestring) == 0) { seen = true; break; }
                }
                if (!seen) {
                    char **g = (char **)realloc(seen_all_docs, (seen_all_cnt + 1) * sizeof(char *));
                    if (g) { seen_all_docs = g; seen_all_docs[seen_all_cnt++] = jdoc->valuestring; }
                    distinct_sem_only_sources++;
                }
            }
            sem_passage_cnt++;
            cJSON_AddItemToArray(sem_matches_copy, item);
        }
    }
    free(tok_cat);
    free(seen_all_docs);
    cJSON_AddItemToObject(root, "semantic_matches", sem_matches_copy);

    /* Compute Overall Content Similarity (Exact U Modified U Qualifying Semantic-Only, zero double counting) */
    size_t elig_toks = analysis->eligible_query_tokens;
    size_t unique_exact_toks = analysis->unique_exact_matched_tokens;
    size_t unique_mod_toks = analysis->unique_additional_approx_tokens;
    size_t unique_lex_toks = unique_exact_toks + unique_mod_toks;
    if (unique_lex_toks + unique_sem_only_tokens > elig_toks) {
        unique_sem_only_tokens = (elig_toks > unique_lex_toks) ? (elig_toks - unique_lex_toks) : 0;
    }
    size_t unique_overall_toks = unique_lex_toks + unique_sem_only_tokens;
    size_t unmatched_toks = (elig_toks > unique_overall_toks) ? (elig_toks - unique_overall_toks) : 0;

    double dist_exact_pct = 0.0, dist_mod_pct = 0.0, dist_sem_pct = 0.0, dist_unm_pct = 0.0;
    compute_4way_distribution(unique_exact_toks, unique_mod_toks, unique_sem_only_tokens, unmatched_toks,
                              &dist_exact_pct, &dist_mod_pct, &dist_sem_pct, &dist_unm_pct);

    double textual_sim_pct = analysis->overall_similarity_percent;
    double sem_only_pct = round2_pct(unique_sem_only_tokens, elig_toks);
    double overall_content_pct = round2_pct(unique_overall_toks, elig_toks);
    size_t total_distinct_sources = analysis->ranked_source_count + distinct_sem_only_sources;

    /* Update summary with unified Overall Content Similarity while retaining exact/modified/textual/semantic-only separately */
    cJSON_ReplaceItemInObjectCaseSensitive(summary, "overall_similarity_percent", cJSON_CreateNumber(overall_content_pct));
    cJSON_AddNumberToObject(summary, "overall_content_similarity_percent", overall_content_pct);
    cJSON_AddNumberToObject(summary, "textual_similarity_percent", textual_sim_pct);
    cJSON_AddNumberToObject(summary, "semantic_only_similarity_percent", sem_only_pct);
    cJSON_AddNumberToObject(summary, "unmatched_content_percent", dist_unm_pct);
    cJSON_AddNumberToObject(summary, "unique_lexical_matched_tokens", (double)unique_lex_toks);
    cJSON_AddNumberToObject(summary, "unique_semantic_only_tokens", (double)unique_sem_only_tokens);
    cJSON_AddNumberToObject(summary, "unmatched_tokens", (double)unmatched_toks);
    cJSON_ReplaceItemInObjectCaseSensitive(summary, "unique_total_matched_tokens", cJSON_CreateNumber((double)unique_overall_toks));
    cJSON_AddNumberToObject(summary, "total_matching_sources_count", (double)total_distinct_sources);
    cJSON_ReplaceItemInObjectCaseSensitive(
        summary, "formula",
        cJSON_CreateString("unique_matched_eligible_tokens(exact U modified U qualifying_semantic_only) / total_eligible_query_tokens * 100")
    );

    if (cJSON_IsObject(semantic_review_json)) {
        cJSON *sr_copy = cJSON_Duplicate(semantic_review_json, true);
        cJSON_ReplaceItemInObjectCaseSensitive(sr_copy, "semantic_similarity_percent", cJSON_CreateNumber(sem_only_pct));
        cJSON_AddNumberToObject(sr_copy, "unique_semantic_only_tokens", (double)unique_sem_only_tokens);
        cJSON_AddItemToObject(root, "semantic_review", sr_copy);
        cJSON_AddNumberToObject(summary, "semantic_relatedness_percent", sem_only_pct);
        cJSON_AddNumberToObject(summary, "semantic_passage_count", (double)sem_passage_cnt);
    } else {
        cJSON *sr = cJSON_AddObjectToObject(root, "semantic_review");
        cJSON_AddStringToObject(sr, "embedding_backend", "not_run");
        cJSON_AddBoolToObject(sr, "dense_embeddings_active", false);
        cJSON_AddNumberToObject(sr, "reviewed_passages_count", 0);
        cJSON_AddNumberToObject(sr, "semantic_match_count", 0);
        cJSON_AddNumberToObject(sr, "paraphrase_candidate_count", 0);
        cJSON_AddNumberToObject(sr, "semantic_related_count", 0);
        cJSON_AddNumberToObject(sr, "semantic_similarity_percent", 0.0);
        cJSON_AddNumberToObject(sr, "unique_semantic_only_tokens", 0);
        cJSON_AddNumberToObject(sr, "max_cosine_similarity", 0.0);
        cJSON_AddNumberToObject(sr, "avg_cosine_similarity", 0.0);
        cJSON_AddArrayToObject(sr, "semantic_sources");
        cJSON_AddStringToObject(
            sr, "review_note",
            "Semantic relatedness is reported alongside verified textual overlap for human academic review."
        );
        cJSON_AddNumberToObject(summary, "semantic_relatedness_percent", 0.0);
        cJSON_AddNumberToObject(summary, "semantic_passage_count", 0.0);
    }

    /* Reference retrieval coverage */
    if (cJSON_IsObject(references_coverage_json)) {
        cJSON_AddItemToObject(root, "references_coverage", cJSON_Duplicate(references_coverage_json, true));
    } else {
        cJSON *rc = cJSON_AddObjectToObject(root, "references_coverage");
        cJSON_AddNumberToObject(rc, "total_references", 0);
        cJSON_AddNumberToObject(rc, "indexed_local_count", 0);
        cJSON_AddNumberToObject(rc, "retrieved_full_text_count", 0);
        cJSON_AddNumberToObject(rc, "accessible_total_count", 0);
        cJSON_AddNumberToObject(rc, "metadata_only_paywalled_count", 0);
        cJSON_AddNumberToObject(rc, "retrieval_failed_count", 0);
        cJSON_AddNumberToObject(rc, "unresolved_count", 0);
        cJSON_AddNumberToObject(rc, "coverage_percent", 0.0);
        cJSON_AddArrayToObject(rc, "references");
    }

    cJSON_AddStringToObject(root, "submitted_text", query_doc->full_text ? query_doc->full_text : "");
    cJSON *ps_arr = cJSON_AddArrayToObject(root, "page_spans");
    for (size_t i = 0; i < query_doc->page_count; i++) {
        cJSON *o = cJSON_CreateObject();
        cJSON_AddNumberToObject(o, "page", query_doc->page_spans[i].page_number);
        cJSON_AddNumberToObject(o, "char_start", (double)query_doc->page_spans[i].char_start);
        cJSON_AddNumberToObject(o, "char_end", (double)query_doc->page_spans[i].char_end);
        cJSON_AddItemToArray(ps_arr, o);
    }

    cJSON_AddItemToObject(
        root,
        "highlight_segments",
        build_highlight_segments_json(query_doc->full_text, query_doc->full_text_len, pmeta, analysis->all_passage_count)
    );
    free(pmeta);

    /* Attach real report & document content analytics (4-way mutually exclusive distribution) */
    cJSON *analytics_json = st_build_report_analytics_json(query_doc, analysis, ranked_arr, passages_arr);
    if (analytics_json) {
        cJSON *dist_obj = cJSON_GetObjectItemCaseSensitive(analytics_json, "similarity_distribution");
        if (cJSON_IsObject(dist_obj)) {
            cJSON_ReplaceItemInObjectCaseSensitive(dist_obj, "exact_tokens", cJSON_CreateNumber((double)unique_exact_toks));
            cJSON_ReplaceItemInObjectCaseSensitive(dist_obj, "modified_tokens", cJSON_CreateNumber((double)unique_mod_toks));
            cJSON_AddNumberToObject(dist_obj, "semantic_only_tokens", (double)unique_sem_only_tokens);
            cJSON_ReplaceItemInObjectCaseSensitive(dist_obj, "unmatched_tokens", cJSON_CreateNumber((double)unmatched_toks));
            cJSON_ReplaceItemInObjectCaseSensitive(dist_obj, "exact_percent", cJSON_CreateNumber(dist_exact_pct));
            cJSON_ReplaceItemInObjectCaseSensitive(dist_obj, "modified_percent", cJSON_CreateNumber(dist_mod_pct));
            cJSON_AddNumberToObject(dist_obj, "semantic_only_percent", dist_sem_pct);
            cJSON_ReplaceItemInObjectCaseSensitive(dist_obj, "unmatched_percent", cJSON_CreateNumber(dist_unm_pct));
            cJSON_ReplaceItemInObjectCaseSensitive(
                dist_obj, "total_percent",
                cJSON_CreateNumber(floor((dist_exact_pct + dist_mod_pct + dist_sem_pct + dist_unm_pct) * 100.0 + 0.5) / 100.0)
            );
            cJSON_ReplaceItemInObjectCaseSensitive(
                dist_obj, "unmatched_note",
                cJSON_CreateString(
                    "Unmatched content showed no qualifying exact, modified, or semantic match against compared papers; it does not prove originality."
                )
            );
        }
        /* Add exact/modified/semantic-only + cited-vs-uncited breakdown for dashboard chart */
        cJSON *mtd = cJSON_AddObjectToObject(analytics_json, "match_type_distribution");
        cJSON_AddNumberToObject(mtd, "exact_passages", (double)exact_p_cnt);
        cJSON_AddNumberToObject(mtd, "modified_passages", (double)mod_p_cnt);
        cJSON_AddNumberToObject(mtd, "semantic_passages", (double)sem_passage_cnt);
        cJSON_AddNumberToObject(mtd, "cited_passages", (double)cited_p_cnt);
        cJSON_AddNumberToObject(mtd, "uncited_passages", (double)uncited_p_cnt);
        cJSON_AddNumberToObject(mtd, "exact_words", (double)unique_exact_toks);
        cJSON_AddNumberToObject(mtd, "modified_words", (double)unique_mod_toks);
        cJSON_AddNumberToObject(mtd, "semantic_only_words", (double)unique_sem_only_tokens);
        cJSON_AddItemToObject(root, "analytics", analytics_json);
    }

    /* Attach coverage & transparency metadata */
    if (coverage_json) {
        cJSON_AddItemToObject(root, "coverage", cJSON_Duplicate(coverage_json, true));
    } else {
        cJSON *cov = cJSON_AddObjectToObject(root, "coverage");
        cJSON_AddStringToObject(cov, "analysis_mode", mode);
        cJSON_AddArrayToObject(cov, "providers_searched");
        cJSON_AddArrayToObject(cov, "queries_sent");
        cJSON_AddNumberToObject(cov, "candidates_discovered", 0);
        cJSON_AddNumberToObject(cov, "unique_candidates", 0);
        cJSON_AddNumberToObject(cov, "papers_retrieved", 0);
        cJSON_AddNumberToObject(cov, "papers_newly_indexed", 0);
        cJSON_AddNumberToObject(cov, "papers_already_indexed", (double)analysis->total_indexed_docs);
        cJSON_AddNumberToObject(cov, "papers_indexed", (double)analysis->total_indexed_docs);
        cJSON_AddNumberToObject(cov, "papers_compared", (double)analysis->total_indexed_docs);
        cJSON_AddNumberToObject(cov, "papers_inaccessible_or_failed", 0);
        cJSON_AddBoolToObject(cov, "provider_search_incomplete", false);
        cJSON_AddArrayToObject(cov, "provider_warnings");
        cJSON_AddStringToObject(
            cov, "transparency_note",
            "Similarity results apply strictly to full-text documents actually compared in the local "
            "repository plus legally retrieved open-access sources. Paywalled or unavailable references "
            "cannot be compared until legally obtained PDFs are uploaded to the repository."
        );
    }

    char *serialized = cJSON_PrintUnformatted(root);
    if (serialized) {
        st_repo_save_report(
            repo,
            report_id,
            submission_title,
            submission_format,
            overall_content_pct,
            analysis->exact_similarity_percent,
            analysis->additional_approx_similarity_percent,
            total_distinct_sources,
            created_at,
            serialized
        );
        free(serialized);
    }
    return root;
}

cJSON *st_create_and_save_report_ex(
    StRepository *repo,
    const char *submission_title,
    const char *submission_format,
    const StTokenizedDoc *query_doc,
    const StSimilarityResult *analysis,
    const char *analysis_mode,
    const cJSON *coverage_json
) {
    return st_create_and_save_report_v3(
        repo, submission_title, submission_format, query_doc, analysis,
        analysis_mode, coverage_json, NULL, NULL, NULL
    );
}

cJSON *st_create_and_save_report(
    StRepository *repo,
    const char *submission_title,
    const char *submission_format,
    const StTokenizedDoc *query_doc,
    const StSimilarityResult *analysis
) {
    return st_create_and_save_report_ex(
        repo, submission_title, submission_format, query_doc, analysis, "local", NULL
    );
}

static const char *jstr(const cJSON *obj, const char *key, const char *fallback) {
    const cJSON *it = cJSON_GetObjectItemCaseSensitive(obj, key);
    return (cJSON_IsString(it) && it->valuestring) ? it->valuestring : fallback;
}

static double jnum(const cJSON *obj, const char *key) {
    const cJSON *it = cJSON_GetObjectItemCaseSensitive(obj, key);
    return cJSON_IsNumber(it) ? it->valuedouble : 0.0;
}

void st_print_terminal_report(FILE *out, const cJSON *report) {
    if (!out || !report) return;
    const cJSON *sum = cJSON_GetObjectItemCaseSensitive(report, "summary");
    const cJSON *met = cJSON_GetObjectItemCaseSensitive(report, "algorithm_metrics");
    const cJSON *srcs = cJSON_GetObjectItemCaseSensitive(report, "ranked_sources");
    const cJSON *passages = cJSON_GetObjectItemCaseSensitive(report, "passages");

    fprintf(out, "\n========================================================================\n");
    fprintf(out, "  SCHOLARTRACE (ISO C17 ENGINE) — ACADEMIC SIMILARITY REPORT\n");
    fprintf(out, "========================================================================\n");
    fprintf(out, "Report ID   : %s\n", jstr(report, "report_id", "-"));
    fprintf(out, "Submission  : %s (%s, %.0f page(s))\n",
            jstr(report, "submission_title", "-"),
            jstr(report, "submission_format", "-"),
            jnum(report, "page_count"));
    fprintf(out, "------------------------------------------------------------------------\n");
    fprintf(out, "Overall Similarity       : %.2f%% (%0.f / %0.f eligible words)\n",
            jnum(sum, "overall_similarity_percent"),
            jnum(sum, "unique_total_matched_tokens"),
            jnum(sum, "eligible_query_tokens"));
    fprintf(out, "  Exact Match Coverage   : %.2f%% (%.0f unique words, %.0f passage(s))\n",
            jnum(sum, "exact_similarity_percent"),
            jnum(sum, "unique_exact_matched_tokens"),
            jnum(sum, "exact_passage_count"));
    fprintf(out, "  Additional LCS (Mod.)  : +%.2f%% (%.0f aligned words, %.0f passage(s))\n",
            jnum(sum, "additional_approx_similarity_percent"),
            jnum(sum, "unique_additional_approx_tokens"),
            jnum(sum, "modified_passage_count"));
    fprintf(out, "Matching Sources         : %.0f (candidates: %.0f / %.0f indexed docs)\n",
            jnum(sum, "matching_sources_count"),
            jnum(met, "candidate_doc_count"),
            jnum(met, "total_indexed_docs"));
    fprintf(out, "Execution Time           : %.3f ms (k=%.0f, w=%.0f, min_len=%.0f)\n",
            jnum(met, "execution_time_ms"),
            jnum(met, "k"), jnum(met, "w"), jnum(met, "min_passage_length"));
    const cJSON *cov = cJSON_GetObjectItemCaseSensitive(report, "coverage");
    const char *amode = jstr(report, "analysis_mode", "local");
    if (cov && (strcmp(amode, "online_assisted") == 0 || strcmp(amode, "unified") == 0)) {
        fprintf(out, "Analysis Mode            : %s (candidates: %.0f raw / %.0f unique, retrieved: %.0f, newly indexed: %.0f, compared: %.0f, unavailable/failed: %.0f)\n",
                strcmp(amode, "unified") == 0 ? "Unified Analyze Document" : "Online-assisted",
                jnum(cov, "candidates_discovered"),
                jnum(cov, "unique_candidates"),
                jnum(cov, "papers_retrieved"),
                jnum(cov, "papers_newly_indexed"),
                jnum(cov, "papers_compared"),
                jnum(cov, "papers_inaccessible_or_failed"));
    }
    const cJSON *rcov = cJSON_GetObjectItemCaseSensitive(report, "references_coverage");
    if (rcov && jnum(rcov, "total_references") > 0) {
        fprintf(out, "Reference Coverage       : %.0f/%.0f full text (%.1f%%) [%.0f local, %.0f retrieved, %.0f paywalled/meta-only, %.0f failed, %.0f unresolved]\n",
                jnum(rcov, "accessible_total_count"),
                jnum(rcov, "total_references"),
                jnum(rcov, "coverage_percent"),
                jnum(rcov, "indexed_local_count"),
                jnum(rcov, "retrieved_full_text_count"),
                jnum(rcov, "metadata_only_paywalled_count"),
                jnum(rcov, "retrieval_failed_count"),
                jnum(rcov, "unresolved_count"));
    }
    const cJSON *srev = cJSON_GetObjectItemCaseSensitive(report, "semantic_review");
    if (srev && jnum(srev, "reviewed_passages_count") > 0) {
        fprintf(out, "Semantic Review (Sep.)   : %.2f%% (%.0f passages: %.0f paraphrase, %.0f related | backend: %s)\n",
                jnum(srev, "semantic_similarity_percent"),
                jnum(srev, "semantic_match_count"),
                jnum(srev, "paraphrase_candidate_count"),
                jnum(srev, "semantic_related_count"),
                jstr(srev, "embedding_backend", "-"));
    }
    fprintf(out, "------------------------------------------------------------------------\n");
    fprintf(out, "NOTICE: %s\n", jstr(report, "disclaimer", ""));
    fprintf(out, "------------------------------------------------------------------------\n");

    int sc = cJSON_IsArray(srcs) ? cJSON_GetArraySize(srcs) : 0;
    fprintf(out, "\nRANKED MATCHING SOURCES (sorted via explicit Merge Sort):\n");
    if (sc == 0) {
        fprintf(out, "  No qualifying matches found.\n");
    } else {
        for (int i = 0; i < sc; i++) {
            const cJSON *s = cJSON_GetArrayItem(srcs, i);
            const cJSON *year = cJSON_GetObjectItemCaseSensitive(s, "year");
            fprintf(out, "  #%.0f  [%.2f%% | %.0f words]  %s",
                    jnum(s, "rank"), jnum(s, "total_similarity_percent"),
                    jnum(s, "total_matched_tokens"), jstr(s, "title", "-"));
            if (cJSON_IsNumber(year)) fprintf(out, " (%.0f)", year->valuedouble);
            fprintf(out, "\n");
            const cJSON *authors = cJSON_GetObjectItemCaseSensitive(s, "authors");
            if (cJSON_IsArray(authors) && cJSON_GetArraySize(authors) > 0) {
                fprintf(out, "       Authors: ");
                int ac = cJSON_GetArraySize(authors);
                for (int a = 0; a < ac && a < 5; a++) {
                    if (a > 0) fprintf(out, ", ");
                    fprintf(out, "%s", cJSON_GetArrayItem(authors, a)->valuestring);
                }
                if (ac > 5) fprintf(out, " et al.");
                fprintf(out, "\n");
            }
            const char *url = jstr(s, "source_url", NULL);
            const char *doi = jstr(s, "doi", NULL);
            if (doi) fprintf(out, "       DOI    : %s\n", doi);
            if (url) fprintf(out, "       Source : %s\n", url);
        }
    }

    int pc = cJSON_IsArray(passages) ? cJSON_GetArraySize(passages) : 0;
    if (pc > 0) {
        fprintf(out, "\nMATCHING PASSAGES (%d):\n", pc);
        for (int i = 0; i < pc; i++) {
            const cJSON *p = cJSON_GetArrayItem(passages, i);
            fprintf(out, "\n  [%s] %s | %s | %.0f matched words (%.2f%% contribution)\n",
                    jstr(p, "passage_id", "-"),
                    strcmp(jstr(p, "match_type", "exact"), "exact") == 0 ? "EXACT MATCH" : "POTENTIAL MODIFIED (LCS)",
                    jstr(p, "paper_title", "-"),
                    jnum(p, "matched_token_count"),
                    jnum(p, "similarity_contribution_percent"));
            fprintf(out, "  Submitted (p. %.0f): \"%s\"\n",
                    jnum(p, "query_page_start"), jstr(p, "query_excerpt", ""));
            fprintf(out, "  Reference (p. %.0f): \"%s\"\n",
                    jnum(p, "source_page_start"), jstr(p, "source_excerpt", ""));
        }
    }
    fprintf(out, "\n========================================================================\n");
}

void st_print_terminal_trace(FILE *out, const cJSON *trace) {
    if (!out || !trace) return;
    const cJSON *s1 = cJSON_GetObjectItemCaseSensitive(trace, "stage_1_tokenization");
    const cJSON *s2 = cJSON_GetObjectItemCaseSensitive(trace, "stage_2_rolling_hash");
    const cJSON *s3 = cJSON_GetObjectItemCaseSensitive(trace, "stage_3_winnowing");
    const cJSON *s4 = cJSON_GetObjectItemCaseSensitive(trace, "stage_4_inverted_index");
    const cJSON *s5 = cJSON_GetObjectItemCaseSensitive(trace, "stage_5_passage_matching");
    const cJSON *s6 = cJSON_GetObjectItemCaseSensitive(trace, "stage_6_interval_merging");
    const cJSON *s7 = cJSON_GetObjectItemCaseSensitive(trace, "stage_7_similarity");

    fprintf(out, "\n=== SCHOLARTRACE C17 DSA PIPELINE TRACE ===\n");
    fprintf(out, "[Stage 1] Tokenization      : %.0f total tokens (%.0f eligible)\n",
            jnum(s1, "total_tokens"), jnum(s1, "eligible_tokens"));
    fprintf(out, "[Stage 2] Rolling Hash      : %.0f k-grams (k=%.0f)\n",
            jnum(s2, "kgram_count"), jnum(s2, "k"));
    fprintf(out, "[Stage 3] Winnowing (Deque) : %.0f fingerprints (w=%.0f, %.2fx compression)\n",
            jnum(s3, "fingerprint_count"), jnum(s3, "window_size"), jnum(s3, "compression_ratio"));
    fprintf(out, "[Stage 4] Inverted Index    : %.0f candidate docs out of %.0f indexed (%.0f anchors)\n",
            jnum(s4, "candidate_docs_found"), jnum(s4, "total_indexed_docs"), jnum(s4, "total_candidate_anchors"));
    fprintf(out, "[Stage 5] Passage Matching  : %.0f verified anchors, %.0f rejected collisions\n",
            jnum(s5, "verified_anchors"), jnum(s5, "rejected_collisions"));
    const cJSON *raw_ivs = cJSON_GetObjectItemCaseSensitive(s6, "raw_exact_intervals");
    const cJSON *m_ivs = cJSON_GetObjectItemCaseSensitive(s6, "merged_exact_intervals");
    fprintf(out, "[Stage 6] Interval Merging  : %d raw -> %d merged disjoint intervals\n",
            cJSON_IsArray(raw_ivs) ? cJSON_GetArraySize(raw_ivs) : 0,
            cJSON_IsArray(m_ivs) ? cJSON_GetArraySize(m_ivs) : 0);
    fprintf(out, "[Stage 7] Similarity        : %.2f%% overall (%.2f%% exact, +%.2f%% LCS)\n",
            jnum(s7, "overall_similarity_percent"),
            jnum(s7, "exact_similarity_percent"),
            jnum(s7, "additional_approx_similarity_percent"));
}
