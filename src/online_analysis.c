#define _POSIX_C_SOURCE 200809L

#include "st_online_analysis.h"
#include "st_academic_search.h"
#include "st_analytics.h"
#include "st_fulltext_retriever.h"
#include "st_http_client.h"
#include "st_hybrid_engine.h"
#include "st_merge_sort.h"
#include "st_reference_extractor.h"
#include "st_report.h"
#include "st_similarity.h"

#include <ctype.h>
#include <inttypes.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

static long long now_mono_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000LL + (long long)(ts.tv_nsec / 1000000L);
}

/* ============================================================================
 * 1. Informative Keyword + Distinctive Passage-Based Query Generator (C17 DSA)
 * ============================================================================ */

typedef struct {
    char *phrase;
    double score;
    size_t start_tok;
} StPassageQueryCand;

static int cmp_passage_query_cand(const void *a, const void *b, void *ctx) {
    (void)ctx;
    const StPassageQueryCand *pa = (const StPassageQueryCand *)a;
    const StPassageQueryCand *pb = (const StPassageQueryCand *)b;
    if (pa->score > pb->score) return -1;
    if (pa->score < pb->score) return 1;
    if (pa->start_tok < pb->start_tok) return -1;
    if (pa->start_tok > pb->start_tok) return 1;
    return 0;
}

static bool is_digit_only(const char *s) {
    if (!s || !*s) return true;
    for (const char *p = s; *p; p++) {
        if (!isdigit((unsigned char)*p)) return false;
    }
    return true;
}

static bool query_is_near_duplicate(char **existing, size_t count, const char *cand) {
    for (size_t i = 0; i < count; i++) {
        if (strcasecmp(existing[i], cand) == 0) return true;
        int cand_words = 0, overlap = 0;
        const char *p = cand;
        while (*p) {
            while (*p && isspace((unsigned char)*p)) p++;
            if (!*p) break;
            const char *s = p;
            while (*p && !isspace((unsigned char)*p)) p++;
            size_t wl = (size_t)(p - s);
            if (wl < 3) continue;
            cand_words++;
            char wbuf[64];
            if (wl >= sizeof(wbuf)) wl = sizeof(wbuf) - 1;
            memcpy(wbuf, s, wl);
            wbuf[wl] = '\0';
            if (strstr(existing[i], wbuf) != NULL) overlap++;
        }
        if (cand_words > 0 && overlap * 4 >= cand_words * 3) return true;
    }
    return false;
}

int st_generate_search_queries(
    const StTokenizedDoc *qdoc,
    int max_queries,
    char ***out_queries,
    size_t *out_count
) {
    *out_queries = NULL;
    *out_count = 0;
    if (!qdoc || qdoc->token_count == 0) return 0;

    int limit = max_queries > 0 ? max_queries : 4;
    if (limit > 10) limit = 10;

    char **queries = (char **)calloc((size_t)limit, sizeof(char *));
    if (!queries) return -1;
    size_t qcnt = 0;

    /* Only score eligible tokens (excludes bibliography so uncited queries target main prose) */
    size_t elig_cap = qdoc->eligible_token_count > 0 ? qdoc->eligible_token_count : qdoc->token_count;
    StToken *elig_toks = (StToken *)malloc(elig_cap * sizeof(StToken));
    size_t elig_n = 0;
    if (elig_toks) {
        for (size_t i = 0; i < qdoc->token_count && elig_n < elig_cap; i++) {
            if (qdoc->tokens[i].eligible) elig_toks[elig_n++] = qdoc->tokens[i];
        }
    }

    StWordFreqEntry *kws = NULL;
    size_t kw_cnt = 0;
    if (elig_toks && elig_n > 0) {
        st_count_word_frequencies(elig_toks, elig_n, true, 4, 24, &kws, &kw_cnt, NULL);
    } else {
        st_count_word_frequencies(qdoc->tokens, qdoc->token_count, true, 4, 24, &kws, &kw_cnt, NULL);
    }
    free(elig_toks);

    /* Query 1: Top distinctive academic keywords (up to 6 terms, <= 96 chars) */
    if (kw_cnt > 0 && qcnt < (size_t)limit) {
        char buf[120] = {0};
        size_t added = 0;
        for (size_t i = 0; i < kw_cnt && added < 6; i++) {
            size_t wl = strlen(kws[i].word);
            if (strlen(buf) + wl + 2 >= sizeof(buf) - 1) break;
            if (added > 0) strcat(buf, " ");
            strcat(buf, kws[i].word);
            added++;
        }
        if (buf[0]) queries[qcnt++] = st_strdup(buf);
    }

    /* Queries 2..limit: Distinctive passage-based multiword phrases across positional bands */
    size_t n = qdoc->token_count;
    size_t win = 10;
    if (n < win) win = n;

    size_t cand_cap = 32, cand_cnt = 0;
    StPassageQueryCand *cands = (StPassageQueryCand *)malloc(cand_cap * sizeof(StPassageQueryCand));
    if (cands && n >= 4) {
        size_t step = n > 120 ? (n / 40) : 4;
        if (step < 3) step = 3;

        for (size_t i = 0; i + 4 <= n; i += step) {
            size_t end = (i + win <= n) ? (i + win) : n;
            char phrase[120] = {0};
            double score = 0.0;
            int info_words = 0;
            int total_words = 0;

            for (size_t t = i; t < end; t++) {
                if (!qdoc->tokens[t].eligible) continue;
                const char *w = qdoc->tokens[t].normalized;
                if (!w || !*w) continue;
                size_t wl = strlen(w);
                if (is_digit_only(w)) continue;
                bool is_sw = st_is_stop_word(w);
                if (!is_sw && wl >= 4) {
                    info_words++;
                    double term_w = (wl >= 9) ? 4.0 : (wl >= 7 ? 2.6 : (wl >= 5 ? 1.4 : 0.6));
                    for (size_t k = 0; k < kw_cnt; k++) {
                        if (strcmp(kws[k].word, w) == 0) {
                            if (kws[k].count >= 2 && kws[k].count <= 4) term_w += 1.2;
                            break;
                        }
                    }
                    score += term_w;
                }
                if (!is_sw && wl >= 3) {
                    if (strlen(phrase) + wl + 2 < sizeof(phrase) - 1 && total_words < 5) {
                        if (total_words > 0) strcat(phrase, " ");
                        strcat(phrase, w);
                        total_words++;
                    }
                }
            }

            if (info_words >= 4 && total_words >= 4 && phrase[0]) {
                if (cand_cnt == cand_cap) {
                    cand_cap *= 2;
                    StPassageQueryCand *g = (StPassageQueryCand *)realloc(cands, cand_cap * sizeof(StPassageQueryCand));
                    if (!g) break;
                    cands = g;
                }
                cands[cand_cnt].phrase = st_strdup(phrase);
                cands[cand_cnt].score = score;
                cands[cand_cnt].start_tok = i;
                cand_cnt++;
            }
        }

        if (cand_cnt > 1) {
            st_merge_sort(cands, cand_cnt, sizeof(StPassageQueryCand), cmp_passage_query_cand, NULL);
        }

        size_t min_tok_gap = n > 40 ? (n / (size_t)(limit + 1)) : 8;
        size_t *picked_starts = (size_t *)calloc((size_t)limit, sizeof(size_t));
        size_t picked_cnt = 0;

        for (size_t i = 0; i < cand_cnt && qcnt < (size_t)limit; i++) {
            bool too_close = false;
            for (size_t p = 0; p < picked_cnt; p++) {
                size_t diff = (cands[i].start_tok > picked_starts[p])
                                  ? (cands[i].start_tok - picked_starts[p])
                                  : (picked_starts[p] - cands[i].start_tok);
                if (diff < min_tok_gap) { too_close = true; break; }
            }
            if (too_close) continue;
            if (query_is_near_duplicate(queries, qcnt, cands[i].phrase)) continue;

            queries[qcnt++] = st_strdup(cands[i].phrase);
            picked_starts[picked_cnt++] = cands[i].start_tok;
        }

        for (size_t i = 0; i < cand_cnt && qcnt < (size_t)limit; i++) {
            if (query_is_near_duplicate(queries, qcnt, cands[i].phrase)) continue;
            queries[qcnt++] = st_strdup(cands[i].phrase);
        }

        free(picked_starts);
        for (size_t i = 0; i < cand_cnt; i++) free(cands[i].phrase);
    }
    free(cands);
    st_word_freq_free(kws, kw_cnt);

    *out_queries = queries;
    *out_count = qcnt;
    return 0;
}

void st_free_search_queries(char **queries, size_t count) {
    if (!queries) return;
    for (size_t i = 0; i < count; i++) free(queries[i]);
    free(queries);
}

/* ============================================================================
 * 2. Candidate Relevance Re-ranking Against Document Keywords & Queries
 * ============================================================================ */

static bool str_contains_icase(const char *hay, const char *needle) {
    if (!hay || !needle || !*needle) return false;
    size_t nlen = strlen(needle);
    for (const char *p = hay; *p; p++) {
        size_t i = 0;
        while (i < nlen && p[i] && tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) i++;
        if (i == nlen) return true;
    }
    return false;
}

static double score_candidate_against_doc(
    const StDiscoveredPaper *cand,
    const StWordFreqEntry *doc_kws,
    size_t doc_kw_cnt,
    char *const *queries,
    size_t query_cnt
) {
    double score = 0.0;
    for (size_t i = 0; i < doc_kw_cnt; i++) {
        const char *w = doc_kws[i].word;
        if (!w || strlen(w) < 4) continue;
        double weight = 1.0 + log(1.0 + (double)doc_kws[i].count);
        if (cand->title && str_contains_icase(cand->title, w)) score += 3.5 * weight;
        if (cand->abstract_text && str_contains_icase(cand->abstract_text, w)) score += 1.2 * weight;
    }
    for (size_t q = 0; q < query_cnt; q++) {
        const char *p = queries[q];
        int hits = 0;
        while (*p) {
            while (*p && isspace((unsigned char)*p)) p++;
            if (!*p) break;
            const char *s = p;
            while (*p && !isspace((unsigned char)*p)) p++;
            size_t wl = (size_t)(p - s);
            if (wl < 4 || wl >= 48) continue;
            char wbuf[48];
            memcpy(wbuf, s, wl);
            wbuf[wl] = '\0';
            if ((cand->title && str_contains_icase(cand->title, wbuf)) ||
                (cand->abstract_text && str_contains_icase(cand->abstract_text, wbuf))) {
                hits++;
            }
        }
        if (hits >= 3) score += (double)hits * 4.0;
    }

    if (cand->full_text_available || cand->arxiv_id || cand->pdf_url || cand->fulltext_xml_url) score += 2.5;
    score += cand->relevance_score * 0.05;
    return score;
}

static int cmp_ranked_cand(const void *a, const void *b, void *ctx) {
    (void)ctx;
    const StDiscoveredPaper *pa = (const StDiscoveredPaper *)a;
    const StDiscoveredPaper *pb = (const StDiscoveredPaper *)b;
    if (pa->relevance_score > pb->relevance_score) return -1;
    if (pa->relevance_score < pb->relevance_score) return 1;
    if (pa->full_text_available != pb->full_text_available) return pa->full_text_available ? -1 : 1;
    return strcmp(pa->title ? pa->title : "", pb->title ? pb->title : "");
}

/* ============================================================================
 * 3. Progress & Coverage Tracking Struct + Reference Resolution Helpers
 * ============================================================================ */

typedef struct {
    char providers_searched[8][32];
    size_t providers_count;
    char warnings[16][256];
    size_t warnings_count;
    bool provider_incomplete;
    size_t candidates_discovered;
    size_t unique_candidates;
    size_t papers_retrieved;
    size_t papers_newly_indexed;
    size_t papers_already_indexed;
    size_t papers_compared;
    size_t papers_inaccessible_or_failed;
    size_t references_total;
    size_t references_accessible;
    size_t references_paywalled;
    long long timing_processing_ms;
    long long timing_references_ms;
    long long timing_online_search_ms;
    long long timing_online_retrieve_ms;
    long long timing_lexical_ms;
    long long timing_hybrid_nlp_ms;
    long long timing_report_ms;
    long long timing_total_ms;
} StCoverageTracker;

static void cov_add_provider(StCoverageTracker *c, const char *p) {
    if (!p || !*p || c->providers_count >= 8) return;
    for (size_t i = 0; i < c->providers_count; i++) {
        if (strcmp(c->providers_searched[i], p) == 0) return;
    }
    snprintf(c->providers_searched[c->providers_count++], 32, "%s", p);
}

