#define _POSIX_C_SOURCE 200809L

#include "st_online_analysis.h"
#include "st_academic_search.h"
#include "st_analytics.h"
#include "st_fulltext_retriever.h"
#include "st_http_client.h"
#include "st_merge_sort.h"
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
        /* Check word overlap: reject if >75% of words already appear in an earlier query */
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

/* Query keywords are limited to eligible body tokens. Bibliographic DOIs
 * are handled separately; excluded reference titles cannot dominate keywords. */
static void count_search_keywords(const StTokenizedDoc *doc, size_t top_n,
                                  StWordFreqEntry **out, size_t *count) {
    *out = NULL;
    *count = 0;
    if (!doc || doc->token_count == 0) return;
    StToken *eligible = malloc(doc->token_count * sizeof(*eligible));
    if (!eligible) return;
    size_t n = 0;
    for (size_t i = 0; i < doc->token_count; i++) {
        if (doc->tokens[i].eligible) eligible[n++] = doc->tokens[i];
    }
    st_count_word_frequencies(eligible, n, true, 4, top_n, out, count, NULL);
    free(eligible);
}

static bool query_is_doi(const char *query) {
    return query && strncmp(query, "10.", 3) == 0 && strchr(query, '/') != NULL;
}

/* Extract at most two distinct, short citation DOIs; never send bibliography
 * lines or the whole document. They consume the same bounded query budget. */
