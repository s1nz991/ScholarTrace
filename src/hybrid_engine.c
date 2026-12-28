#define _POSIX_C_SOURCE 200809L

#include "st_hybrid_engine.h"
#include "st_intervals.h"
#include "st_merge_sort.h"
#include "st_passage_matcher.h"
#include "st_tokenizer.h"

#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#ifdef _WIN32
#include <io.h>
#include <process.h>
#include <windows.h>
#else
#include <signal.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

void st_hybrid_enrichment_free(StHybridEnrichment *enr) {
    if (!enr) return;
    if (enr->semantic_review) cJSON_Delete(enr->semantic_review);
    if (enr->semantic_matches) cJSON_Delete(enr->semantic_matches);
    memset(enr, 0, sizeof(*enr));
}

#ifndef _WIN32
static long long mono_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000LL + (long long)(ts.tv_nsec / 1000000L);
}
#endif

static double safe_pct(size_t num, size_t den) {
    if (den == 0) return 0.0;
    double raw = ((double)num / (double)den) * 100.0;
    if (raw < 0.0) raw = 0.0;
    if (raw > 100.0) raw = 100.0;
    return floor(raw * 100.0 + 0.5) / 100.0;
}

/* Locate usable Python executable:
 * 1. SCHOLARTRACE_PYTHON env var
 * 2. ./.semantic-venv/bin/python (or .semantic-venv\Scripts\python.exe on Windows)
 * 3. python3 (or python on Windows) on PATH
 */
static void resolve_python_bin(char *out_buf, size_t out_sz) {
    const char *env_py = getenv("SCHOLARTRACE_PYTHON");
    struct stat st;
#ifdef _WIN32
    if (env_py && *env_py && stat(env_py, &st) == 0 && _access(env_py, 0) == 0) {
        snprintf(out_buf, out_sz, "%s", env_py);
        return;
    }
    const char *venv_py = ".semantic-venv\\Scripts\\python.exe";
    if (stat(venv_py, &st) == 0 && _access(venv_py, 0) == 0) {
        snprintf(out_buf, out_sz, "%s", venv_py);
        return;
    }
    snprintf(out_buf, out_sz, "python");
#else
    if (env_py && *env_py && stat(env_py, &st) == 0 && access(env_py, X_OK) == 0) {
        snprintf(out_buf, out_sz, "%s", env_py);
        return;
    }
    const char *venv_py = ".semantic-venv/bin/python";
    if (stat(venv_py, &st) == 0 && access(venv_py, X_OK) == 0) {
        snprintf(out_buf, out_sz, "%s", venv_py);
        return;
    }
    snprintf(out_buf, out_sz, "python3");
#endif
}

static bool resolve_script_path(char *out_buf, size_t out_sz) {
    struct stat st;
    if (stat("scripts/hybrid_nlp_engine.py", &st) == 0) {
        snprintf(out_buf, out_sz, "scripts/hybrid_nlp_engine.py");
        return true;
    }
    return false;
}