static void cov_add_warning(StCoverageTracker *c, const char *w) {
    if (!w || !*w || c->warnings_count >= 16) return;
    for (size_t i = 0; i < c->warnings_count; i++) {
        if (strcmp(c->warnings[i], w) == 0) return;
    }
    snprintf(c->warnings[c->warnings_count++], 256, "%s", w);
}

static cJSON *build_coverage_json(
    const StCoverageTracker *cov,
    char *const *queries,
    size_t query_cnt,
    const char *mode
) {
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "analysis_mode", mode ? mode : "unified");

    cJSON *provs = cJSON_AddArrayToObject(o, "providers_searched");
    for (size_t i = 0; i < cov->providers_count; i++) {
        cJSON_AddItemToArray(provs, cJSON_CreateString(cov->providers_searched[i]));
    }

    cJSON *qarr = cJSON_AddArrayToObject(o, "queries_sent");
    for (size_t i = 0; i < query_cnt; i++) {
        cJSON_AddItemToArray(qarr, cJSON_CreateString(queries[i]));
    }

    cJSON_AddNumberToObject(o, "candidates_discovered", (double)cov->candidates_discovered);
    cJSON_AddNumberToObject(o, "unique_candidates", (double)cov->unique_candidates);
    cJSON_AddNumberToObject(o, "papers_retrieved", (double)cov->papers_retrieved);
    cJSON_AddNumberToObject(o, "papers_newly_indexed", (double)cov->papers_newly_indexed);
    cJSON_AddNumberToObject(o, "papers_already_indexed", (double)cov->papers_already_indexed);
    cJSON_AddNumberToObject(o, "papers_indexed", (double)(cov->papers_newly_indexed + cov->papers_already_indexed));
    cJSON_AddNumberToObject(o, "papers_compared", (double)cov->papers_compared);
    cJSON_AddNumberToObject(o, "papers_inaccessible_or_failed", (double)cov->papers_inaccessible_or_failed);
    cJSON_AddNumberToObject(o, "references_total", (double)cov->references_total);
    cJSON_AddNumberToObject(o, "references_accessible", (double)cov->references_accessible);
    cJSON_AddNumberToObject(o, "references_paywalled", (double)cov->references_paywalled);
    cJSON_AddBoolToObject(o, "provider_search_incomplete", cov->provider_incomplete);

    cJSON *timings = cJSON_AddObjectToObject(o, "stage_timings_ms");
    cJSON_AddNumberToObject(timings, "processing_ms", (double)cov->timing_processing_ms);
    cJSON_AddNumberToObject(timings, "references_ms", (double)cov->timing_references_ms);
    cJSON_AddNumberToObject(timings, "online_search_ms", (double)cov->timing_online_search_ms);
    cJSON_AddNumberToObject(timings, "online_retrieve_ms", (double)cov->timing_online_retrieve_ms);
    cJSON_AddNumberToObject(timings, "lexical_compare_ms", (double)cov->timing_lexical_ms);
    cJSON_AddNumberToObject(timings, "hybrid_nlp_ms", (double)cov->timing_hybrid_nlp_ms);
    cJSON_AddNumberToObject(timings, "report_ms", (double)cov->timing_report_ms);
    cJSON_AddNumberToObject(timings, "total_ms", (double)cov->timing_total_ms);

    cJSON *warr = cJSON_AddArrayToObject(o, "provider_warnings");
    for (size_t i = 0; i < cov->warnings_count; i++) {
        cJSON_AddItemToArray(warr, cJSON_CreateString(cov->warnings[i]));
    }

    cJSON_AddStringToObject(
        o, "transparency_note",
        "Similarity results apply strictly to full-text documents actually compared in the local "
        "repository plus newly retrieved open-access sources. Finding metadata or an abstract does "
        "not count as full-text retrieval. Paywalled or unavailable references can be uploaded as "
        "legally obtained PDFs through the Repository."
    );
    return o;
}

typedef void (*StProgressCb)(
    void *ctx,
    const char *stage,
    const char *stage_label,
    const char *detail,
    int progress_pct,
    const StCoverageTracker *cov,
    char *const *queries,
    size_t query_cnt
);

static void add_priority_doc(char ***list, size_t *cnt, size_t *cap, const char *doc_id) {
    if (!doc_id || !*doc_id) return;
    for (size_t i = 0; i < *cnt; i++) {
        if (strcmp((*list)[i], doc_id) == 0) return;
    }
    if (*cnt == *cap) {
        size_t nc = (*cap == 0) ? 32 : (*cap * 2);
        char **g = (char **)realloc(*list, nc * sizeof(char *));
        if (!g) return;
        *list = g;
        *cap = nc;
    }
    (*list)[(*cnt)++] = st_strdup(doc_id);
}

static void merge_oa_fields(StDiscoveredPaper *dst, const StDiscoveredPaper *src) {
    if (!dst || !src) return;
    if (!dst->doi && src->doi) dst->doi = st_strdup(src->doi);
    if (!dst->openalex_id && src->openalex_id) dst->openalex_id = st_strdup(src->openalex_id);
    if (!dst->arxiv_id && src->arxiv_id) dst->arxiv_id = st_strdup(src->arxiv_id);
    if (!dst->pmcid && src->pmcid) dst->pmcid = st_strdup(src->pmcid);
    if (!dst->core_id && src->core_id) dst->core_id = st_strdup(src->core_id);
    if (!dst->fulltext_xml_url && src->fulltext_xml_url) dst->fulltext_xml_url = st_strdup(src->fulltext_xml_url);
    if (!dst->inline_full_text && src->inline_full_text) dst->inline_full_text = st_strdup(src->inline_full_text);
    if (!dst->landing_url && src->landing_url) dst->landing_url = st_strdup(src->landing_url);
    if (!dst->license_info && src->license_info) dst->license_info = st_strdup(src->license_info);
    if (src->open_access) dst->open_access = true;
    if (src->pdf_url) {
        if (!dst->pdf_url) {
            dst->pdf_url = st_strdup(src->pdf_url);
        } else if (strcmp(dst->pdf_url, src->pdf_url) != 0 && dst->alt_pdf_count < 8) {
            dst->alt_pdf_urls[dst->alt_pdf_count++] = st_strdup(src->pdf_url);
        }
    }
    for (size_t i = 0; i < src->alt_pdf_count && i < 8; i++) {
        if (src->alt_pdf_urls[i] && dst->alt_pdf_count < 8) {
            dst->alt_pdf_urls[dst->alt_pdf_count++] = st_strdup(src->alt_pdf_urls[i]);
        }
    }
    for (size_t i = 0; i < src->oa_landing_count && i < 4; i++) {
        if (src->oa_landing_urls[i] && dst->oa_landing_count < 4) {
            dst->oa_landing_urls[dst->oa_landing_count++] = st_strdup(src->oa_landing_urls[i]);
        }
    }
    if (dst->pdf_url || dst->fulltext_xml_url || dst->arxiv_id || dst->pmcid || dst->oa_landing_count > 0 || dst->inline_full_text) {
        dst->full_text_available = true;
    }
}

static bool copy_discovered_paper(StDiscoveredPaper *dst, const StDiscoveredPaper *src) {
    memset(dst, 0, sizeof(*dst));
    dst->title = st_strdup(src->title);
    dst->authors_csv = st_strdup(src->authors_csv);
    if (src->authors_array) dst->authors_array = cJSON_Duplicate(src->authors_array, true);
    dst->has_year = src->has_year;
    dst->year = src->year;
    dst->abstract_text = st_strdup(src->abstract_text);
    dst->doi = st_strdup(src->doi);
    dst->openalex_id = st_strdup(src->openalex_id);
    dst->arxiv_id = st_strdup(src->arxiv_id);
    dst->semantic_scholar_id = st_strdup(src->semantic_scholar_id);
    dst->pmcid = st_strdup(src->pmcid);
    dst->core_id = st_strdup(src->core_id);
    dst->subject = st_strdup(src->subject);
    dst->venue = st_strdup(src->venue);
    dst->provider = st_strdup(src->provider);
    dst->open_access = src->open_access;
    dst->oa_status = st_strdup(src->oa_status);
    dst->license_info = st_strdup(src->license_info);
    dst->landing_url = st_strdup(src->landing_url);
    dst->pdf_url = st_strdup(src->pdf_url);
    for (size_t i = 0; i < src->alt_pdf_count && i < 8; i++) {
        if (src->alt_pdf_urls[i]) dst->alt_pdf_urls[dst->alt_pdf_count++] = st_strdup(src->alt_pdf_urls[i]);
    }
    for (size_t i = 0; i < src->oa_landing_count && i < 4; i++) {
        if (src->oa_landing_urls[i]) dst->oa_landing_urls[dst->oa_landing_count++] = st_strdup(src->oa_landing_urls[i]);
    }
    dst->fulltext_xml_url = st_strdup(src->fulltext_xml_url);
    dst->inline_full_text = st_strdup(src->inline_full_text);
    dst->full_text_available = src->full_text_available;
    dst->indexing_status = st_strdup(src->indexing_status);
    dst->local_paper_id = st_strdup(src->local_paper_id);
    dst->relevance_score = src->relevance_score;
    return true;
}

static bool has_direct_fulltext_signal(const StDiscoveredPaper *p) {
    return p && (p->pdf_url || p->alt_pdf_count > 0 || p->fulltext_xml_url ||
                 p->arxiv_id || p->pmcid || p->inline_full_text);
}

typedef struct {
    bool is_local;
    char local_paper_id[64];
    char local_title[512];
    char *local_authors_json;
    int local_has_year;
    int local_year;
    char local_doi[192];
    char local_url[512];
    char local_provider[64];

    bool resolved;
    double best_conf;
    StDiscoveredPaper best;

    char status[40];
    char status_reason[256];
    char ref_cache_key[80];
    bool from_ref_cache;
} StRefWork;

static void build_ref_cache_key(const StExtractedRef *ref, char *out_key, size_t out_sz) {
    char raw[640];
    if (ref->doi && ref->doi[0]) {
        char ndoi[256];
        st_normalize_doi(ref->doi, ndoi, sizeof(ndoi));
        snprintf(raw, sizeof(raw), "ref:v1:doi:%s", ndoi);
    } else if (ref->arxiv_id && ref->arxiv_id[0]) {
        snprintf(raw, sizeof(raw), "ref:v1:arxiv:%s", ref->arxiv_id);
    } else {
        char nt[384];
        size_t w = 0;
        const char *t = (ref->title && ref->title[0]) ? ref->title : (ref->raw_text ? ref->raw_text : "");
        bool sp = true;
        for (size_t i = 0; t[i] && w + 1 < sizeof(nt); i++) {
            unsigned char c = (unsigned char)t[i];
            if (isalnum(c)) {
                nt[w++] = (char)tolower(c);
                sp = false;
            } else if (!sp) {
                nt[w++] = ' ';
                sp = true;
            }
        }
        while (w > 0 && nt[w - 1] == ' ') w--;
        nt[w] = '\0';
        snprintf(raw, sizeof(raw), "ref:v1:ty:%s|%d", nt, ref->has_year ? ref->year : 0);
    }
    char hex[65];
    st_sha256_hex(raw, strlen(raw), hex);
    snprintf(out_key, out_sz, "rc_%s", hex);
}