static size_t append_citation_dois(const StTokenizedDoc *doc, char **queries,
                                   size_t count, size_t limit) {
    if (!doc->full_text || limit < 4 || count >= limit - 2) return count;
    const char *text = doc->full_text;
    size_t len = doc->full_text_len;
    size_t added = 0;
    for (size_t i = 0; i + 7 < len && added < 2 && count < limit - 2; i++) {
        if (text[i] != '1' || text[i+1] != '0' || text[i+2] != '.') continue;
        if (i > 0 && isalnum((unsigned char)text[i-1])) continue;
        size_t j = i + 3;
        while (j < len && isdigit((unsigned char)text[j]) && j - i <= 13) j++;
        size_t digits = j - i - 3;
        if (digits < 4 || digits > 9 || j >= len || text[j] != '/') continue;
        size_t suffix = ++j;
        while (j < len && j - i < 120) {
            unsigned char c = (unsigned char)text[j];
            if (!isalnum(c) && c != '.' && c != '-' && c != '_' && c != '/') break;
            j++;
        }
        while (j > suffix && text[j-1] == '.') j--;
        if (j <= suffix || j - i >= 120) continue;
        char doi[120];
        memcpy(doi, text + i, j - i);
        doi[j-i] = '\0';
        bool duplicate = false;
        for (size_t k = 0; k < count; k++) {
            if (strcasecmp(queries[k], doi) == 0) duplicate = true;
        }
        if (!duplicate) {
            char *copy = st_strdup(doi);
            if (!copy) break;
            queries[count++] = copy;
            added++;
        }
        i = j - 1;
    }
    return count;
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

    int limit = max_queries > 0 ? max_queries : 6;
    if (limit > 8) limit = 8;

    char **queries = (char **)calloc((size_t)limit, sizeof(char *));
    if (!queries) return -1;
    size_t qcnt = 0;

    /* Extract top informative keywords using our C separate-chaining hash table + Merge Sort */
    StWordFreqEntry *kws = NULL;
    size_t kw_cnt = 0;
    count_search_keywords(qdoc, 20, &kws, &kw_cnt);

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

    qcnt = append_citation_dois(qdoc, queries, qcnt, (size_t)limit);

    /* Remaining queries: Distinctive passage-based multiword phrases across positional bands.
     * Slide a 10-token window across eligible tokens, score each passage window by informative
     * non-stopword density + longer technical word specificity, sort via st_merge_sort,
     * and pick non-overlapping high-specificity phrases from distinct parts of the document.
     */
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
                    /* Favor longer domain-specific terms (higher IDF); mild boost for repeated topic terms */
                    double term_w = (wl >= 9) ? 4.0 : (wl >= 7 ? 2.6 : (wl >= 5 ? 1.4 : 0.6));
                    for (size_t k = 0; k < kw_cnt; k++) {
                        if (strcmp(kws[k].word, w) == 0) {
                            /* Moderate frequency (2..4) signals core technical term without rewarding generic filler */
                            if (kws[k].count >= 2 && kws[k].count <= 4) term_w += 1.2;
                            break;
                        }
                    }
                    score += term_w;
                }
                /* Keep distinctive phrase concise (up to 5 content words) for OpenAlex fulltext.search recall */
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

        /* If we still have room and skipped some due to spacing, relax spacing */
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
    /* Bonus for matching multiple terms from any distinctive passage query */
    for (size_t q = 0; q < query_cnt; q++) {
        const char *p = queries[q];
        if (query_is_doi(p)) {
            if (cand->doi && strcasecmp(cand->doi, p) == 0) score += 100.0;
            continue;
        }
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

    if (cand->full_text_available || cand->arxiv_id || cand->pdf_url) score += 2.5;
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
 * 3. Progress & Coverage Tracking Struct + Core Pipeline Executor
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
    size_t indexed_papers_at_start;
    size_t papers_inaccessible_or_failed;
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
    size_t query_cnt
) {
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "analysis_mode", "online_assisted");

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
    cJSON_AddNumberToObject(o, "indexed_papers_at_start", (double)cov->indexed_papers_at_start);
    cJSON_AddNumberToObject(o, "papers_inaccessible_or_failed", (double)cov->papers_inaccessible_or_failed);
    cJSON_AddBoolToObject(o, "provider_search_incomplete", cov->provider_incomplete);

    cJSON *warr = cJSON_AddArrayToObject(o, "provider_warnings");
    for (size_t i = 0; i < cov->warnings_count; i++) {
        cJSON_AddItemToArray(warr, cJSON_CreateString(cov->warnings[i]));
    }

    cJSON_AddStringToObject(
        o, "transparency_note",
        "Similarity results apply strictly to the full-text documents actually compared in the local "
        "repository plus newly indexed open-access papers. A paper appearing in an external catalog does "
        "not mean its full text was retrieved or analyzed. ScholarTrace does not claim exhaustive "
        "internet-wide coverage or guaranteed plagiarism detection."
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

    if (!online_opts || !online_opts->consent_external_search) {
        if (err_buf && err_sz > 0) {
            snprintf(err_buf, err_sz,
                     "Explicit user consent is required before sending extracted keywords, phrases or citation DOIs "
                     "to external academic search providers.");
        }
        return NULL;
    }

    StOnlineConfig env_cfg;
    st_load_online_config(&env_cfg);

    int max_queries = online_opts->max_queries > 0 ? online_opts->max_queries : env_cfg.max_queries;
    if (max_queries < 1) max_queries = 1;
    if (max_queries > 8) max_queries = 8;

    int max_cand_per_q = online_opts->max_candidates_per_query > 0
                             ? online_opts->max_candidates_per_query
                             : env_cfg.max_candidates_per_query;
    if (max_cand_per_q < 1) max_cand_per_q = 1;
    if (max_cand_per_q > 15) max_cand_per_q = 15;

    int max_downloads = online_opts->max_downloads > 0 ? online_opts->max_downloads : env_cfg.max_downloads;
    if (max_downloads < 1) max_downloads = 1;
    if (max_downloads > 12) max_downloads = 12;

    int timeout_sec = online_opts->timeout_sec > 0 ? online_opts->timeout_sec : env_cfg.online_timeout_sec;
    if (timeout_sec < 5) timeout_sec = 5;
    if (timeout_sec > 180) timeout_sec = 180;

    long long start_ms = now_mono_ms();
    long long deadline_ms = start_ms + (long long)timeout_sec * 1000LL;
    /* Leave time for full-text retrieval instead of exhausting the entire
       online budget on metadata searches. */
    long long search_deadline_ms = start_ms + (long long)timeout_sec * 500LL;

    StCoverageTracker cov;
    memset(&cov, 0, sizeof(cov));
    st_repo_lock(repo);
    cov.indexed_papers_at_start = st_index_document_count(st_repo_get_index(repo));
    st_repo_unlock(repo);
    if (cov.indexed_papers_at_start < 10) {
        cov_add_warning(&cov, "Very small local corpus: confirm that the intended SQLite database is loaded.");
    }

    /* Stage 1: Processing document */
    if (progress_cb) {
        progress_cb(progress_ctx, "processing_document", "Processing document",
                    "Tokenizing document and extracting informative keywords and distinctive phrases.",
                    8, &cov, NULL, 0);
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

    char **queries = NULL;
    size_t query_cnt = 0;
    st_generate_search_queries(&qdoc, max_queries, &queries, &query_cnt);

    /* Stage 2: Searching academic databases */
    if (progress_cb) {
        char det[160];
        snprintf(det, sizeof(det), "Searching academic catalogs using %zu extracted keyword & passage queries.", query_cnt);
        progress_cb(progress_ctx, "searching_databases", "Searching academic databases",
                    det, 22, &cov, queries, query_cnt);
    }

    StDiscoveredPaper *all_cands = NULL;
    size_t all_cnt = 0, all_cap = 0;

    for (size_t q = 0; q < query_cnt; q++) {
        if (cancel_flag && *cancel_flag) {
            for (size_t i = 0; i < all_cnt; i++) st_discovered_paper_free(&all_cands[i]);
            free(all_cands);
            st_free_search_queries(queries, query_cnt);
            st_tokenized_doc_free(&qdoc);
            if (out_cancelled) *out_cancelled = true;
            return NULL;
        }

        long long rem_sec = (search_deadline_ms - now_mono_ms()) / 1000LL;
        if (rem_sec <= 2) {
            cov.provider_incomplete = true;
            cov_add_warning(&cov, "Search time budget reached; continuing with candidates discovered so far.");
            break;
        }

        const char *filter = (online_opts->provider_filter && online_opts->provider_filter[0])
                                 ? online_opts->provider_filter : "auto";
        bool automatic = strcmp(filter, "auto") == 0;
        bool by_doi = query_is_doi(queries[q]);
        const char *target_provider = automatic
            ? (!by_doi && q > 0 && q % 3 == 0 && env_cfg.europe_pmc_enabled ? "europe_pmc" : "openalex")
            : filter;
        bool use_oa_fulltext = !by_doi && strcmp(target_provider, "openalex") == 0 && q > 0;

        StSearchRequest sreq;
        memset(&sreq, 0, sizeof(sreq));
        sreq.query = queries[q];
        sreq.field = by_doi ? "doi" : (use_oa_fulltext ? "fulltext" : "all");
        sreq.provider = target_provider;
        sreq.sort = "relevance";
        sreq.open_access_only = !by_doi && (strcmp(target_provider, "openalex") == 0 || strcmp(target_provider, "europe_pmc") == 0);
        sreq.page = 1;
        sreq.per_page = by_doi ? 1 : max_cand_per_q;
        sreq.timeout_sec = (int)(rem_sec < env_cfg.per_request_timeout_sec ? rem_sec : env_cfg.per_request_timeout_sec);

        StSearchResponse sr;
        int search_rc = st_academic_search(repo, &sreq, cancel_flag, &sr);
        /* Fallback to OpenAlex general search if remote fulltext.search returns 0 hits for a phrase */
        if (search_rc == 0 && sr.count == 0 && !(cancel_flag && *cancel_flag)) {
            /* Preserve diagnostics from every attempt, even when retrying. */
            for (size_t p = 0; p < sr.providers_searched_count; p++) cov_add_provider(&cov, sr.providers_searched[p]);
            for (size_t w = 0; w < sr.warnings_count; w++) cov_add_warning(&cov, sr.warnings[w]);
            if (sr.incomplete) cov.provider_incomplete = true;
            long long retry_sec = (search_deadline_ms - now_mono_ms()) / 1000LL;
            if (retry_sec > 2 && (use_oa_fulltext || automatic)) {
                if (automatic && (by_doi || !use_oa_fulltext)) {
                    sreq.provider = strcmp(target_provider, "openalex") == 0
                        ? (by_doi ? "crossref" : (env_cfg.europe_pmc_enabled ? "europe_pmc" : "arxiv"))
                        : "openalex";
                }
                sreq.field = by_doi ? "doi" : "all";
                sreq.timeout_sec = (int)(retry_sec < env_cfg.per_request_timeout_sec ? retry_sec : env_cfg.per_request_timeout_sec);
                st_search_response_free(&sr);
                search_rc = st_academic_search(repo, &sreq, cancel_flag, &sr);
            }
        }
        if (search_rc == 0) {
            for (size_t p = 0; p < sr.providers_searched_count; p++) cov_add_provider(&cov, sr.providers_searched[p]);
            for (size_t w = 0; w < sr.warnings_count; w++) cov_add_warning(&cov, sr.warnings[w]);
            if (sr.incomplete) cov.provider_incomplete = true;
            cov.candidates_discovered += sr.total_raw_candidates;

            if (sr.count > 0) {
                if (all_cnt + sr.count > all_cap) {
                    size_t next = (all_cap == 0) ? 16 : all_cap;
                    while (next < all_cnt + sr.count) next *= 2;
                    StDiscoveredPaper *g = (StDiscoveredPaper *)realloc(all_cands, next * sizeof(StDiscoveredPaper));
                    if (g) {
                        all_cands = g;
                        all_cap = next;
                    }
                }
                if (all_cnt + sr.count <= all_cap) {
                    memcpy(all_cands + all_cnt, sr.papers, sr.count * sizeof(StDiscoveredPaper));
                    all_cnt += sr.count;
                    free(sr.papers);
                    sr.papers = NULL;
                    sr.count = 0;
                }
            }
            st_search_response_free(&sr);
        } else {
            cov.provider_incomplete = true;
            cov_add_warning(&cov, "External provider query failed.");
        }

        if (progress_cb) {
            int pct = 22 + (int)(((q + 1) * 18) / (query_cnt > 0 ? query_cnt : 1));
            char det[160];
            snprintf(det, sizeof(det), "Completed query %zu of %zu (%zu raw candidates found).",
                     q + 1, query_cnt, cov.candidates_discovered);
            progress_cb(progress_ctx, "searching_databases", "Searching academic databases",
                        det, pct, &cov, queries, query_cnt);
        }
    }

    /* Deduplicate & rank candidates by relevance to submitted document */
    all_cnt = st_deduplicate_candidates(all_cands, all_cnt);
    cov.unique_candidates = all_cnt;

    StWordFreqEntry *doc_kws = NULL;
    size_t doc_kw_cnt = 0;
    count_search_keywords(&qdoc, 25, &doc_kws, &doc_kw_cnt);

    for (size_t i = 0; i < all_cnt; i++) {
        all_cands[i].relevance_score = score_candidate_against_doc(&all_cands[i], doc_kws, doc_kw_cnt, queries, query_cnt);
    }
    st_word_freq_free(doc_kws, doc_kw_cnt);

    if (all_cnt > 1) {
        st_merge_sort(all_cands, all_cnt, sizeof(StDiscoveredPaper), cmp_ranked_cand, NULL);
    }

    /* Stage 3 & 4: Retrieving candidate papers + Indexing available full text */
    if (progress_cb) {
        char det[160];
        snprintf(det, sizeof(det), "Evaluating top %zu unique candidates for legally accessible full text (max %d downloads).",
                 all_cnt, max_downloads);
        progress_cb(progress_ctx, "retrieving_papers", "Retrieving candidate papers",
                    det, 45, &cov, queries, query_cnt);
    }

    int downloads_attempted = 0;
    int downloads_succeeded = 0;
    int max_attempts = max_downloads * 3;
    for (size_t i = 0; i < all_cnt && downloads_succeeded < max_downloads && downloads_attempted < max_attempts; i++) {
        if (cancel_flag && *cancel_flag) {
            for (size_t j = 0; j < all_cnt; j++) st_discovered_paper_free(&all_cands[j]);
            free(all_cands);
            st_free_search_queries(queries, query_cnt);
            st_tokenized_doc_free(&qdoc);
            if (out_cancelled) *out_cancelled = true;
            return NULL;
        }

        long long rem_sec = (deadline_ms - now_mono_ms()) / 1000LL;
        if (rem_sec <= 2) {
            cov.provider_incomplete = true;
            cov_add_warning(&cov, "Retrieval time budget reached; proceeding to compare indexed papers.");
            break;
        }

        /* If candidate is already locally indexed, count as cache hit without using a download slot */
        if (all_cands[i].indexing_status && strcmp(all_cands[i].indexing_status, "indexed") == 0) {
            cov.papers_retrieved++;
            cov.papers_already_indexed++;
            continue;
        }

        /* Skip closed/non-OA papers that have neither PDF URL nor arXiv ID nor DOI */
        if (!all_cands[i].full_text_available && !all_cands[i].pdf_url &&
            !all_cands[i].arxiv_id && !all_cands[i].doi && !all_cands[i].fulltext_xml_url &&
            !all_cands[i].inline_full_text) {
            cov.papers_inaccessible_or_failed++;
            continue;
        }

        downloads_attempted++;
        if (progress_cb) {
            char det[220];
            snprintf(det, sizeof(det), "Retrieval attempt %d/%d: %.120s",
                     downloads_attempted, max_attempts, all_cands[i].title ? all_cands[i].title : "Paper");
            int pct = 45 + (downloads_attempted * 20) / max_attempts;
            if (pct > 65) pct = 65;
            progress_cb(progress_ctx, "retrieving_papers", "Retrieving candidate papers",
                        det, pct, &cov, queries, query_cnt);
        }

        StRetrieveOutcome ro;
        int dl_t = (int)(rem_sec < env_cfg.per_request_timeout_sec ? rem_sec : env_cfg.per_request_timeout_sec);
        int rc = st_retrieve_and_index_paper(repo, &all_cands[i], dl_t, cancel_flag, &ro);
        if (ro.cancelled) {
            for (size_t j = 0; j < all_cnt; j++) st_discovered_paper_free(&all_cands[j]);
            free(all_cands);
            st_free_search_queries(queries, query_cnt);
            st_tokenized_doc_free(&qdoc);
            if (out_cancelled) *out_cancelled = true;
            return NULL;
        }

        if (rc == 0 && ro.success) {
            downloads_succeeded++;
            cov.papers_retrieved++;
            if (ro.was_already_indexed) {
                cov.papers_already_indexed++;
            } else {
                cov.papers_newly_indexed++;
                if (progress_cb) {
                    char det[220];
                    snprintf(det, sizeof(det), "Indexed full text (%zu new): %.120s",
                             cov.papers_newly_indexed, all_cands[i].title ? all_cands[i].title : "Paper");
                    int pct = 65 + (int)((cov.papers_newly_indexed * 15) / (size_t)(max_downloads > 0 ? max_downloads : 1));
                    if (pct > 80) pct = 80;
                    progress_cb(progress_ctx, "indexing_full_text", "Indexing available full text",
                                det, pct, &cov, queries, query_cnt);
                }
            }
        } else {
            cov.papers_inaccessible_or_failed++;
        }
    }

    for (size_t i = 0; i < all_cnt; i++) st_discovered_paper_free(&all_cands[i]);
    free(all_cands);

    if (cancel_flag && *cancel_flag) {
        st_free_search_queries(queries, query_cnt);
        st_tokenized_doc_free(&qdoc);
        if (out_cancelled) *out_cancelled = true;
        return NULL;
    }

    /* Stage 5: Comparing documents (exact same C17 DSA engine against local + newly indexed full-text papers) */
    if (progress_cb) {
        progress_cb(progress_ctx, "comparing_documents", "Comparing documents",
                    "Running rolling hash, winnowing, inverted index lookup, passage verification, and LCS.",
                    84, &cov, queries, query_cnt);
    }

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

    if (arc != 0) {
        st_free_search_queries(queries, query_cnt);
        st_tokenized_doc_free(&qdoc);
        if (err_buf && err_sz > 0) snprintf(err_buf, err_sz, "Similarity comparison failed.");
        return NULL;
    }

    cov.papers_compared = analysis.total_indexed_docs;

    /* Stage 6: Generating report */
    if (progress_cb) {
        progress_cb(progress_ctx, "generating_report", "Generating report",
                    "Computing similarity analytics, document metrics, and coverage transparency report.",
                    95, &cov, queries, query_cnt);
    }

    cJSON *cov_json = build_coverage_json(&cov, queries, query_cnt);
    cJSON *report = st_create_and_save_report_ex(
        repo, submission_title, parsed->file_format, &qdoc, &analysis, "online_assisted", cov_json
    );
    cJSON_Delete(cov_json);
    st_similarity_result_free(&analysis);
    st_free_search_queries(queries, query_cnt);
    st_tokenized_doc_free(&qdoc);

    if (!report && err_buf && err_sz > 0) {
        snprintf(err_buf, err_sz, "Failed saving online-assisted similarity report.");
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

/* ============================================================================
 * 4. Non-Blocking Background Job Manager (pthreads)
 * ============================================================================ */

#define ST_MAX_ONLINE_JOBS 32

typedef struct {
    bool in_use;
    char job_id[48];
    char status[24];       /* queued | running | completed | cancelled | failed | timed_out */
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
    /* Inputs owned by worker thread until freed */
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
        snprintf(j->stage_detail, sizeof(j->stage_detail), "Similarity report and analytics are ready.");
        j->progress_percent = 100;
        snprintf(j->report_id, sizeof(j->report_id), "%s", rid);
        j->report_json_str = rep_str;
    } else {
        snprintf(j->status, sizeof(j->status), timed_out ? "timed_out" : "failed");
        snprintf(j->error, sizeof(j->error), "%s", err[0] ? err : "Online-assisted analysis failed.");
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
    if (!online_opts->consent_external_search) {
        if (err_buf && err_sz > 0) {
            snprintf(err_buf, err_sz,
                     "Explicit consent is required before sending extracted keywords, phrases or citation DOIs "
                     "to external academic search providers.");
        }
        return -1;
    }

    pthread_mutex_lock(&g_jobs_lock);
    /* Find a free or oldest completed slot */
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
        if (err_buf && err_sz > 0) snprintf(err_buf, err_sz, "Too many concurrent online analysis jobs running.");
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
    snprintf(j->stage_detail, sizeof(j->stage_detail), "Starting online-assisted analysis...");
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
        j->online_opts.provider_filter = "auto";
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
    cJSON_AddItemToObject(o, "coverage", build_coverage_json(&j->coverage, j->queries, j->query_cnt));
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

    /* Wait briefly for detached workers to observe cancel_flag and exit cleanly */
    struct timespec ts = { 0, 50000000L }; /* 50 ms */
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