static size_t find_token_index_for_char(const StTokenizedDoc *doc, size_t char_off, bool is_end) {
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

static int cmp_src_rank(const void *a, const void *b, void *ctx) {
    (void)ctx;
    const StSourceSimilarity *sa = (const StSourceSimilarity *)a;
    const StSourceSimilarity *sb = (const StSourceSimilarity *)b;
    if (sa->total_matched_tokens > sb->total_matched_tokens) return -1;
    if (sa->total_matched_tokens < sb->total_matched_tokens) return 1;
    if (sa->exact_matched_tokens > sb->exact_matched_tokens) return -1;
    if (sa->exact_matched_tokens < sb->exact_matched_tokens) return 1;
    return strcmp(sa->doc_id, sb->doc_id);
}

static int cmp_passage_pos(const void *a, const void *b, void *ctx) {
    (void)ctx;
    const StMatchedPassage *pa = (const StMatchedPassage *)a;
    const StMatchedPassage *pb = (const StMatchedPassage *)b;
    if (pa->query_start_token < pb->query_start_token) return -1;
    if (pa->query_start_token > pb->query_start_token) return 1;
    if (pa->match_type < pb->match_type) return -1;
    if (pa->match_type > pb->match_type) return 1;
    return strcmp(pa->doc_id, pb->doc_id);
}

static void recompute_analysis_totals(
    const StTokenizedDoc *query_doc,
    StSimilarityResult *analysis
) {
    if (!query_doc || !analysis) return;

    /* Collect all distinct doc_ids appearing in analysis->all_passages */
    char **doc_ids = NULL;
    size_t doc_cnt = 0;
    for (size_t i = 0; i < analysis->all_passage_count; i++) {
        const char *did = analysis->all_passages[i].doc_id;
        bool seen = false;
        for (size_t j = 0; j < doc_cnt; j++) {
            if (strcmp(doc_ids[j], did) == 0) { seen = true; break; }
        }
        if (!seen) {
            char **g = (char **)realloc(doc_ids, (doc_cnt + 1) * sizeof(char *));
            if (g) { doc_ids = g; doc_ids[doc_cnt++] = st_strdup(did); }
        }
    }

    /* Rebuild global exact intervals & approx positions + per-source stats */
    StInterval *g_exact = NULL;
    size_t g_exact_cnt = 0, g_exact_cap = 0;
    size_t *g_approx = NULL;
    size_t g_approx_cnt = 0, g_approx_cap = 0;

    for (size_t i = 0; i < analysis->ranked_source_count; i++) {
        free(analysis->ranked_sources[i].doc_id);
        free(analysis->ranked_sources[i].exact_intervals);
    }
    free(analysis->ranked_sources);
    analysis->ranked_sources = NULL;
    analysis->ranked_source_count = 0;

    StSourceSimilarity *new_srcs = doc_cnt > 0 ? (StSourceSimilarity *)calloc(doc_cnt, sizeof(StSourceSimilarity)) : NULL;
    size_t new_src_cnt = 0;

    for (size_t d = 0; d < doc_cnt; d++) {
        const char *did = doc_ids[d];
        StInterval *s_ivs = NULL;
        size_t s_iv_cnt = 0, s_iv_cap = 0;
        size_t *s_app = NULL;
        size_t s_app_cnt = 0, s_app_cap = 0;
        size_t ep_cnt = 0, mp_cnt = 0;

        for (size_t i = 0; i < analysis->all_passage_count; i++) {
            const StMatchedPassage *p = &analysis->all_passages[i];
            if (strcmp(p->doc_id, did) != 0) continue;
            if (p->match_type == ST_MATCH_EXACT) {
                ep_cnt++;
                if (s_iv_cnt == s_iv_cap) {
                    s_iv_cap = s_iv_cap ? s_iv_cap * 2 : 8;
                    s_ivs = (StInterval *)realloc(s_ivs, s_iv_cap * sizeof(StInterval));
                }
                s_ivs[s_iv_cnt].start = p->query_start_token;
                s_ivs[s_iv_cnt].end = p->query_end_token;
                s_iv_cnt++;
            } else {
                mp_cnt++;
                size_t add_n = p->aligned_count;
                if (add_n > 0 && p->aligned_query_positions) {
                    if (s_app_cnt + add_n > s_app_cap) {
                        size_t nc = s_app_cap ? s_app_cap : 32;
                        while (nc < s_app_cnt + add_n) nc *= 2;
                        s_app = (size_t *)realloc(s_app, nc * sizeof(size_t));
                        s_app_cap = nc;
                    }
                    memcpy(s_app + s_app_cnt, p->aligned_query_positions, add_n * sizeof(size_t));
                    s_app_cnt += add_n;
                }
            }
        }

        StInterval *merged_s = NULL;
        size_t merged_s_cnt = 0;
        size_t u_ex = 0, u_ap = 0;
        st_compute_coverage(s_ivs, s_iv_cnt, s_app, s_app_cnt,
                            query_doc->tokens, query_doc->token_count,
                            &merged_s, &merged_s_cnt, NULL, NULL, &u_ex, &u_ap);
        free(s_ivs);

        if (u_ex + u_ap > 0 && new_srcs) {
            if (merged_s_cnt > 0) {
                if (g_exact_cnt + merged_s_cnt > g_exact_cap) {
                    size_t nc = g_exact_cap ? g_exact_cap : 32;
                    while (nc < g_exact_cnt + merged_s_cnt) nc *= 2;
                    g_exact = (StInterval *)realloc(g_exact, nc * sizeof(StInterval));
                    g_exact_cap = nc;
                }
                memcpy(g_exact + g_exact_cnt, merged_s, merged_s_cnt * sizeof(StInterval));
                g_exact_cnt += merged_s_cnt;
            }
            if (s_app_cnt > 0) {
                if (g_approx_cnt + s_app_cnt > g_approx_cap) {
                    size_t nc = g_approx_cap ? g_approx_cap : 64;
                    while (nc < g_approx_cnt + s_app_cnt) nc *= 2;
                    g_approx = (size_t *)realloc(g_approx, nc * sizeof(size_t));
                    g_approx_cap = nc;
                }
                memcpy(g_approx + g_approx_cnt, s_app, s_app_cnt * sizeof(size_t));
                g_approx_cnt += s_app_cnt;
            }

            StSourceSimilarity *ss = &new_srcs[new_src_cnt++];
            ss->doc_id = st_strdup(did);
            ss->exact_matched_tokens = u_ex;
            ss->additional_approx_tokens = u_ap;
            ss->total_matched_tokens = u_ex + u_ap;
            ss->exact_similarity_percent = safe_pct(u_ex, query_doc->eligible_token_count);
            ss->additional_approx_percent = safe_pct(u_ap, query_doc->eligible_token_count);
            ss->total_similarity_percent = safe_pct(u_ex + u_ap, query_doc->eligible_token_count);
            ss->exact_passage_count = ep_cnt;
            ss->modified_passage_count = mp_cnt;
            ss->exact_intervals = merged_s;
            ss->exact_interval_count = merged_s_cnt;
        } else {
            free(merged_s);
        }
        free(s_app);
        free(doc_ids[d]);
    }
    free(doc_ids);

    free(analysis->merged_exact_intervals);
    free(analysis->additional_approx_intervals);
    analysis->merged_exact_intervals = NULL;
    analysis->merged_exact_count = 0;
    analysis->additional_approx_intervals = NULL;
    analysis->additional_approx_count = 0;

    st_compute_coverage(
        g_exact, g_exact_cnt, g_approx, g_approx_cnt,
        query_doc->tokens, query_doc->token_count,
        &analysis->merged_exact_intervals, &analysis->merged_exact_count,
        &analysis->additional_approx_intervals, &analysis->additional_approx_count,
        &analysis->unique_exact_matched_tokens, &analysis->unique_additional_approx_tokens
    );
    free(g_exact);
    free(g_approx);

    analysis->unique_total_matched_tokens =
        analysis->unique_exact_matched_tokens + analysis->unique_additional_approx_tokens;
    analysis->exact_similarity_percent =
        safe_pct(analysis->unique_exact_matched_tokens, query_doc->eligible_token_count);
    analysis->additional_approx_similarity_percent =
        safe_pct(analysis->unique_additional_approx_tokens, query_doc->eligible_token_count);
    analysis->overall_similarity_percent =
        safe_pct(analysis->unique_total_matched_tokens, query_doc->eligible_token_count);

    if (new_src_cnt > 1) {
        st_merge_sort(new_srcs, new_src_cnt, sizeof(StSourceSimilarity), cmp_src_rank, NULL);
    }
    if (analysis->all_passage_count > 1) {
        st_merge_sort(analysis->all_passages, analysis->all_passage_count, sizeof(StMatchedPassage), cmp_passage_pos, NULL);
    }
    analysis->ranked_sources = new_srcs;
    analysis->ranked_source_count = new_src_cnt;
}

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
) {
    if (!out_enr) return -1;
    memset(out_enr, 0, sizeof(*out_enr));
    if (!repo || !query_doc || !analysis || !query_doc->full_text) return 0;
    if (cancel_flag && *cancel_flag) return 0;

    char script_path[256];
    if (!resolve_script_path(script_path, sizeof(script_path))) {
        return 0; /* Optional helper not present */
    }
    char py_bin[256];
    resolve_python_bin(py_bin, sizeof(py_bin));

    /* Build input JSON payload */
    cJSON *inp = cJSON_CreateObject();
    cJSON_AddStringToObject(inp, "submitted_text", query_doc->full_text);
    cJSON_AddStringToObject(inp, "db_path", st_repo_get_db_path(repo));
    cJSON_AddBoolToObject(inp, "enable_semantic", enable_semantic);
    cJSON_AddNumberToObject(inp, "max_candidates", 40);
    cJSON_AddNumberToObject(inp, "eligible_query_tokens", (double)query_doc->eligible_token_count);

    cJSON *ps_arr = cJSON_AddArrayToObject(inp, "page_spans");
    for (size_t i = 0; i < query_doc->page_count; i++) {
        cJSON *o = cJSON_CreateObject();
        cJSON_AddNumberToObject(o, "page", query_doc->page_spans[i].page_number);
        cJSON_AddNumberToObject(o, "char_start", (double)query_doc->page_spans[i].char_start);
        cJSON_AddNumberToObject(o, "char_end", (double)query_doc->page_spans[i].char_end);
        cJSON_AddItemToArray(ps_arr, o);
    }

    size_t bib_s = 0, bib_e = 0;
    if (query_doc->exclude_bibliography &&
        st_detect_bibliography_span(query_doc->full_text, query_doc->full_text_len, &bib_s, &bib_e)) {
        cJSON *bs = cJSON_AddObjectToObject(inp, "bib_span");
        cJSON_AddNumberToObject(bs, "start", (double)bib_s);
        cJSON_AddNumberToObject(bs, "end", (double)bib_e);
    }

    cJSON *ex_ranges = cJSON_AddArrayToObject(inp, "existing_lexical_ranges");
    for (size_t i = 0; i < analysis->all_passage_count; i++) {
        cJSON *pair = cJSON_CreateArray();
        cJSON_AddItemToArray(pair, cJSON_CreateNumber((double)analysis->all_passages[i].query_char_start));
        cJSON_AddItemToArray(pair, cJSON_CreateNumber((double)analysis->all_passages[i].query_char_end));
        cJSON_AddItemToArray(ex_ranges, pair);
    }

    cJSON *c_ids = cJSON_AddArrayToObject(inp, "cited_doc_ids");
    for (size_t i = 0; i < cited_doc_count; i++) {
        if (cited_doc_ids[i] && cited_doc_ids[i][0]) {
            cJSON_AddItemToArray(c_ids, cJSON_CreateString(cited_doc_ids[i]));
        }
    }

    cJSON *p_ids = cJSON_AddArrayToObject(inp, "priority_doc_ids");
    for (size_t i = 0; i < cited_doc_count; i++) {
        if (cited_doc_ids[i] && cited_doc_ids[i][0]) {
            cJSON_AddItemToArray(p_ids, cJSON_CreateString(cited_doc_ids[i]));
        }
    }
    for (size_t i = 0; i < priority_doc_count; i++) {
        if (priority_doc_ids[i] && priority_doc_ids[i][0]) {
            cJSON_AddItemToArray(p_ids, cJSON_CreateString(priority_doc_ids[i]));
        }
    }
    for (size_t i = 0; i < analysis->ranked_source_count; i++) {
        cJSON_AddItemToArray(p_ids, cJSON_CreateString(analysis->ranked_sources[i].doc_id));
    }

#ifdef _WIN32
    char tmp_dir[MAX_PATH];
    if (!GetTempPathA(MAX_PATH, tmp_dir)) snprintf(tmp_dir, sizeof(tmp_dir), ".");
    char in_path[MAX_PATH], out_path[MAX_PATH];
    if (!GetTempFileNameA(tmp_dir, "sti", 0, in_path) ||
        !GetTempFileNameA(tmp_dir, "sto", 0, out_path)) {
        cJSON_Delete(inp);
        return -1;
    }
    char *in_str = cJSON_PrintUnformatted(inp);
    cJSON_Delete(inp);
    if (!in_str) { remove(in_path); remove(out_path); return -1; }
    FILE *ifp = fopen(in_path, "wb");
    if (!ifp) { free(in_str); remove(in_path); remove(out_path); return -1; }
    fwrite(in_str, 1, strlen(in_str), ifp);
    fclose(ifp);
    free(in_str);

    const char *argv[7] = { py_bin, script_path, "--input", in_path, "--output", out_path, NULL };
    int rc = _spawnvp(_P_WAIT, py_bin, (const char *const *)argv);
    remove(in_path);
    if (rc != 0) {
        remove(out_path);
        return 0;
    }
    (void)timeout_sec;
#else
    char in_path[] = "/tmp/st_hybrid_in_XXXXXX";
    char out_path[] = "/tmp/st_hybrid_out_XXXXXX";
    int ifd = mkstemp(in_path);
    if (ifd < 0) { cJSON_Delete(inp); return -1; }
    int ofd = mkstemp(out_path);
    if (ofd < 0) { close(ifd); unlink(in_path); cJSON_Delete(inp); return -1; }
    close(ofd);

    char *in_str = cJSON_PrintUnformatted(inp);
    cJSON_Delete(inp);
    if (!in_str) { close(ifd); unlink(in_path); unlink(out_path); return -1; }

    size_t slen = strlen(in_str), written = 0;
    while (written < slen) {
        ssize_t w = write(ifd, in_str + written, slen - written);
        if (w < 0) { if (errno == EINTR) continue; break; }
        written += (size_t)w;
    }
    close(ifd);
    free(in_str);

    pid_t pid = fork();
    if (pid < 0) {
        unlink(in_path);
        unlink(out_path);
        return -1;
    }
    if (pid == 0) {
        const char *argv[7];
        argv[0] = py_bin;
        argv[1] = script_path;
        argv[2] = "--input";
        argv[3] = in_path;
        argv[4] = "--output";
        argv[5] = out_path;
        argv[6] = NULL;
        execvp(py_bin, (char *const *)argv);
        _exit(127);
    }

    long long t0 = mono_ms();
    long long limit_ms = (long long)(timeout_sec > 0 ? timeout_sec : 45) * 1000LL;
    int status = 0;
    bool done = false;
    struct timespec ts = { 0, 30000000L }; /* 30 ms */

    while (!done) {
        pid_t r = waitpid(pid, &status, WNOHANG);
        if (r == pid) { done = true; break; }
        if (r < 0) { if (errno == EINTR) continue; break; }
        if ((cancel_flag && *cancel_flag) || (mono_ms() - t0 > limit_ms)) {
            kill(pid, SIGTERM);
            nanosleep(&ts, NULL);
            if (waitpid(pid, &status, WNOHANG) == 0) {
                kill(pid, SIGKILL);
                waitpid(pid, &status, 0);
            }
            break;
        }
        nanosleep(&ts, NULL);
    }
    unlink(in_path);

    if (!done || !WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        unlink(out_path);
        return 0; /* Graceful degradation: keep C17 lexical results */
    }
#endif

    FILE *fp = fopen(out_path, "rb");
    if (!fp) { remove(out_path); return 0; }
    fseek(fp, 0, SEEK_END);
    long fsz = ftell(fp);
    rewind(fp);
    char *obuf = (fsz > 0 && fsz < 16L * 1024L * 1024L) ? (char *)malloc((size_t)fsz + 1) : NULL;
    if (obuf) {
        size_t nr = fread(obuf, 1, (size_t)fsz, fp);
        obuf[nr] = '\0';
    }
    fclose(fp);
    remove(out_path);
    if (!obuf) return 0;

    cJSON *res = cJSON_Parse(obuf);
    free(obuf);
    if (!res || !cJSON_IsObject(res)) {
        cJSON_Delete(res);
        return 0;
    }

    /* 1. Merge verified sentence-aligned modified passages into analysis->all_passages */
    const cJSON *mods = cJSON_GetObjectItemCaseSensitive(res, "modified_passages");
    size_t added_mods = 0;
    if (cJSON_IsArray(mods) && cJSON_GetArraySize(mods) > 0) {
        int mn = cJSON_GetArraySize(mods);
        for (int i = 0; i < mn; i++) {
            const cJSON *m = cJSON_GetArrayItem(mods, i);
            const cJSON *jdoc = cJSON_GetObjectItemCaseSensitive(m, "doc_id");
            const cJSON *jqcs = cJSON_GetObjectItemCaseSensitive(m, "query_char_start");
            const cJSON *jqce = cJSON_GetObjectItemCaseSensitive(m, "query_char_end");
            const cJSON *jscs = cJSON_GetObjectItemCaseSensitive(m, "source_char_start");
            const cJSON *jsce = cJSON_GetObjectItemCaseSensitive(m, "source_char_end");
            const cJSON *jratio = cJSON_GetObjectItemCaseSensitive(m, "alignment_ratio");
            const cJSON *jmc = cJSON_GetObjectItemCaseSensitive(m, "matched_token_count");
            if (!cJSON_IsString(jdoc) || !cJSON_IsNumber(jqcs) || !cJSON_IsNumber(jqce)) continue;

            size_t q_cs = (size_t)jqcs->valuedouble;
            size_t q_ce = (size_t)jqce->valuedouble;
            size_t qt_s = find_token_index_for_char(query_doc, q_cs, false);
            size_t qt_e = find_token_index_for_char(query_doc, q_ce, true);
            if (qt_e <= qt_s || qt_e > query_doc->token_count) continue;

            /* Build aligned positions from eligible tokens in [qt_s..qt_e) scaled by alignment_ratio */
            size_t span_elig = 0;
            for (size_t t = qt_s; t < qt_e; t++) if (query_doc->tokens[t].eligible) span_elig++;
            if (span_elig < 8) continue;

            size_t aligned_target = cJSON_IsNumber(jmc) ? (size_t)jmc->valuedouble : span_elig;
            if (aligned_target > span_elig) aligned_target = span_elig;
            if (aligned_target < 6) continue;

            size_t *aq = (size_t *)malloc(aligned_target * sizeof(size_t));
            size_t *as = (size_t *)calloc(aligned_target, sizeof(size_t));
            if (!aq || !as) { free(aq); free(as); continue; }
            size_t wpos = 0;
            for (size_t t = qt_s; t < qt_e && wpos < aligned_target; t++) {
                if (query_doc->tokens[t].eligible) aq[wpos++] = t;
            }

            StMatchedPassage *grown = (StMatchedPassage *)realloc(
                analysis->all_passages, (analysis->all_passage_count + 1) * sizeof(StMatchedPassage)
            );
            if (!grown) { free(aq); free(as); continue; }
            analysis->all_passages = grown;
            StMatchedPassage *mp = &analysis->all_passages[analysis->all_passage_count];
            memset(mp, 0, sizeof(*mp));
            mp->doc_id = st_strdup(jdoc->valuestring);
            mp->match_type = ST_MATCH_MODIFIED;
            mp->query_start_token = qt_s;
            mp->query_end_token = qt_e;
            mp->query_char_start = q_cs;
            mp->query_char_end = q_ce;
            mp->source_char_start = cJSON_IsNumber(jscs) ? (size_t)jscs->valuedouble : 0;
            mp->source_char_end = cJSON_IsNumber(jsce) ? (size_t)jsce->valuedouble : 0;
            const cJSON *jqps = cJSON_GetObjectItemCaseSensitive(m, "query_page_start");
            const cJSON *jqpe = cJSON_GetObjectItemCaseSensitive(m, "query_page_end");
            const cJSON *jsps = cJSON_GetObjectItemCaseSensitive(m, "source_page_start");
            const cJSON *jspe = cJSON_GetObjectItemCaseSensitive(m, "source_page_end");
            mp->query_page_start = cJSON_IsNumber(jqps) ? jqps->valueint : query_doc->tokens[qt_s].page;
            mp->query_page_end = cJSON_IsNumber(jqpe) ? jqpe->valueint : query_doc->tokens[qt_e - 1].page;
            mp->source_page_start = cJSON_IsNumber(jsps) ? jsps->valueint : 1;
            mp->source_page_end = cJSON_IsNumber(jspe) ? jspe->valueint : 1;
            mp->matched_token_count = wpos;
            mp->aligned_query_positions = aq;
            mp->aligned_source_positions = as;
            mp->aligned_count = wpos;
            mp->alignment_ratio = cJSON_IsNumber(jratio) ? jratio->valuedouble : ((double)wpos / (double)span_elig);
            const cJSON *jqex = cJSON_GetObjectItemCaseSensitive(m, "query_excerpt");
            const cJSON *jsex = cJSON_GetObjectItemCaseSensitive(m, "source_excerpt");
            mp->query_excerpt = st_strdup(cJSON_IsString(jqex) && jqex->valuestring ? jqex->valuestring : "");
            mp->source_excerpt = st_strdup(cJSON_IsString(jsex) && jsex->valuestring ? jsex->valuestring : "");
            analysis->all_passage_count++;
            added_mods++;
        }
    }

    if (added_mods > 0) {
        recompute_analysis_totals(query_doc, analysis);
    }
    out_enr->added_modified_passages = added_mods;

    /* 2. Extract separate semantic review summary + semantic passages */
    const cJSON *sr = cJSON_GetObjectItemCaseSensitive(res, "semantic_review");
    const cJSON *sm = cJSON_GetObjectItemCaseSensitive(res, "semantic_matches");
    if (cJSON_IsObject(sr)) out_enr->semantic_review = cJSON_Duplicate(sr, true);
    if (cJSON_IsArray(sm)) out_enr->semantic_matches = cJSON_Duplicate(sm, true);

    cJSON_Delete(res);
    return 0;
}