static bool restore_ref_from_cache(StRefWork *w, const char *cached_json) {
    cJSON *o = cJSON_Parse(cached_json);
    if (!o || !cJSON_IsObject(o)) {
        cJSON_Delete(o);
        return false;
    }
    const cJSON *st = cJSON_GetObjectItemCaseSensitive(o, "status");
    const cJSON *sr = cJSON_GetObjectItemCaseSensitive(o, "status_reason");
    const cJSON *rt = cJSON_GetObjectItemCaseSensitive(o, "resolved_title");
    const cJSON *ra = cJSON_GetObjectItemCaseSensitive(o, "resolved_authors");
    const cJSON *ry = cJSON_GetObjectItemCaseSensitive(o, "resolved_year");
    const cJSON *rd = cJSON_GetObjectItemCaseSensitive(o, "resolved_doi");
    const cJSON *ru = cJSON_GetObjectItemCaseSensitive(o, "resolved_url");
    const cJSON *rp = cJSON_GetObjectItemCaseSensitive(o, "provider");
    const cJSON *res_flag = cJSON_GetObjectItemCaseSensitive(o, "resolved");

    if (!cJSON_IsString(st) || !st->valuestring || !st->valuestring[0]) {
        cJSON_Delete(o);
        return false;
    }
    snprintf(w->status, sizeof(w->status), "%s", st->valuestring);
    if (cJSON_IsString(sr) && sr->valuestring) {
        snprintf(w->status_reason, sizeof(w->status_reason), "%s", sr->valuestring);
    }
    w->resolved = cJSON_IsTrue(res_flag);
    if (w->resolved) {
        if (cJSON_IsString(rt) && rt->valuestring) w->best.title = st_strdup(rt->valuestring);
        if (cJSON_IsArray(ra)) w->best.authors_array = cJSON_Duplicate(ra, true);
        if (cJSON_IsNumber(ry)) { w->best.has_year = 1; w->best.year = ry->valueint; }
        if (cJSON_IsString(rd) && rd->valuestring) w->best.doi = st_strdup(rd->valuestring);
        if (cJSON_IsString(ru) && ru->valuestring) w->best.landing_url = st_strdup(ru->valuestring);
        if (cJSON_IsString(rp) && rp->valuestring) w->best.provider = st_strdup(rp->valuestring);
    }
    w->from_ref_cache = true;
    cJSON_Delete(o);
    return true;
}

typedef struct {
    StRepository *repo;
    const StExtractedRef *refs;
    StRefWork *work;
    size_t cap_refs;
    size_t next_idx;
    size_t done_cnt;
    long long deadline_ms;
    const volatile int *cancel_flag;
    int max_ref_downloads;
    int ref_dl_used;
    size_t indexed_local;
    size_t retrieved_ft;
    size_t failed_cnt;
    StCoverageTracker *cov;
    StProgressCb progress_cb;
    void *progress_ctx;
    char ***priority_docs;
    size_t *priority_cnt;
    size_t *priority_cap;
    pthread_mutex_t lock;
} StRefPoolCtx;

static void *ref_pass1_worker(void *arg) {
    StRefPoolCtx *ctx = (StRefPoolCtx *)arg;
    for (;;) {
        if (ctx->cancel_flag && *ctx->cancel_flag) break;
        pthread_mutex_lock(&ctx->lock);
        size_t i = ctx->next_idx++;
        pthread_mutex_unlock(&ctx->lock);
        if (i >= ctx->cap_refs) break;

        StRefWork *w = &ctx->work[i];
        const StExtractedRef *ref = &ctx->refs[i];
        if (w->is_local || w->from_ref_cache || w->status[0] != '\0') continue;

        if ((ctx->deadline_ms - now_mono_ms()) <= 10000LL) {
            pthread_mutex_lock(&ctx->lock);
            ctx->cov->provider_incomplete = true;
            cov_add_warning(ctx->cov, "Reference resolution time budget reached; remaining references marked unresolved.");
            pthread_mutex_unlock(&ctx->lock);
            snprintf(w->status, sizeof(w->status), "unresolved");
            snprintf(w->status_reason, sizeof(w->status_reason), "Time budget reached before resolving this reference.");
            continue;
        }

        /* 1A. Direct DOI lookup on OpenAlex */
        if (ref->doi && ref->doi[0]) {
            StSearchRequest req;
            memset(&req, 0, sizeof(req));
            req.query = ref->doi;
            req.field = "doi";
            req.provider = "openalex";
            req.page = 1;
            req.per_page = 1;
            req.timeout_sec = 6;
            StSearchResponse sr;
            if (st_academic_search(ctx->repo, &req, ctx->cancel_flag, &sr) == 0) {
                pthread_mutex_lock(&ctx->lock);
                cov_add_provider(ctx->cov, "openalex");
                pthread_mutex_unlock(&ctx->lock);
                if (sr.count > 0) {
                    copy_discovered_paper(&w->best, &sr.papers[0]);
                    w->resolved = true;
                    w->best_conf = 1.0;
                }
                st_search_response_free(&sr);
            }
        }

        /* 1B. Direct arXiv ID lookup */
        if (!w->resolved && ref->arxiv_id && ref->arxiv_id[0]) {
            StSearchRequest req;
            memset(&req, 0, sizeof(req));
            req.query = ref->arxiv_id;
            req.field = "all";
            req.provider = "arxiv";
            req.page = 1;
            req.per_page = 1;
            req.timeout_sec = 6;
            StSearchResponse sr;
            if (st_academic_search(ctx->repo, &req, ctx->cancel_flag, &sr) == 0) {
                pthread_mutex_lock(&ctx->lock);
                cov_add_provider(ctx->cov, "arxiv");
                pthread_mutex_unlock(&ctx->lock);
                if (sr.count > 0) {
                    copy_discovered_paper(&w->best, &sr.papers[0]);
                    w->resolved = true;
                    w->best_conf = 1.0;
                }
                st_search_response_free(&sr);
            }
        }

        /* 1C. OpenAlex title search (top 5 works, verifying title/author/year and merging duplicate OA records) */
        if (!w->resolved && ref->title && strlen(ref->title) >= 10) {
            StSearchRequest req;
            memset(&req, 0, sizeof(req));
            req.query = ref->title;
            req.field = "all";
            req.provider = "openalex";
            req.page = 1;
            req.per_page = 5;
            req.timeout_sec = 6;
            StSearchResponse sr;
            if (st_academic_search(ctx->repo, &req, ctx->cancel_flag, &sr) == 0) {
                pthread_mutex_lock(&ctx->lock);
                cov_add_provider(ctx->cov, "openalex");
                pthread_mutex_unlock(&ctx->lock);
                for (size_t c = 0; c < sr.count; c++) {
                    double conf = st_reference_match_confidence(
                        ref, sr.papers[c].title, sr.papers[c].authors_csv,
                        sr.papers[c].has_year, sr.papers[c].year
                    );
                    if (conf < 0.62) continue;
                    if (!w->resolved) {
                        copy_discovered_paper(&w->best, &sr.papers[c]);
                        w->resolved = true;
                        w->best_conf = conf;
                    } else if (conf >= w->best_conf - 0.08) {
                        if (has_direct_fulltext_signal(&sr.papers[c]) && !has_direct_fulltext_signal(&w->best)) {
                            StDiscoveredPaper prev = w->best;
                            copy_discovered_paper(&w->best, &sr.papers[c]);
                            merge_oa_fields(&w->best, &prev);
                            st_discovered_paper_free(&prev);
                            if (conf > w->best_conf) w->best_conf = conf;
                        } else {
                            merge_oa_fields(&w->best, &sr.papers[c]);
                        }
                    }
                }
                st_search_response_free(&sr);
            }
        }

        /* 1D. Quick Crossref fallback only if OpenAlex missed the record */
        if (!w->resolved && ref->title && strlen(ref->title) >= 12 &&
            !(ctx->cancel_flag && *ctx->cancel_flag) && (ctx->deadline_ms - now_mono_ms()) > 15000LL) {
            StSearchRequest creq;
            memset(&creq, 0, sizeof(creq));
            creq.query = ref->title;
            creq.field = "title";
            creq.provider = "crossref";
            creq.page = 1;
            creq.per_page = 3;
            creq.timeout_sec = 5;
            StSearchResponse csr;
            if (st_academic_search(ctx->repo, &creq, ctx->cancel_flag, &csr) == 0) {
                pthread_mutex_lock(&ctx->lock);
                cov_add_provider(ctx->cov, "crossref");
                pthread_mutex_unlock(&ctx->lock);
                for (size_t c = 0; c < csr.count; c++) {
                    double conf = st_reference_match_confidence(
                        ref, csr.papers[c].title, csr.papers[c].authors_csv,
                        csr.papers[c].has_year, csr.papers[c].year
                    );
                    if (conf >= 0.68) {
                        copy_discovered_paper(&w->best, &csr.papers[c]);
                        w->resolved = true;
                        w->best_conf = conf;
                        break;
                    }
                }
                st_search_response_free(&csr);
            }
        }

        /* Check if resolved DOI/arXiv/title already exists in local repo */
        if (w->resolved) {
            st_repo_lock(ctx->repo);
            const StPaperRecord *lrec = NULL;
            if (w->best.doi) lrec = st_repo_find_by_doi(ctx->repo, w->best.doi);
            if (!lrec && w->best.arxiv_id) lrec = st_repo_find_by_arxiv_id(ctx->repo, w->best.arxiv_id);
            if (!lrec && w->best.title) lrec = st_repo_find_by_title_year(ctx->repo, w->best.title, w->best.has_year, w->best.year);
            if (lrec && lrec->indexed) {
                w->is_local = true;
                snprintf(w->local_paper_id, sizeof(w->local_paper_id), "%s", lrec->id);
                snprintf(w->status, sizeof(w->status), "indexed_local");
                snprintf(w->status_reason, sizeof(w->status_reason), "Matched already-indexed paper in local repository.");
            }
            st_repo_unlock(ctx->repo);

            if (w->is_local) {
                pthread_mutex_lock(&ctx->lock);
                ctx->indexed_local++;
                ctx->cov->references_accessible++;
                ctx->cov->papers_already_indexed++;
                add_priority_doc(ctx->priority_docs, ctx->priority_cnt, ctx->priority_cap, w->local_paper_id);
                pthread_mutex_unlock(&ctx->lock);
            }
        }

        pthread_mutex_lock(&ctx->lock);
        ctx->done_cnt++;
        if (ctx->progress_cb) {
            int pct = 18 + (int)((ctx->done_cnt * 18) / (ctx->cap_refs > 0 ? ctx->cap_refs : 1));
            char det[220];
            snprintf(det, sizeof(det), "Resolved %zu/%zu cited references (parallel lookup).",
                     ctx->done_cnt, ctx->cap_refs);
            ctx->progress_cb(ctx->progress_ctx, "extracting_references", "Resolving cited references",
                             det, pct, ctx->cov, NULL, 0);
        }
        pthread_mutex_unlock(&ctx->lock);
    }
    return NULL;
}

static void *ref_pass2_download_worker(void *arg) {
    StRefPoolCtx *ctx = (StRefPoolCtx *)arg;
    for (;;) {
        if (ctx->cancel_flag && *ctx->cancel_flag) break;
        pthread_mutex_lock(&ctx->lock);
        size_t i = ctx->next_idx++;
        int dl_used_snap = ctx->ref_dl_used;
        pthread_mutex_unlock(&ctx->lock);
        if (i >= ctx->cap_refs) break;

        StRefWork *w = &ctx->work[i];
        if (w->is_local || w->from_ref_cache || !w->resolved || w->status[0] != '\0') continue;
        bool has_oa = has_direct_fulltext_signal(&w->best) || w->best.oa_landing_count > 0 || w->best.open_access;
        if (!has_oa) continue;
        if (dl_used_snap >= ctx->max_ref_downloads || (ctx->deadline_ms - now_mono_ms()) <= 8000LL) continue;

        StRetrieveOutcome out;
        int dl_t = 9;
        long long rsec = (ctx->deadline_ms - now_mono_ms()) / 1000LL;
        if (rsec < dl_t) dl_t = (int)(rsec > 4 ? rsec : 4);
        int rrc = st_retrieve_and_index_paper_ex(ctx->repo, &w->best, NULL, 0, true, 150, dl_t, ctx->cancel_flag, &out);

        pthread_mutex_lock(&ctx->lock);
        if (rrc == 0 && out.success) {
            snprintf(w->local_paper_id, sizeof(w->local_paper_id), "%s", out.paper_id);
            add_priority_doc(ctx->priority_docs, ctx->priority_cnt, ctx->priority_cap, out.paper_id);
            ctx->cov->references_accessible++;
            ctx->cov->papers_retrieved++;
            if (out.was_already_indexed) {
                ctx->indexed_local++;
                ctx->cov->papers_already_indexed++;
                snprintf(w->status, sizeof(w->status), "indexed_local");
                snprintf(w->status_reason, sizeof(w->status_reason), "Matched already-indexed paper in local repository.");
            } else {
                ctx->retrieved_ft++;
                ctx->ref_dl_used++;
                ctx->cov->papers_newly_indexed++;
                snprintf(w->status, sizeof(w->status), "retrieved_full_text");
                snprintf(w->status_reason, sizeof(w->status_reason), "Open-access full text retrieved and indexed.");
            }
        } else {
            ctx->failed_cnt++;
            ctx->cov->papers_inaccessible_or_failed++;
            snprintf(w->status, sizeof(w->status), "retrieval_failed");
            snprintf(w->status_reason, sizeof(w->status_reason), "%s",
                     out.message[0] ? out.message : "Open-access link returned non-extractable or restricted content.");
        }
        pthread_mutex_unlock(&ctx->lock);
    }
    return NULL;
}

static void *ref_pass3_rescue_worker(void *arg) {
    StRefPoolCtx *ctx = (StRefPoolCtx *)arg;
    for (;;) {
        if (ctx->cancel_flag && *ctx->cancel_flag) break;
        pthread_mutex_lock(&ctx->lock);
        size_t i = ctx->next_idx++;
        int dl_used_snap = ctx->ref_dl_used;
        pthread_mutex_unlock(&ctx->lock);
        if (i >= ctx->cap_refs) break;
        if (dl_used_snap >= ctx->max_ref_downloads || (ctx->deadline_ms - now_mono_ms()) <= 10000LL) break;

        const StExtractedRef *ref = &ctx->refs[i];
        StRefWork *w = &ctx->work[i];
        if (w->is_local || w->from_ref_cache || w->status[0] != '\0') continue;
        if (!ref->title || strlen(ref->title) < 14) continue;
        if (ref->has_year && ref->year < 1994) continue;

        bool found_oa = false;
        /* Fast Europe PMC OA title search */
        StSearchRequest ereq;
        memset(&ereq, 0, sizeof(ereq));
        ereq.query = ref->title;
        ereq.field = "title";
        ereq.provider = "europe_pmc";
        ereq.open_access_only = true;
        ereq.page = 1;
        ereq.per_page = 3;
        ereq.timeout_sec = 5;
        StSearchResponse esr;
        if (st_academic_search(ctx->repo, &ereq, ctx->cancel_flag, &esr) == 0) {
            pthread_mutex_lock(&ctx->lock);
            cov_add_provider(ctx->cov, "europe_pmc");
            pthread_mutex_unlock(&ctx->lock);
            for (size_t c = 0; c < esr.count; c++) {
                double conf = st_reference_match_confidence(
                    ref, esr.papers[c].title, esr.papers[c].authors_csv,
                    esr.papers[c].has_year, esr.papers[c].year
                );
                if (conf >= 0.74) {
                    if (!w->resolved) {
                        copy_discovered_paper(&w->best, &esr.papers[c]);
                        w->resolved = true;
                        w->best_conf = conf;
                    } else {
                        merge_oa_fields(&w->best, &esr.papers[c]);
                    }
                    found_oa = has_direct_fulltext_signal(&w->best);
                    break;
                }
            }
            st_search_response_free(&esr);
        }

        if (found_oa && w->resolved) {
            StRetrieveOutcome out;
            int rrc = st_retrieve_and_index_paper_ex(ctx->repo, &w->best, NULL, 0, true, 150, 8, ctx->cancel_flag, &out);
            pthread_mutex_lock(&ctx->lock);
            if (rrc == 0 && out.success) {
                snprintf(w->local_paper_id, sizeof(w->local_paper_id), "%s", out.paper_id);
                add_priority_doc(ctx->priority_docs, ctx->priority_cnt, ctx->priority_cap, out.paper_id);
                ctx->cov->references_accessible++;
                ctx->cov->papers_retrieved++;
                if (out.was_already_indexed) {
                    ctx->indexed_local++;
                    ctx->cov->papers_already_indexed++;
                    snprintf(w->status, sizeof(w->status), "indexed_local");
                    snprintf(w->status_reason, sizeof(w->status_reason), "Matched already-indexed paper in local repository.");
                } else {
                    ctx->retrieved_ft++;
                    ctx->ref_dl_used++;
                    ctx->cov->papers_newly_indexed++;
                    snprintf(w->status, sizeof(w->status), "retrieved_full_text");
                    snprintf(w->status_reason, sizeof(w->status_reason), "Open-access PMC full text retrieved and indexed.");
                }
            } else {
                ctx->failed_cnt++;
                ctx->cov->papers_inaccessible_or_failed++;
                snprintf(w->status, sizeof(w->status), "retrieval_failed");
                snprintf(w->status_reason, sizeof(w->status_reason), "%s",
                         out.message[0] ? out.message : "Open-access full text could not be extracted.");
            }
            pthread_mutex_unlock(&ctx->lock);
        }
    }
    return NULL;
}

static void run_ref_worker_pool(StRefPoolCtx *ctx, void *(*fn)(void *), size_t num_workers) {
    ctx->next_idx = 0;
    if (num_workers <= 1 || ctx->cap_refs <= 1) {
        fn(ctx);
        return;
    }
    if (num_workers > 4) num_workers = 4;
    if (num_workers > ctx->cap_refs) num_workers = ctx->cap_refs;
    pthread_t tids[4];
    size_t spawned = 0;
    for (size_t t = 0; t < num_workers; t++) {
        if (pthread_create(&tids[spawned], NULL, fn, ctx) == 0) {
            spawned++;
        }
    }
    if (spawned == 0) {
        fn(ctx);
        return;
    }
    for (size_t t = 0; t < spawned; t++) {
        pthread_join(tids[t], NULL);
    }
}

/* Resolve & retrieve submitted document's bibliography entries across local repo + academic APIs
 * using a parallel 3-pass strategy + persistent ref_resolution_cache:
 *   Step 0: Instant local-repo match + persistent ref_resolution_cache lookup
 *   Pass 1: Parallel 4-worker OpenAlex + Crossref metadata resolution for uncached refs
 *   Pass 2: Parallel 3-worker OA full-text download & indexing
 *   Pass 3: Parallel 4-worker Europe PMC OA rescue for remaining modern closed/unresolved refs
 */
static cJSON *resolve_and_retrieve_references(
    StRepository *repo,
    const StTokenizedDoc *qdoc,
    bool allow_online,
    int max_ref_downloads,
    long long deadline_ms,
    const volatile int *cancel_flag,
    StCoverageTracker *cov,
    StProgressCb progress_cb,
    void *progress_ctx,
    char ***priority_docs,
    size_t *priority_cnt,
    size_t *priority_cap
) {
    StExtractedRef *refs = NULL;
    size_t ref_cnt = 0;
    st_extract_references(qdoc->full_text, qdoc->full_text_len, &refs, &ref_cnt);

    cJSON *rcov = cJSON_CreateObject();
    cJSON *rarr = cJSON_CreateArray();
    size_t cap_refs = ref_cnt > 60 ? 60 : ref_cnt;

    cov->references_total = cap_refs;

    size_t indexed_local = 0;
    size_t retrieved_ft = 0;
    size_t meta_paywalled = 0;
    size_t failed_cnt = 0;
    size_t unresolved_cnt = 0;

    if (cap_refs == 0) {
        st_extracted_refs_free(refs, ref_cnt);
        cJSON_AddNumberToObject(rcov, "total_references", 0);
        cJSON_AddNumberToObject(rcov, "indexed_local_count", 0);
        cJSON_AddNumberToObject(rcov, "retrieved_full_text_count", 0);
        cJSON_AddNumberToObject(rcov, "accessible_total_count", 0);
        cJSON_AddNumberToObject(rcov, "metadata_only_paywalled_count", 0);
        cJSON_AddNumberToObject(rcov, "retrieval_failed_count", 0);
        cJSON_AddNumberToObject(rcov, "unresolved_count", 0);
        cJSON_AddNumberToObject(rcov, "coverage_percent", 0.0);
        cJSON_AddBoolToObject(rcov, "incomplete_coverage", false);
        cJSON_AddItemToObject(rcov, "references", rarr);
        return rcov;
    }

    StRefWork *work = (StRefWork *)calloc(cap_refs, sizeof(StRefWork));
    if (!work) {
        st_extracted_refs_free(refs, ref_cnt);
        cJSON_AddItemToObject(rcov, "references", rarr);
        return rcov;
    }

    if (progress_cb) {
        char det[180];
        snprintf(det, sizeof(det), "Extracted %zu bibliography references; checking local repository and resolution cache.", cap_refs);
        progress_cb(progress_ctx, "extracting_references", "Resolving cited references",
                    det, 16, cov, NULL, 0);
    }

    /* Step 0: Fast local repository check + persistent ref_resolution_cache check */
    size_t uncached_remote = 0;
    for (size_t i = 0; i < cap_refs; i++) {
        const StExtractedRef *ref = &refs[i];
        StRefWork *w = &work[i];
        build_ref_cache_key(ref, w->ref_cache_key, sizeof(w->ref_cache_key));

        st_repo_lock(repo);
        const StPaperRecord *local_rec = NULL;
        if (ref->doi) local_rec = st_repo_find_by_doi(repo, ref->doi);
        if (!local_rec && ref->arxiv_id) local_rec = st_repo_find_by_arxiv_id(repo, ref->arxiv_id);
        if (!local_rec && ref->title && strlen(ref->title) >= 12) {
            local_rec = st_repo_find_by_title_year(repo, ref->title, ref->has_year, ref->year);
            if (!local_rec) local_rec = st_repo_find_by_title_year(repo, ref->title, 0, 0);
        }
        if (local_rec && local_rec->indexed) {
            w->is_local = true;
            snprintf(w->local_paper_id, sizeof(w->local_paper_id), "%s", local_rec->id);
            if (local_rec->title) snprintf(w->local_title, sizeof(w->local_title), "%s", local_rec->title);
            w->local_authors_json = local_rec->authors_json ? st_strdup(local_rec->authors_json) : NULL;
            w->local_has_year = local_rec->has_year;
            w->local_year = local_rec->year;
            if (local_rec->doi) snprintf(w->local_doi, sizeof(w->local_doi), "%s", local_rec->doi);
            if (local_rec->source_url) snprintf(w->local_url, sizeof(w->local_url), "%s", local_rec->source_url);
            snprintf(w->local_provider, sizeof(w->local_provider), "%s", local_rec->provider ? local_rec->provider : "local");
            snprintf(w->status, sizeof(w->status), "indexed_local");
            snprintf(w->status_reason, sizeof(w->status_reason), "Full text already indexed in local repository.");
            indexed_local++;
            cov->references_accessible++;
            cov->papers_already_indexed++;
            add_priority_doc(priority_docs, priority_cnt, priority_cap, local_rec->id);
            st_repo_unlock(repo);
            continue;
        }
        st_repo_unlock(repo);

        if (!allow_online) {
            snprintf(w->status, sizeof(w->status), "unresolved");
            snprintf(w->status_reason, sizeof(w->status_reason), "Offline mode: reference not found in local repository.");
            continue;
        }

        /* Check persistent ref_resolution_cache (skips repeated remote lookups & paywall retries) */
        char *cached_json = NULL;
        if (st_repo_ref_cache_get(repo, w->ref_cache_key, &cached_json) == 0 && cached_json) {
            if (restore_ref_from_cache(w, cached_json)) {
                free(cached_json);
                /* Re-check local repo against cached DOI/title in case user uploaded the PDF recently */
                if (w->resolved) {
                    st_repo_lock(repo);
                    const StPaperRecord *lrec = NULL;
                    if (w->best.doi) lrec = st_repo_find_by_doi(repo, w->best.doi);
                    if (!lrec && w->best.title) lrec = st_repo_find_by_title_year(repo, w->best.title, w->best.has_year, w->best.year);
                    if (lrec && lrec->indexed) {
                        w->is_local = true;
                        w->from_ref_cache = false;
                        snprintf(w->local_paper_id, sizeof(w->local_paper_id), "%s", lrec->id);
                        snprintf(w->status, sizeof(w->status), "indexed_local");
                        snprintf(w->status_reason, sizeof(w->status_reason), "Full text indexed in local repository.");
                        indexed_local++;
                        cov->references_accessible++;
                        cov->papers_already_indexed++;
                        add_priority_doc(priority_docs, priority_cnt, priority_cap, lrec->id);
                    }
                    st_repo_unlock(repo);
                }
                if (w->from_ref_cache) continue;
            } else {
                free(cached_json);
            }
        }
        uncached_remote++;
    }

    if (allow_online && uncached_remote > 0 && !(cancel_flag && *cancel_flag)) {
        StRefPoolCtx pctx;
        memset(&pctx, 0, sizeof(pctx));
        pctx.repo = repo;
        pctx.refs = refs;
        pctx.work = work;
        pctx.cap_refs = cap_refs;
        pctx.deadline_ms = deadline_ms;
        pctx.cancel_flag = cancel_flag;
        pctx.max_ref_downloads = max_ref_downloads;
        pctx.cov = cov;
        pctx.progress_cb = progress_cb;
        pctx.progress_ctx = progress_ctx;
        pctx.priority_docs = priority_docs;
        pctx.priority_cnt = priority_cnt;
        pctx.priority_cap = priority_cap;
        pthread_mutex_init(&pctx.lock, NULL);

        /* Pass 1: Parallel 4-worker metadata & OA URL resolution */
        run_ref_worker_pool(&pctx, ref_pass1_worker, 4);

        /* Pass 2: Parallel 3-worker OA full-text retrieval */
        if (!(cancel_flag && *cancel_flag) && (deadline_ms - now_mono_ms()) > 8000LL) {
            if (progress_cb) {
                progress_cb(progress_ctx, "extracting_references", "Retrieving open-access references",
                            "Downloading accessible open-access full text for resolved references in parallel.",
                            38, cov, NULL, 0);
            }
            run_ref_worker_pool(&pctx, ref_pass2_download_worker, 3);
        }

        /* Pass 3: Parallel 4-worker Europe PMC OA rescue for remaining modern closed/unresolved refs */
        if (!(cancel_flag && *cancel_flag) && (deadline_ms - now_mono_ms()) > 12000LL) {
            run_ref_worker_pool(&pctx, ref_pass3_rescue_worker, 4);
        }

        indexed_local += pctx.indexed_local;
        retrieved_ft += pctx.retrieved_ft;
        failed_cnt += pctx.failed_cnt;
        pthread_mutex_destroy(&pctx.lock);
    }

    /* Finalize JSON array & persist resolved non-local outcomes to ref_resolution_cache */
    for (size_t i = 0; i < cap_refs; i++) {
        const StExtractedRef *ref = &refs[i];
        StRefWork *w = &work[i];

        if (w->status[0] == '\0') {
            if (w->resolved) {
                meta_paywalled++;
                cov->references_paywalled++;
                cov->papers_inaccessible_or_failed++;
                snprintf(w->status, sizeof(w->status), "metadata_only_paywalled");
                snprintf(w->status_reason, sizeof(w->status_reason),
                         "Metadata/DOI resolved; full text is paywalled or restricted. Upload a legally obtained PDF through the Repository.");
            } else {
                unresolved_cnt++;
                snprintf(w->status, sizeof(w->status), "unresolved");
                snprintf(w->status_reason, sizeof(w->status_reason),
                         "No verified match found in local repository, OpenAlex, Crossref, arXiv, or Europe PMC.");
            }
        } else if (strcmp(w->status, "metadata_only_paywalled") == 0) {
            meta_paywalled++;
            cov->references_paywalled++;
            cov->papers_inaccessible_or_failed++;
        } else if (strcmp(w->status, "retrieval_failed") == 0 && w->from_ref_cache) {
            failed_cnt++;
            cov->papers_inaccessible_or_failed++;
        } else if (strcmp(w->status, "unresolved") == 0) {
            unresolved_cnt++;
        }

        cJSON *ro = cJSON_CreateObject();
        cJSON_AddNumberToObject(ro, "ref_number", ref->ref_number);
        cJSON_AddStringToObject(ro, "raw_citation", ref->raw_text ? ref->raw_text : "");
        cJSON_AddStringToObject(ro, "extracted_title", (ref->title && ref->title[0]) ? ref->title : "");
        if (ref->authors) cJSON_AddStringToObject(ro, "extracted_authors", ref->authors);
        else cJSON_AddNullToObject(ro, "extracted_authors");
        if (ref->has_year) cJSON_AddNumberToObject(ro, "extracted_year", ref->year);
        else cJSON_AddNullToObject(ro, "extracted_year");
        if (ref->doi) cJSON_AddStringToObject(ro, "extracted_doi", ref->doi);
        else cJSON_AddNullToObject(ro, "extracted_doi");

        cJSON_AddStringToObject(ro, "status", w->status);
        cJSON_AddStringToObject(ro, "status_reason", w->status_reason);
        if (w->local_paper_id[0]) cJSON_AddStringToObject(ro, "local_paper_id", w->local_paper_id);
        else cJSON_AddNullToObject(ro, "local_paper_id");

        if (w->is_local && !w->resolved) {
            cJSON_AddStringToObject(ro, "resolved_title", w->local_title);
            cJSON *auths = w->local_authors_json ? cJSON_Parse(w->local_authors_json) : cJSON_CreateArray();
            cJSON_AddItemToObject(ro, "resolved_authors", auths ? auths : cJSON_CreateArray());
            if (w->local_has_year) cJSON_AddNumberToObject(ro, "resolved_year", w->local_year);
            else cJSON_AddNullToObject(ro, "resolved_year");
            if (w->local_doi[0]) cJSON_AddStringToObject(ro, "resolved_doi", w->local_doi);
            else cJSON_AddNullToObject(ro, "resolved_doi");
            if (w->local_url[0]) cJSON_AddStringToObject(ro, "resolved_url", w->local_url);
            else cJSON_AddNullToObject(ro, "resolved_url");
            cJSON_AddStringToObject(ro, "provider", w->local_provider);
        } else if (w->resolved) {
            cJSON_AddStringToObject(ro, "resolved_title", w->best.title ? w->best.title : "");
            if (w->best.authors_array) {
                cJSON_AddItemToObject(ro, "resolved_authors", cJSON_Duplicate(w->best.authors_array, true));
            } else {
                cJSON *a = cJSON_CreateArray();
                if (w->best.authors_csv) cJSON_AddItemToArray(a, cJSON_CreateString(w->best.authors_csv));
                cJSON_AddItemToObject(ro, "resolved_authors", a);
            }
            if (w->best.has_year) cJSON_AddNumberToObject(ro, "resolved_year", w->best.year);
            else if (ref->has_year) cJSON_AddNumberToObject(ro, "resolved_year", ref->year);
            else cJSON_AddNullToObject(ro, "resolved_year");
            if (w->best.doi) cJSON_AddStringToObject(ro, "resolved_doi", w->best.doi);
            else if (ref->doi) cJSON_AddStringToObject(ro, "resolved_doi", ref->doi);
            else cJSON_AddNullToObject(ro, "resolved_doi");
            if (w->best.landing_url) cJSON_AddStringToObject(ro, "resolved_url", w->best.landing_url);
            else if (w->best.pdf_url) cJSON_AddStringToObject(ro, "resolved_url", w->best.pdf_url);
            else if (ref->url) cJSON_AddStringToObject(ro, "resolved_url", ref->url);
            else cJSON_AddNullToObject(ro, "resolved_url");
            cJSON_AddStringToObject(ro, "provider", w->best.provider ? w->best.provider : "openalex");
        } else {
            cJSON_AddStringToObject(ro, "resolved_title", (ref->title && ref->title[0]) ? ref->title : "");
            cJSON_AddArrayToObject(ro, "resolved_authors");
            if (ref->has_year) cJSON_AddNumberToObject(ro, "resolved_year", ref->year);
            else cJSON_AddNullToObject(ro, "resolved_year");
            if (ref->doi) cJSON_AddStringToObject(ro, "resolved_doi", ref->doi);
            else cJSON_AddNullToObject(ro, "resolved_doi");
            if (ref->url) cJSON_AddStringToObject(ro, "resolved_url", ref->url);
            else cJSON_AddNullToObject(ro, "resolved_url");
            cJSON_AddNullToObject(ro, "provider");
        }

        /* Cache newly resolved non-local reference outcomes (paywalled=7d, failed/unresolved=24h) */
        if (allow_online && !w->is_local && !w->from_ref_cache &&
            strcmp(w->status, "retrieved_full_text") != 0 &&
            strstr(w->status_reason, "Time budget") == NULL) {
            cJSON *co = cJSON_CreateObject();
            cJSON_AddStringToObject(co, "status", w->status);
            cJSON_AddStringToObject(co, "status_reason", w->status_reason);
            cJSON_AddBoolToObject(co, "resolved", w->resolved);
            const cJSON *rt = cJSON_GetObjectItemCaseSensitive(ro, "resolved_title");
            const cJSON *ra = cJSON_GetObjectItemCaseSensitive(ro, "resolved_authors");
            const cJSON *ry = cJSON_GetObjectItemCaseSensitive(ro, "resolved_year");
            const cJSON *rd = cJSON_GetObjectItemCaseSensitive(ro, "resolved_doi");
            const cJSON *ru = cJSON_GetObjectItemCaseSensitive(ro, "resolved_url");
            const cJSON *rp = cJSON_GetObjectItemCaseSensitive(ro, "provider");
            if (rt) cJSON_AddItemToObject(co, "resolved_title", cJSON_Duplicate(rt, true));
            if (ra) cJSON_AddItemToObject(co, "resolved_authors", cJSON_Duplicate(ra, true));
            if (ry) cJSON_AddItemToObject(co, "resolved_year", cJSON_Duplicate(ry, true));
            if (rd) cJSON_AddItemToObject(co, "resolved_doi", cJSON_Duplicate(rd, true));
            if (ru) cJSON_AddItemToObject(co, "resolved_url", cJSON_Duplicate(ru, true));
            if (rp) cJSON_AddItemToObject(co, "provider", cJSON_Duplicate(rp, true));
            char *cs = cJSON_PrintUnformatted(co);
            cJSON_Delete(co);
            if (cs) {
                int ttl = (strcmp(w->status, "metadata_only_paywalled") == 0) ? (7 * 86400) : 86400;
                st_repo_ref_cache_put(repo, w->ref_cache_key, cs, ttl);
                free(cs);
            }
        }

        cJSON_AddItemToArray(rarr, ro);
        free(w->local_authors_json);
        st_discovered_paper_free(&w->best);
    }

    free(work);
    st_extracted_refs_free(refs, ref_cnt);

    size_t accessible_total = indexed_local + retrieved_ft;
    double cov_pct = (cap_refs > 0) ? floor(((double)accessible_total / (double)cap_refs) * 1000.0 + 0.5) / 10.0 : 0.0;

    cJSON_AddNumberToObject(rcov, "total_references", (double)cap_refs);
    cJSON_AddNumberToObject(rcov, "indexed_local_count", (double)indexed_local);
    cJSON_AddNumberToObject(rcov, "retrieved_full_text_count", (double)retrieved_ft);
    cJSON_AddNumberToObject(rcov, "accessible_total_count", (double)accessible_total);
    cJSON_AddNumberToObject(rcov, "metadata_only_paywalled_count", (double)meta_paywalled);
    cJSON_AddNumberToObject(rcov, "retrieval_failed_count", (double)failed_cnt);
    cJSON_AddNumberToObject(rcov, "unresolved_count", (double)unresolved_cnt);
    cJSON_AddNumberToObject(rcov, "coverage_percent", cov_pct);
    cJSON_AddBoolToObject(rcov, "incomplete_coverage", (cap_refs > 0 && accessible_total < cap_refs));
    cJSON_AddItemToObject(rcov, "references", rarr);
    return rcov;
}

/* ============================================================================
 * 4. Parallel Online Uncited Search & Retrieval Worker Pools
 * ============================================================================ */

static void build_dlfail_key(const StDiscoveredPaper *p, char *out_key, size_t out_sz) {
    char raw[640];
    if (p->doi && p->doi[0]) {
        char ndoi[256];
        st_normalize_doi(p->doi, ndoi, sizeof(ndoi));
        snprintf(raw, sizeof(raw), "dlfail:v1:doi:%s", ndoi);
    } else if (p->arxiv_id && p->arxiv_id[0]) {
        snprintf(raw, sizeof(raw), "dlfail:v1:arxiv:%s", p->arxiv_id);
    } else if (p->pdf_url && p->pdf_url[0]) {
        snprintf(raw, sizeof(raw), "dlfail:v1:url:%s", p->pdf_url);
    } else if (p->openalex_id && p->openalex_id[0]) {
        snprintf(raw, sizeof(raw), "dlfail:v1:oa:%s", p->openalex_id);
    } else {
        snprintf(raw, sizeof(raw), "dlfail:v1:title:%s", p->title ? p->title : "");
    }
    char hex[65];
    st_sha256_hex(raw, strlen(raw), hex);
    snprintf(out_key, out_sz, "df_%s", hex);
}

typedef struct {
    StRepository *repo;
    char *const *queries;
    size_t query_cnt;
    const char *target_provider;
    int max_cand_per_q;
    int per_req_timeout;
    long long deadline_ms;
    const volatile int *cancel_flag;
    StCoverageTracker *cov;
    StDiscoveredPaper **all_cands;
    size_t *all_cnt;
    size_t *all_cap;
    pthread_mutex_t lock;
    size_t next_q;
} StSearchPoolCtx;

static void *online_search_worker(void *arg) {
    StSearchPoolCtx *ctx = (StSearchPoolCtx *)arg;
    for (;;) {
        if (ctx->cancel_flag && *ctx->cancel_flag) break;
        pthread_mutex_lock(&ctx->lock);
        size_t q = ctx->next_q++;
        pthread_mutex_unlock(&ctx->lock);
        if (q >= ctx->query_cnt) break;

        long long rem_sec = (ctx->deadline_ms - now_mono_ms()) / 1000LL;
        if (rem_sec <= 10) {
            pthread_mutex_lock(&ctx->lock);
            ctx->cov->provider_incomplete = true;
            cov_add_warning(ctx->cov, "Search time budget reached; continuing with candidates discovered so far.");
            pthread_mutex_unlock(&ctx->lock);
            break;
        }

        bool use_oa_fulltext = (strcmp(ctx->target_provider, "openalex") == 0 && q > 0);
        StSearchRequest sreq;
        memset(&sreq, 0, sizeof(sreq));
        sreq.query = ctx->queries[q];
        sreq.field = use_oa_fulltext ? "fulltext" : "all";
        sreq.provider = ctx->target_provider;
        sreq.sort = "relevance";
        sreq.open_access_only = (strcmp(ctx->target_provider, "openalex") == 0);
        sreq.page = 1;
        sreq.per_page = ctx->max_cand_per_q;
        int req_t = (int)(rem_sec < ctx->per_req_timeout ? rem_sec : ctx->per_req_timeout);
        if (req_t > 8) req_t = 8;
        sreq.timeout_sec = req_t;

        StSearchResponse sr;
        int search_rc = st_academic_search(ctx->repo, &sreq, ctx->cancel_flag, &sr);
        if (search_rc == 0 && sr.count == 0 && use_oa_fulltext && !(ctx->cancel_flag && *ctx->cancel_flag)) {
            st_search_response_free(&sr);
            sreq.field = "all";
            search_rc = st_academic_search(ctx->repo, &sreq, ctx->cancel_flag, &sr);
        }

        pthread_mutex_lock(&ctx->lock);
        if (search_rc == 0) {
            for (size_t p = 0; p < sr.providers_searched_count; p++) cov_add_provider(ctx->cov, sr.providers_searched[p]);
            for (size_t w = 0; w < sr.warnings_count; w++) cov_add_warning(ctx->cov, sr.warnings[w]);
            if (sr.incomplete) ctx->cov->provider_incomplete = true;
            ctx->cov->candidates_discovered += sr.total_raw_candidates;

            if (sr.count > 0) {
                if (*ctx->all_cnt + sr.count > *ctx->all_cap) {
                    size_t next = (*ctx->all_cap == 0) ? 16 : *ctx->all_cap;
                    while (next < *ctx->all_cnt + sr.count) next *= 2;
                    StDiscoveredPaper *g = (StDiscoveredPaper *)realloc(*ctx->all_cands, next * sizeof(StDiscoveredPaper));
                    if (g) { *ctx->all_cands = g; *ctx->all_cap = next; }
                }
                if (*ctx->all_cnt + sr.count <= *ctx->all_cap) {
                    memcpy(*ctx->all_cands + *ctx->all_cnt, sr.papers, sr.count * sizeof(StDiscoveredPaper));
                    *ctx->all_cnt += sr.count;
                    free(sr.papers);
                    sr.papers = NULL;
                    sr.count = 0;
                }
            }
            st_search_response_free(&sr);
        } else {
            ctx->cov->provider_incomplete = true;
            cov_add_warning(ctx->cov, "External provider query failed.");
        }
        pthread_mutex_unlock(&ctx->lock);
    }
    return NULL;
}

typedef struct {
    StRepository *repo;
    StDiscoveredPaper *cands;
    size_t cand_cnt;
    int max_downloads;
    int max_attempts;
    long long deadline_ms;
    const volatile int *cancel_flag;
    StCoverageTracker *cov;
    char ***priority_docs;
    size_t *priority_cnt;
    size_t *priority_cap;
    pthread_mutex_t lock;
    size_t next_idx;
    int dl_attempted;
    int dl_succeeded;
} StRetrievePoolCtx;

static void *online_retrieve_worker(void *arg) {
    StRetrievePoolCtx *ctx = (StRetrievePoolCtx *)arg;
    for (;;) {
        if (ctx->cancel_flag && *ctx->cancel_flag) break;
        long long rem_sec = (ctx->deadline_ms - now_mono_ms()) / 1000LL;
        if (rem_sec <= 8) {
            pthread_mutex_lock(&ctx->lock);
            ctx->cov->provider_incomplete = true;
            cov_add_warning(ctx->cov, "Retrieval time budget reached; proceeding to comparison.");
            pthread_mutex_unlock(&ctx->lock);
            break;
        }

        pthread_mutex_lock(&ctx->lock);
        if (ctx->dl_succeeded >= ctx->max_downloads || ctx->dl_attempted >= ctx->max_attempts) {
            pthread_mutex_unlock(&ctx->lock);
            break;
        }
        size_t i = ctx->next_idx++;
        if (i >= ctx->cand_cnt) {
            pthread_mutex_unlock(&ctx->lock);
            break;
        }
        StDiscoveredPaper *cand = &ctx->cands[i];
        /* Reuse already-indexed relevant papers immediately without redundant downloads */
        if (cand->indexing_status && strcmp(cand->indexing_status, "indexed") == 0) {
            ctx->dl_succeeded++;
            ctx->cov->papers_retrieved++;
            ctx->cov->papers_already_indexed++;
            if (cand->local_paper_id) {
                add_priority_doc(ctx->priority_docs, ctx->priority_cnt, ctx->priority_cap, cand->local_paper_id);
            }
            pthread_mutex_unlock(&ctx->lock);
            continue;
        }
        if (!cand->full_text_available && !cand->pdf_url && !cand->arxiv_id && !cand->fulltext_xml_url) {
            ctx->cov->papers_inaccessible_or_failed++;
            pthread_mutex_unlock(&ctx->lock);
            continue;
        }
        pthread_mutex_unlock(&ctx->lock);

        /* Check negative download-failure cache (avoids retrying 403/dead URLs for 24h) */
        char df_key[80];
        build_dlfail_key(cand, df_key, sizeof(df_key));
        char *cached_fail = NULL;
        if (st_repo_ref_cache_get(ctx->repo, df_key, &cached_fail) == 0 && cached_fail) {
            free(cached_fail);
            pthread_mutex_lock(&ctx->lock);
            ctx->cov->papers_inaccessible_or_failed++;
            pthread_mutex_unlock(&ctx->lock);
            continue;
        }

        pthread_mutex_lock(&ctx->lock);
        if (ctx->dl_succeeded >= ctx->max_downloads || ctx->dl_attempted >= ctx->max_attempts) {
            pthread_mutex_unlock(&ctx->lock);
            break;
        }
        ctx->dl_attempted++;
        pthread_mutex_unlock(&ctx->lock);

        StRetrieveOutcome ro;
        int dl_t = (int)(rem_sec < 5 ? rem_sec : 5);
        if (dl_t < 3) dl_t = 3;
        int rc = st_retrieve_and_index_paper_ex(ctx->repo, cand, NULL, 0, true, 150, dl_t, ctx->cancel_flag, &ro);
        if (ro.cancelled) break;

        if (rc == 0 && ro.success) {
            pthread_mutex_lock(&ctx->lock);
            ctx->dl_succeeded++;
            ctx->cov->papers_retrieved++;
            add_priority_doc(ctx->priority_docs, ctx->priority_cnt, ctx->priority_cap, ro.paper_id);
            if (ro.was_already_indexed) ctx->cov->papers_already_indexed++;
            else ctx->cov->papers_newly_indexed++;
            pthread_mutex_unlock(&ctx->lock);
        } else {
            st_repo_ref_cache_put(ctx->repo, df_key, "{\"failed\":true}", 86400);
            pthread_mutex_lock(&ctx->lock);
            ctx->cov->papers_inaccessible_or_failed++;
            pthread_mutex_unlock(&ctx->lock);
        }
    }
    return NULL;
}

/* ============================================================================
 * 5. Core Unified / Online-Assisted Pipeline Executor
 * ============================================================================ */

static cJSON *execute_online_pipeline(
    StRepository *repo,
    const StParsedDoc *parsed,
    const char *submission_title,
    const StAnalysisConfig *analysis_cfg,
    const StOnlineAnalysisOptions *online_opts,
    const volatile int *cancel_flag,
    StProgressCb progress_cb,
    void *progress_ctx,
    bool *out_cancelled,
    bool *out_timed_out,
    char *err_buf,
    size_t err_sz
) {
    if (out_cancelled) *out_cancelled = false;
    if (out_timed_out) *out_timed_out = false;

    bool is_unified = (online_opts && online_opts->unified_mode);

    if (!is_unified && (!online_opts || !online_opts->consent_external_search)) {
        if (err_buf && err_sz > 0) {
            snprintf(err_buf, err_sz,
                     "Explicit user consent is required before sending extracted keywords or phrases "
                     "to external academic search providers.");
        }
        return NULL;
    }

    StOnlineConfig env_cfg;
    st_load_online_config(&env_cfg);

    bool enable_online = is_unified ? online_opts->enable_online_discovery : true;
    bool enable_ref_check = is_unified ? online_opts->enable_reference_check : false;
    bool enable_semantic = is_unified ? online_opts->enable_semantic : false;

    int def_q = is_unified ? 4 : env_cfg.max_queries;
    int max_queries = (online_opts && online_opts->max_queries > 0) ? online_opts->max_queries : def_q;
    if (max_queries < 1) max_queries = 1;
    if (max_queries > 10) max_queries = 10;

    int max_cand_per_q = (online_opts && online_opts->max_candidates_per_query > 0)
                             ? online_opts->max_candidates_per_query
                             : env_cfg.max_candidates_per_query;
    if (max_cand_per_q < 1) max_cand_per_q = 1;
    if (max_cand_per_q > 15) max_cand_per_q = 15;

    int def_dl = is_unified ? 5 : env_cfg.max_downloads;
    int max_downloads = (online_opts && online_opts->max_downloads > 0) ? online_opts->max_downloads : def_dl;
    if (max_downloads < 1) max_downloads = 1;
    if (max_downloads > 15) max_downloads = 15;

    int max_ref_dl = (online_opts && online_opts->max_ref_downloads > 0) ? online_opts->max_ref_downloads : 25;
    if (max_ref_dl > 50) max_ref_dl = 50;

    int def_to = is_unified ? 150 : env_cfg.online_timeout_sec;
    int timeout_sec = (online_opts && online_opts->timeout_sec > 0) ? online_opts->timeout_sec : def_to;
    if (timeout_sec < 5) timeout_sec = 5;
    if (timeout_sec > 300) timeout_sec = 300;

    long long start_ms = now_mono_ms();
    long long deadline_ms = start_ms + (long long)timeout_sec * 1000LL;
    long long stage_t0 = start_ms;

    StCoverageTracker cov;
    memset(&cov, 0, sizeof(cov));

    /* Stage 1: Processing document */
    if (progress_cb) {
        progress_cb(progress_ctx, "processing_document", "Processing document",
                    "Parsing document pages, excluding bibliography while preserving appendices, and extracting key phrases.",
                    6, &cov, NULL, 0);
    }

    StAnalysisConfig cfg = analysis_cfg ? *analysis_cfg : st_default_config();
    StTokenizedDoc qdoc;
    if (st_tokenize_parsed_doc(parsed, "submission", cfg.exclude_bibliography, cfg.exclude_quotes, &qdoc) != 0 ||
        qdoc.eligible_token_count == 0) {
        st_tokenized_doc_free(&qdoc);
        if (err_buf && err_sz > 0) snprintf(err_buf, err_sz, "No eligible words remain after normalization/exclusions.");
        return NULL;
    }

    if (cancel_flag && *cancel_flag) {
        st_tokenized_doc_free(&qdoc);
        if (out_cancelled) *out_cancelled = true;
        return NULL;
    }

    cov.timing_processing_ms = now_mono_ms() - stage_t0;

    char **cited_docs = NULL;
    size_t cited_cnt = 0, cited_cap = 0;
    char **priority_docs = NULL;
    size_t priority_cnt = 0, priority_cap = 0;

    /* Stage 2: Extract & Resolve References (Unified Workflow) */
    stage_t0 = now_mono_ms();
    cJSON *refs_cov_json = NULL;
    if (enable_ref_check) {
        /* Reserve ~55% of deadline for parallel reference extraction + resolution */
        long long ref_deadline = start_ms + (long long)((timeout_sec * 55) / 100) * 1000LL;
        refs_cov_json = resolve_and_retrieve_references(
            repo, &qdoc, enable_online, max_ref_dl, ref_deadline, cancel_flag,
            &cov, progress_cb, progress_ctx,
            &cited_docs, &cited_cnt, &cited_cap
        );
        for (size_t i = 0; i < cited_cnt; i++) {
            add_priority_doc(&priority_docs, &priority_cnt, &priority_cap, cited_docs[i]);
        }
    }
    cov.timing_references_ms = now_mono_ms() - stage_t0;

    if (cancel_flag && *cancel_flag) {
        cJSON_Delete(refs_cov_json);
        for (size_t i = 0; i < cited_cnt; i++) free(cited_docs[i]);
        free(cited_docs);
        for (size_t i = 0; i < priority_cnt; i++) free(priority_docs[i]);
        free(priority_docs);
        st_tokenized_doc_free(&qdoc);
        if (out_cancelled) *out_cancelled = true;
        return NULL;
    }

    /* Stage 3 & 4: Search Online Academic Databases for Additional Uncited Sources */
    char **queries = NULL;
    size_t query_cnt = 0;
    if (enable_online) {
        st_generate_search_queries(&qdoc, max_queries, &queries, &query_cnt);

        if (progress_cb) {
            char det[180];
            snprintf(det, sizeof(det), "Searching academic databases for uncited sources using %zu distinctive phrases.", query_cnt);
            progress_cb(progress_ctx, "searching_databases", "Searching online databases",
                        det, 54, &cov, queries, query_cnt);
        }

        stage_t0 = now_mono_ms();
        StDiscoveredPaper *all_cands = NULL;
        size_t all_cnt = 0, all_cap = 0;

        const char *target_provider = (online_opts && online_opts->provider_filter && online_opts->provider_filter[0])
                                          ? online_opts->provider_filter
                                          : "openalex";

        StSearchPoolCtx sctx;
        memset(&sctx, 0, sizeof(sctx));
        sctx.repo = repo;
        sctx.queries = queries;
        sctx.query_cnt = query_cnt;
        sctx.target_provider = target_provider;
        sctx.max_cand_per_q = max_cand_per_q;
        sctx.per_req_timeout = env_cfg.per_request_timeout_sec;
        sctx.deadline_ms = deadline_ms;
        sctx.cancel_flag = cancel_flag;
        sctx.cov = &cov;
        sctx.all_cands = &all_cands;
        sctx.all_cnt = &all_cnt;
        sctx.all_cap = &all_cap;
        pthread_mutex_init(&sctx.lock, NULL);

        size_t s_workers = query_cnt < 3 ? query_cnt : 3;
        if (s_workers <= 1) {
            online_search_worker(&sctx);
        } else {
            pthread_t stids[3];
            size_t sp = 0;
            for (size_t t = 0; t < s_workers; t++) {
                if (pthread_create(&stids[sp], NULL, online_search_worker, &sctx) == 0) sp++;
            }
            if (sp == 0) online_search_worker(&sctx);
            else {
                for (size_t t = 0; t < sp; t++) pthread_join(stids[t], NULL);
            }
        }
        pthread_mutex_destroy(&sctx.lock);
        cov.timing_online_search_ms = now_mono_ms() - stage_t0;

        if (cancel_flag && *cancel_flag) {
            for (size_t i = 0; i < all_cnt; i++) st_discovered_paper_free(&all_cands[i]);
            free(all_cands);
            cJSON_Delete(refs_cov_json);
            for (size_t i = 0; i < cited_cnt; i++) free(cited_docs[i]);
            free(cited_docs);
            for (size_t i = 0; i < priority_cnt; i++) free(priority_docs[i]);
            free(priority_docs);
            st_free_search_queries(queries, query_cnt);
            st_tokenized_doc_free(&qdoc);
            if (out_cancelled) *out_cancelled = true;
            return NULL;
        }

        all_cnt = st_deduplicate_candidates(all_cands, all_cnt);
        cov.unique_candidates = all_cnt;

        StWordFreqEntry *doc_kws = NULL;
        size_t doc_kw_cnt = 0;
        st_count_word_frequencies(qdoc.tokens, qdoc.token_count, true, 4, 25, &doc_kws, &doc_kw_cnt, NULL);
        for (size_t i = 0; i < all_cnt; i++) {
            all_cands[i].relevance_score = score_candidate_against_doc(&all_cands[i], doc_kws, doc_kw_cnt, queries, query_cnt);
        }
        st_word_freq_free(doc_kws, doc_kw_cnt);

        if (all_cnt > 1) {
            st_merge_sort(all_cands, all_cnt, sizeof(StDiscoveredPaper), cmp_ranked_cand, NULL);
        }

        if (progress_cb) {
            char det[180];
            snprintf(det, sizeof(det), "Retrieving accessible full text for top %zu uncited candidates in parallel (max %d downloads).",
                     all_cnt, max_downloads);
            progress_cb(progress_ctx, "retrieving_papers", "Retrieving full-text sources",
                        det, 64, &cov, queries, query_cnt);
        }

        stage_t0 = now_mono_ms();
        long long stage4_budget_ms = stage_t0 + 22000LL;
        StRetrievePoolCtx rctx;
        memset(&rctx, 0, sizeof(rctx));
        rctx.repo = repo;
        rctx.cands = all_cands;
        rctx.cand_cnt = all_cnt;
        rctx.max_downloads = max_downloads;
        rctx.max_attempts = max_downloads * 2;
        rctx.deadline_ms = (stage4_budget_ms < deadline_ms) ? stage4_budget_ms : deadline_ms;
        rctx.cancel_flag = cancel_flag;
        rctx.cov = &cov;
        rctx.priority_docs = &priority_docs;
        rctx.priority_cnt = &priority_cnt;
        rctx.priority_cap = &priority_cap;
        pthread_mutex_init(&rctx.lock, NULL);

        size_t r_workers = all_cnt < 3 ? all_cnt : 3;
        if (r_workers <= 1) {
            online_retrieve_worker(&rctx);
        } else {
            pthread_t rtids[3];
            size_t rp = 0;
            for (size_t t = 0; t < r_workers; t++) {
                if (pthread_create(&rtids[rp], NULL, online_retrieve_worker, &rctx) == 0) rp++;
            }
            if (rp == 0) online_retrieve_worker(&rctx);
            else {
                for (size_t t = 0; t < rp; t++) pthread_join(rtids[t], NULL);
            }
        }
        pthread_mutex_destroy(&rctx.lock);
        cov.timing_online_retrieve_ms = now_mono_ms() - stage_t0;

        for (size_t i = 0; i < all_cnt; i++) st_discovered_paper_free(&all_cands[i]);
        free(all_cands);
    }

    if (cancel_flag && *cancel_flag) {
        cJSON_Delete(refs_cov_json);
        for (size_t i = 0; i < cited_cnt; i++) free(cited_docs[i]);
        free(cited_docs);
        for (size_t i = 0; i < priority_cnt; i++) free(priority_docs[i]);
        free(priority_docs);
        st_free_search_queries(queries, query_cnt);
        st_tokenized_doc_free(&qdoc);
        if (out_cancelled) *out_cancelled = true;
        return NULL;
    }

    /* Stage 5: Hybrid Comparison (C17 Exact + Bounded LCS + Hybrid NLP Sequence Alignment + Semantic Embeddings) */
    if (progress_cb) {
        progress_cb(progress_ctx, "comparing_documents", "Comparing sources (hybrid engine)",
                    "Running rolling-hash exact matching, sequence alignment, and semantic embedding comparison.",
                    80, &cov, queries, query_cnt);
    }

    stage_t0 = now_mono_ms();
    st_repo_lock(repo);
    StInvertedIndex *transient = NULL;
    const StInvertedIndex *active_idx = st_repo_get_index(repo);
    if (cfg.k != st_repo_get_k(repo) || cfg.w != st_repo_get_w(repo)) {
        transient = st_repo_build_transient_index(repo, cfg.k, cfg.w);
        active_idx = transient;
    }

    StSimilarityResult analysis;
    int arc = st_analyze_document(&qdoc, active_idx, st_repo_doc_lookup_cb, repo, &cfg, &analysis);
    if (transient) st_index_destroy(transient);
    st_repo_unlock(repo);
    cov.timing_lexical_ms = now_mono_ms() - stage_t0;

    if (arc != 0) {
        cJSON_Delete(refs_cov_json);
        for (size_t i = 0; i < cited_cnt; i++) free(cited_docs[i]);
        free(cited_docs);
        for (size_t i = 0; i < priority_cnt; i++) free(priority_docs[i]);
        free(priority_docs);
        st_free_search_queries(queries, query_cnt);
        st_tokenized_doc_free(&qdoc);
        if (err_buf && err_sz > 0) snprintf(err_buf, err_sz, "Similarity comparison failed.");
        return NULL;
    }

    stage_t0 = now_mono_ms();
    StHybridEnrichment hyb;
    memset(&hyb, 0, sizeof(hyb));
    if (is_unified && !(cancel_flag && *cancel_flag)) {
        st_run_hybrid_nlp_enrichment(
            repo, &qdoc, &analysis,
            (const char *const *)cited_docs, cited_cnt,
            (const char *const *)priority_docs, priority_cnt,
            enable_semantic, 90, cancel_flag, &hyb
        );
    }
    cov.timing_hybrid_nlp_ms = now_mono_ms() - stage_t0;

    cov.papers_compared = analysis.total_indexed_docs;

    /* Stage 6: Generating Consolidated Report */
    if (progress_cb) {
        progress_cb(progress_ctx, "generating_report", "Generating consolidated report",
                    "Computing deduplicated similarity, citation attribution, reference coverage, and analytics.",
                    95, &cov, queries, query_cnt);
    }

    stage_t0 = now_mono_ms();
    cov.timing_report_ms = 0;
    cov.timing_total_ms = now_mono_ms() - start_ms;
    const char *mode_str = is_unified ? "unified" : "online_assisted";
    cJSON *cov_json = build_coverage_json(&cov, queries, query_cnt, mode_str);
    cJSON *report = st_create_and_save_report_v3(
        repo, submission_title, parsed->file_format, &qdoc, &analysis,
        mode_str, cov_json, refs_cov_json, hyb.semantic_review, hyb.semantic_matches
    );
    cov.timing_report_ms = now_mono_ms() - stage_t0;
    cov.timing_total_ms = now_mono_ms() - start_ms;

    cJSON_Delete(cov_json);
    cJSON_Delete(refs_cov_json);
    st_hybrid_enrichment_free(&hyb);
    st_similarity_result_free(&analysis);
    for (size_t i = 0; i < cited_cnt; i++) free(cited_docs[i]);
    free(cited_docs);
    for (size_t i = 0; i < priority_cnt; i++) free(priority_docs[i]);
    free(priority_docs);
    st_free_search_queries(queries, query_cnt);
    st_tokenized_doc_free(&qdoc);

    if (!report && err_buf && err_sz > 0) {
        snprintf(err_buf, err_sz, "Failed saving consolidated similarity report.");
    }
    return report;
}

cJSON *st_run_online_analysis_sync(
    StRepository *repo,
    const StParsedDoc *parsed,
    const char *submission_title,
    const StAnalysisConfig *analysis_cfg,
    const StOnlineAnalysisOptions *online_opts,
    const volatile int *cancel_flag,
    char *err_buf,
    size_t err_sz
) {
    return execute_online_pipeline(
        repo, parsed, submission_title, analysis_cfg, online_opts,
        cancel_flag, NULL, NULL, NULL, NULL, err_buf, err_sz
    );
}

cJSON *st_run_unified_analysis_sync(
    StRepository *repo,
    const StParsedDoc *parsed,
    const char *submission_title,
    const StAnalysisConfig *analysis_cfg,
    const StOnlineAnalysisOptions *online_opts,
    const volatile int *cancel_flag,
    char *err_buf,
    size_t err_sz
) {
    StOnlineAnalysisOptions uopts;
    if (online_opts) {
        uopts = *online_opts;
    } else {
        memset(&uopts, 0, sizeof(uopts));
        uopts.enable_online_discovery = true;
        uopts.enable_reference_check = true;
        uopts.enable_semantic = true;
    }
    uopts.unified_mode = true;
    uopts.consent_external_search = true;
    return execute_online_pipeline(
        repo, parsed, submission_title, analysis_cfg, &uopts,
        cancel_flag, NULL, NULL, NULL, NULL, err_buf, err_sz
    );
}

/* ============================================================================
 * 5. Non-Blocking Background Job Manager (pthreads)
 * ============================================================================ */

#define ST_MAX_ONLINE_JOBS 32

typedef struct {
    bool in_use;
    char job_id[48];
    char status[24];
    char stage[40];
    char stage_label[64];
    char stage_detail[256];
    int progress_percent;
    long long started_ms;
    long long finished_ms;
    volatile int cancel_flag;
    StCoverageTracker coverage;
    char **queries;
    size_t query_cnt;
    char report_id[64];
    char *report_json_str;
    char error[256];
    StRepository *repo;
    StParsedDoc parsed;
    char title[256];
    StAnalysisConfig analysis_cfg;
    StOnlineAnalysisOptions online_opts;
    char provider_filter_buf[32];
    pthread_t thread;
    bool thread_active;
} StOnlineJob;

static pthread_mutex_t g_jobs_lock = PTHREAD_MUTEX_INITIALIZER;
static StOnlineJob g_jobs[ST_MAX_ONLINE_JOBS];
static unsigned int g_job_seq = 0;

static void job_clear_data(StOnlineJob *j) {
    st_free_search_queries(j->queries, j->query_cnt);
    j->queries = NULL;
    j->query_cnt = 0;
    free(j->report_json_str);
    j->report_json_str = NULL;
    st_parsed_doc_free(&j->parsed);
}

static void job_progress_cb(
    void *ctx,
    const char *stage,
    const char *stage_label,
    const char *detail,
    int progress_pct,
    const StCoverageTracker *cov,
    char *const *queries,
    size_t query_cnt
) {
    StOnlineJob *j = (StOnlineJob *)ctx;
    pthread_mutex_lock(&g_jobs_lock);
    snprintf(j->stage, sizeof(j->stage), "%s", stage ? stage : "");
    snprintf(j->stage_label, sizeof(j->stage_label), "%s", stage_label ? stage_label : "");
    snprintf(j->stage_detail, sizeof(j->stage_detail), "%s", detail ? detail : "");
    j->progress_percent = progress_pct;
    if (cov) j->coverage = *cov;
    if (queries && query_cnt > 0 && j->query_cnt == 0) {
        j->queries = (char **)calloc(query_cnt, sizeof(char *));
        if (j->queries) {
            for (size_t i = 0; i < query_cnt; i++) j->queries[i] = st_strdup(queries[i]);
            j->query_cnt = query_cnt;
        }
    }
    pthread_mutex_unlock(&g_jobs_lock);
}

static void *online_job_worker(void *arg) {
    StOnlineJob *j = (StOnlineJob *)arg;

    pthread_mutex_lock(&g_jobs_lock);
    snprintf(j->status, sizeof(j->status), "running");
    pthread_mutex_unlock(&g_jobs_lock);

    bool cancelled = false, timed_out = false;
    char err[256] = {0};

    cJSON *report = execute_online_pipeline(
        j->repo,
        &j->parsed,
        j->title,
        &j->analysis_cfg,
        &j->online_opts,
        &j->cancel_flag,
        job_progress_cb,
        j,
        &cancelled,
        &timed_out,
        err,
        sizeof(err)
    );

    char *rep_str = report ? cJSON_PrintUnformatted(report) : NULL;
    const cJSON *rid_it = report ? cJSON_GetObjectItemCaseSensitive(report, "report_id") : NULL;
    char rid[64] = {0};
    if (cJSON_IsString(rid_it) && rid_it->valuestring) snprintf(rid, sizeof(rid), "%s", rid_it->valuestring);
    cJSON_Delete(report);

    pthread_mutex_lock(&g_jobs_lock);
    st_parsed_doc_free(&j->parsed);
    j->finished_ms = now_mono_ms();
    if (cancelled || j->cancel_flag) {
        snprintf(j->status, sizeof(j->status), "cancelled");
        snprintf(j->stage_detail, sizeof(j->stage_detail), "Analysis was cancelled by user.");
        free(rep_str);
    } else if (rep_str) {
        snprintf(j->status, sizeof(j->status), "completed");
        snprintf(j->stage, sizeof(j->stage), "completed");
        snprintf(j->stage_label, sizeof(j->stage_label), "Completed");
        snprintf(j->stage_detail, sizeof(j->stage_detail), "Consolidated report and analytics are ready.");
        j->progress_percent = 100;
        snprintf(j->report_id, sizeof(j->report_id), "%s", rid);
        j->report_json_str = rep_str;
    } else {
        snprintf(j->status, sizeof(j->status), timed_out ? "timed_out" : "failed");
        snprintf(j->error, sizeof(j->error), "%s", err[0] ? err : "Document analysis failed.");
        snprintf(j->stage_detail, sizeof(j->stage_detail), "%s", j->error);
    }
    j->thread_active = false;
    pthread_mutex_unlock(&g_jobs_lock);
    return NULL;
}

int st_online_job_start(
    StRepository *repo,
    StParsedDoc *parsed_take_ownership,
    const char *submission_title,
    const StAnalysisConfig *analysis_cfg,
    const StOnlineAnalysisOptions *online_opts,
    char *out_job_id,
    size_t out_job_id_sz,
    char *err_buf,
    size_t err_sz
) {
    if (!repo || !parsed_take_ownership || !online_opts) return -1;
    if (!online_opts->unified_mode && !online_opts->consent_external_search) {
        if (err_buf && err_sz > 0) {
            snprintf(err_buf, err_sz,
                     "Explicit consent is required before sending extracted keywords or phrases "
                     "to external academic search providers.");
        }
        return -1;
    }

    pthread_mutex_lock(&g_jobs_lock);
    int slot = -1;
    long long oldest_done = 0;
    for (int i = 0; i < ST_MAX_ONLINE_JOBS; i++) {
        if (!g_jobs[i].in_use) { slot = i; break; }
        if (!g_jobs[i].thread_active && (slot < 0 || g_jobs[i].finished_ms < oldest_done)) {
            slot = i;
            oldest_done = g_jobs[i].finished_ms;
        }
    }
    if (slot < 0) {
        pthread_mutex_unlock(&g_jobs_lock);
        if (err_buf && err_sz > 0) snprintf(err_buf, err_sz, "Too many concurrent analysis jobs running.");
        return -1;
    }

    StOnlineJob *j = &g_jobs[slot];
    if (j->in_use) job_clear_data(j);
    memset(j, 0, sizeof(*j));
    j->in_use = true;

    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    uint64_t r = ((uint64_t)ts.tv_sec << 16) ^ (uint64_t)ts.tv_nsec ^ (++g_job_seq);
    snprintf(j->job_id, sizeof(j->job_id), "job_%012" PRIx64, r & UINT64_C(0xFFFFFFFFFFFF));
    snprintf(j->status, sizeof(j->status), "queued");
    snprintf(j->stage, sizeof(j->stage), "processing_document");
    snprintf(j->stage_label, sizeof(j->stage_label), "Processing document");
    snprintf(j->stage_detail, sizeof(j->stage_detail), "Starting unified document analysis...");
    j->progress_percent = 2;
    j->started_ms = now_mono_ms();
    j->repo = repo;
    j->parsed = *parsed_take_ownership;
    memset(parsed_take_ownership, 0, sizeof(*parsed_take_ownership));
    snprintf(j->title, sizeof(j->title), "%s", submission_title ? submission_title : "Academic Submission");
    j->analysis_cfg = analysis_cfg ? *analysis_cfg : st_default_config();
    j->online_opts = *online_opts;
    if (online_opts->provider_filter && online_opts->provider_filter[0]) {
        snprintf(j->provider_filter_buf, sizeof(j->provider_filter_buf), "%s", online_opts->provider_filter);
        j->online_opts.provider_filter = j->provider_filter_buf;
    } else {
        j->online_opts.provider_filter = "openalex";
    }
    j->thread_active = true;

    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    int prc = pthread_create(&j->thread, &attr, online_job_worker, j);
    pthread_attr_destroy(&attr);

    if (prc != 0) {
        j->thread_active = false;
        job_clear_data(j);
        j->in_use = false;
        pthread_mutex_unlock(&g_jobs_lock);
        if (err_buf && err_sz > 0) snprintf(err_buf, err_sz, "Failed spawning background analysis worker thread.");
        return -1;
    }

    if (out_job_id && out_job_id_sz > 0) snprintf(out_job_id, out_job_id_sz, "%s", j->job_id);
    pthread_mutex_unlock(&g_jobs_lock);
    return 0;
}

cJSON *st_online_job_status_json(const char *job_id) {
    if (!job_id || !*job_id) return NULL;
    pthread_mutex_lock(&g_jobs_lock);
    StOnlineJob *j = NULL;
    for (int i = 0; i < ST_MAX_ONLINE_JOBS; i++) {
        if (g_jobs[i].in_use && strcmp(g_jobs[i].job_id, job_id) == 0) {
            j = &g_jobs[i];
            break;
        }
    }
    if (!j) {
        pthread_mutex_unlock(&g_jobs_lock);
        return NULL;
    }

    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "job_id", j->job_id);
    cJSON_AddStringToObject(o, "status", j->status);
    cJSON_AddStringToObject(o, "stage", j->stage);
    cJSON_AddStringToObject(o, "stage_label", j->stage_label);
    cJSON_AddStringToObject(o, "stage_detail", j->stage_detail);
    cJSON_AddNumberToObject(o, "progress_percent", j->progress_percent);
    long long end_t = j->finished_ms > 0 ? j->finished_ms : now_mono_ms();
    cJSON_AddNumberToObject(o, "elapsed_ms", (double)(end_t - j->started_ms));
    cJSON_AddItemToObject(o, "coverage",
                          build_coverage_json(&j->coverage, j->queries, j->query_cnt,
                                              j->online_opts.unified_mode ? "unified" : "online_assisted"));
    if (j->report_id[0]) cJSON_AddStringToObject(o, "report_id", j->report_id);
    else cJSON_AddNullToObject(o, "report_id");
    if (j->error[0]) cJSON_AddStringToObject(o, "error", j->error);
    else cJSON_AddNullToObject(o, "error");
    if (j->report_json_str) {
        cJSON *rep = cJSON_Parse(j->report_json_str);
        if (rep) cJSON_AddItemToObject(o, "report", rep);
    }

    pthread_mutex_unlock(&g_jobs_lock);
    return o;
}

bool st_online_job_cancel(const char *job_id) {
    if (!job_id || !*job_id) return false;
    pthread_mutex_lock(&g_jobs_lock);
    bool found = false;
    for (int i = 0; i < ST_MAX_ONLINE_JOBS; i++) {
        if (g_jobs[i].in_use && strcmp(g_jobs[i].job_id, job_id) == 0) {
            g_jobs[i].cancel_flag = 1;
            found = true;
            break;
        }
    }
    pthread_mutex_unlock(&g_jobs_lock);
    return found;
}

void st_online_jobs_shutdown(void) {
    pthread_mutex_lock(&g_jobs_lock);
    for (int i = 0; i < ST_MAX_ONLINE_JOBS; i++) {
        if (g_jobs[i].in_use && g_jobs[i].thread_active) {
            g_jobs[i].cancel_flag = 1;
        }
    }
    pthread_mutex_unlock(&g_jobs_lock);

    struct timespec ts = { 0, 50000000L };
    for (int wait = 0; wait < 40; wait++) {
        bool any = false;
        pthread_mutex_lock(&g_jobs_lock);
        for (int i = 0; i < ST_MAX_ONLINE_JOBS; i++) {
            if (g_jobs[i].in_use && g_jobs[i].thread_active) any = true;
        }
        pthread_mutex_unlock(&g_jobs_lock);
        if (!any) break;
        nanosleep(&ts, NULL);
    }

    pthread_mutex_lock(&g_jobs_lock);
    for (int i = 0; i < ST_MAX_ONLINE_JOBS; i++) {
        if (g_jobs[i].in_use && !g_jobs[i].thread_active) {
            job_clear_data(&g_jobs[i]);
            g_jobs[i].in_use = false;
        }
    }
    pthread_mutex_unlock(&g_jobs_lock);
}
