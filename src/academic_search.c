#define _POSIX_C_SOURCE 200809L

#include "st_academic_search.h"
#include "st_http_client.h"
#include "st_merge_sort.h"
#include "st_platform.h"

#include <ctype.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ============================================================================
 * Helpers & Memory Management
 * ============================================================================ */

void st_discovered_paper_free(StDiscoveredPaper *p) {
    if (!p) return;
    free(p->title);
    free(p->authors_csv);
    if (p->authors_array) cJSON_Delete(p->authors_array);
    free(p->abstract_text);
    free(p->doi);
    free(p->openalex_id);
    free(p->arxiv_id);
    free(p->semantic_scholar_id);
    free(p->pmcid);
    free(p->core_id);
    free(p->subject);
    free(p->venue);
    free(p->provider);
    free(p->oa_status);
    free(p->license_info);
    free(p->landing_url);
    free(p->pdf_url);
    for (size_t i = 0; i < p->alt_pdf_count && i < 8; i++) free(p->alt_pdf_urls[i]);
    for (size_t i = 0; i < p->oa_landing_count && i < 4; i++) free(p->oa_landing_urls[i]);
    free(p->fulltext_xml_url);
    free(p->inline_full_text);
    free(p->indexing_status);
    free(p->local_paper_id);
    memset(p, 0, sizeof(*p));
}

void st_search_response_free(StSearchResponse *resp) {
    if (!resp) return;
    for (size_t i = 0; i < resp->count; i++) {
        st_discovered_paper_free(&resp->papers[i]);
    }
    free(resp->papers);
    for (size_t i = 0; i < resp->providers_searched_count; i++) free(resp->providers_searched[i]);
    free(resp->providers_searched);
    for (size_t i = 0; i < resp->warnings_count; i++) free(resp->warnings[i]);
    free(resp->warnings);
    memset(resp, 0, sizeof(*resp));
}

static void add_str_list(char ***arr, size_t *cnt, const char *val) {
    if (!val || !*val) return;
    for (size_t i = 0; i < *cnt; i++) {
        if (strcmp((*arr)[i], val) == 0) return;
    }
    char **g = (char **)realloc(*arr, (*cnt + 1) * sizeof(char *));
    if (!g) return;
    *arr = g;
    (*arr)[(*cnt)++] = st_strdup(val);
}

static const char *jstr(const cJSON *obj, const char *key) {
    const cJSON *it = cJSON_GetObjectItemCaseSensitive(obj, key);
    return (cJSON_IsString(it) && it->valuestring && it->valuestring[0]) ? it->valuestring : NULL;
}

static void strip_html_tags(const char *src, char *dst, size_t dst_sz) {
    if (!dst || dst_sz == 0) return;
    dst[0] = '\0';
    if (!src) return;
    size_t w = 0;
    bool in_tag = false;
    bool prev_ws = true;
    for (const char *p = src; *p && w + 1 < dst_sz; p++) {
        if (*p == '<') { in_tag = true; continue; }
        if (*p == '>') { in_tag = false; if (!prev_ws && w + 1 < dst_sz) { dst[w++] = ' '; prev_ws = true; } continue; }
        if (in_tag) continue;
        unsigned char c = (unsigned char)*p;
        if (isspace(c)) {
            if (!prev_ws) { dst[w++] = ' '; prev_ws = true; }
        } else {
            dst[w++] = (char)c;
            prev_ws = false;
        }
    }
    while (w > 0 && dst[w - 1] == ' ') w--;
    dst[w] = '\0';
}

static void extract_arxiv_id_from_url(const char *url, char *out, size_t out_sz) {
    out[0] = '\0';
    if (!url) return;
    const char *p = strstr(url, "arxiv.org/");
    if (!p) return;
    p += 10;
    if (strncmp(p, "abs/", 4) == 0 || strncmp(p, "pdf/", 4) == 0) p += 4;
    else if (strncmp(p, "html/", 5) == 0) p += 5;
    else return;

    char tmp[64];
    size_t w = 0;
    while (*p && *p != '?' && *p != '#' && w + 1 < sizeof(tmp)) {
        tmp[w++] = *p++;
    }
    tmp[w] = '\0';
    if (w > 4 && strcmp(tmp + w - 4, ".pdf") == 0) tmp[w - 4] = '\0';
    /* Validate via existing arXiv validator */
    char err[64];
    if (st_validate_arxiv_input(tmp, out, out_sz, err, sizeof(err)) != 0) {
        out[0] = '\0';
    }
}

static void normalize_https_url(const char *raw, char *out, size_t out_sz) {
    if (!out || out_sz == 0) return;
    out[0] = '\0';
    if (!raw || !*raw) return;
    if (strncmp(raw, "https://", 8) == 0) {
        snprintf(out, out_sz, "%s", raw);
    } else if (strncmp(raw, "http://", 7) == 0) {
        snprintf(out, out_sz, "https://%s", raw + 7);
    }
}

static void add_alt_pdf_url(StDiscoveredPaper *p, const char *raw_url) {
    if (!p || !raw_url || !*raw_url) return;
    char norm[1024];
    normalize_https_url(raw_url, norm, sizeof(norm));
    if (!norm[0]) return;
    if (!p->pdf_url) {
        p->pdf_url = st_strdup(norm);
        return;
    }
    if (strcmp(p->pdf_url, norm) == 0) return;
    for (size_t i = 0; i < p->alt_pdf_count && i < 8; i++) {
        if (p->alt_pdf_urls[i] && strcmp(p->alt_pdf_urls[i], norm) == 0) return;
    }
    if (p->alt_pdf_count < 8) {
        p->alt_pdf_urls[p->alt_pdf_count++] = st_strdup(norm);
    }
}

static void add_oa_landing_url(StDiscoveredPaper *p, const char *raw_url) {
    if (!p || !raw_url || !*raw_url) return;
    char norm[1024];
    normalize_https_url(raw_url, norm, sizeof(norm));
    if (!norm[0]) return;
    for (size_t i = 0; i < p->oa_landing_count && i < 4; i++) {
        if (p->oa_landing_urls[i] && strcmp(p->oa_landing_urls[i], norm) == 0) return;
    }
    if (p->oa_landing_count < 4) {
        p->oa_landing_urls[p->oa_landing_count++] = st_strdup(norm);
    }
}

static void extract_pmcid_from_str(const char *raw, char *out, size_t out_sz) {
    if (!out || out_sz == 0) return;
    out[0] = '\0';
    if (!raw || !*raw) return;
    const char *p = strstr(raw, "PMC");
    if (!p) p = strstr(raw, "pmc/articles/");
    if (!p) return;
    if (strncmp(p, "pmc/articles/", 13) == 0) {
        p += 13;
        if (strncasecmp(p, "PMC", 3) == 0) p += 3;
        char digits[32] = {0};
        size_t w = 0;
        while (*p && isdigit((unsigned char)*p) && w + 1 < sizeof(digits)) digits[w++] = *p++;
        if (w >= 4) snprintf(out, out_sz, "PMC%s", digits);
    } else {
        p += 3;
        char digits[32] = {0};
        size_t w = 0;
        while (*p && isdigit((unsigned char)*p) && w + 1 < sizeof(digits)) digits[w++] = *p++;
        if (w >= 4) snprintf(out, out_sz, "PMC%s", digits);
    }
}

static void extract_arxiv_id_from_doi(const char *doi, char *out, size_t out_sz) {
    out[0] = '\0';
    if (!doi) return;
    char norm[256];
    st_normalize_doi(doi, norm, sizeof(norm));
    if (strncmp(norm, "10.48550/arxiv.", 15) == 0) {
        char err[64];
        if (st_validate_arxiv_input(norm + 15, out, out_sz, err, sizeof(err)) != 0) {
            out[0] = '\0';
        }
    }
}

/* ============================================================================
 * 1. OpenAlex Abstract Inverted Index Reconstruction (Dynamic Array + Merge Sort)
 * ============================================================================ */

typedef struct {
    int pos;
    const char *word;
} StAbsTokenPos;

static int cmp_abs_pos(const void *a, const void *b, void *ctx) {
    (void)ctx;
    const StAbsTokenPos *pa = (const StAbsTokenPos *)a;
    const StAbsTokenPos *pb = (const StAbsTokenPos *)b;
    if (pa->pos < pb->pos) return -1;
    if (pa->pos > pb->pos) return 1;
    return 0;
}

static char *reconstruct_openalex_abstract(const cJSON *inv_idx) {
    if (!inv_idx || !cJSON_IsObject(inv_idx)) return NULL;

    size_t cap = 64, cnt = 0;
    StAbsTokenPos *items = (StAbsTokenPos *)malloc(cap * sizeof(StAbsTokenPos));
    if (!items) return NULL;

    const cJSON *entry = NULL;
    cJSON_ArrayForEach(entry, inv_idx) {
        if (!entry->string || !cJSON_IsArray(entry)) continue;
        int n = cJSON_GetArraySize(entry);
        for (int i = 0; i < n; i++) {
            const cJSON *pos_it = cJSON_GetArrayItem(entry, i);
            if (!cJSON_IsNumber(pos_it)) continue;
            if (cnt == cap) {
                cap *= 2;
                StAbsTokenPos *g = (StAbsTokenPos *)realloc(items, cap * sizeof(StAbsTokenPos));
                if (!g) { free(items); return NULL; }
                items = g;
            }
            items[cnt].pos = pos_it->valueint;
            items[cnt].word = entry->string;
            cnt++;
            if (cnt >= 1500) break; /* Cap extremely long abstracts */
        }
        if (cnt >= 1500) break;
    }

    if (cnt == 0) {
        free(items);
        return NULL;
    }

    if (cnt > 1) {
        st_merge_sort(items, cnt, sizeof(StAbsTokenPos), cmp_abs_pos, NULL);
    }

    size_t total_len = 0;
    for (size_t i = 0; i < cnt; i++) {
        total_len += strlen(items[i].word) + 1;
    }
    char *out = (char *)malloc(total_len + 1);
    if (!out) {
        free(items);
        return NULL;
    }
    size_t w = 0;
    for (size_t i = 0; i < cnt; i++) {
        if (i > 0) out[w++] = ' ';
        size_t wl = strlen(items[i].word);
        memcpy(out + w, items[i].word, wl);
        w += wl;
    }
    out[w] = '\0';
    free(items);
    return out;
}

static void parse_openalex_single_work(const cJSON *work, double base_score, StDiscoveredPaper *p) {
    memset(p, 0, sizeof(*p));
    p->provider = st_strdup("openalex");

    const char *title = jstr(work, "display_name");
    if (!title) title = jstr(work, "title");
    p->title = st_strdup(title ? title : "Untitled Work");

    const char *oa_id = jstr(work, "id");
    if (oa_id) {
        /* Keep canonical short OpenAlex ID like W2626778328 if URL */
        const char *slash = strrchr(oa_id, '/');
        p->openalex_id = st_strdup((slash && slash[1]) ? slash + 1 : oa_id);
        p->landing_url = st_strdup(oa_id);
    }

    const char *raw_doi = jstr(work, "doi");
    if (raw_doi) {
        char ndoi[256];
        st_normalize_doi(raw_doi, ndoi, sizeof(ndoi));
        if (ndoi[0]) p->doi = st_strdup(ndoi);
    }

    const cJSON *yr = cJSON_GetObjectItemCaseSensitive(work, "publication_year");
    if (cJSON_IsNumber(yr) && yr->valueint >= 1800 && yr->valueint <= 2100) {
        p->has_year = 1;
        p->year = yr->valueint;
    }

    /* Authors */
    p->authors_array = cJSON_CreateArray();
    char authors_buf[2048] = {0};
    const cJSON *auths = cJSON_GetObjectItemCaseSensitive(work, "authorships");
    if (cJSON_IsArray(auths)) {
        int an = cJSON_GetArraySize(auths);
        for (int i = 0; i < an && i < 20; i++) {
            const cJSON *a = cJSON_GetArrayItem(auths, i);
            const cJSON *author_obj = cJSON_GetObjectItemCaseSensitive(a, "author");
            const char *name = author_obj ? jstr(author_obj, "display_name") : NULL;
            if (!name) name = jstr(a, "raw_author_name");
            if (name) {
                cJSON_AddItemToArray(p->authors_array, cJSON_CreateString(name));
                if (authors_buf[0]) strncat(authors_buf, ", ", sizeof(authors_buf) - strlen(authors_buf) - 1);
                strncat(authors_buf, name, sizeof(authors_buf) - strlen(authors_buf) - 1);
            }
        }
    }
    p->authors_csv = st_strdup(authors_buf[0] ? authors_buf : "Unknown Author");

    /* Abstract */
    const cJSON *inv_abs = cJSON_GetObjectItemCaseSensitive(work, "abstract_inverted_index");
    if (inv_abs) {
        p->abstract_text = reconstruct_openalex_abstract(inv_abs);
    }

    /* Venue (primary_location.source.display_name) */
    const cJSON *ploc = cJSON_GetObjectItemCaseSensitive(work, "primary_location");
    if (cJSON_IsObject(ploc)) {
        const cJSON *src = cJSON_GetObjectItemCaseSensitive(ploc, "source");
        if (cJSON_IsObject(src)) {
            const char *v = jstr(src, "display_name");
            if (v) p->venue = st_strdup(v);
        }
        const char *lp = jstr(ploc, "landing_page_url");
        if (lp) {
            free(p->landing_url);
            p->landing_url = st_strdup(lp);
        }
        const char *lic = jstr(ploc, "license");
        if (lic) p->license_info = st_strdup(lic);
    }

    /* Extract PMCID from OpenAlex ids object if present */
    const cJSON *ids_obj = cJSON_GetObjectItemCaseSensitive(work, "ids");
    if (cJSON_IsObject(ids_obj)) {
        const char *pmc_raw = jstr(ids_obj, "pmcid");
        if (pmc_raw) {
            char pmc[48] = {0};
            extract_pmcid_from_str(pmc_raw, pmc, sizeof(pmc));
            if (pmc[0]) {
                p->pmcid = st_strdup(pmc);
                char xurl[256];
                snprintf(xurl, sizeof(xurl), "https://www.ebi.ac.uk/europepmc/webservices/rest/%s/fullTextXML", pmc);
                p->fulltext_xml_url = st_strdup(xurl);
                p->open_access = true;
            }
        }
    }

    /* Open access & PDF URL */
    const cJSON *oa = cJSON_GetObjectItemCaseSensitive(work, "open_access");
    if (cJSON_IsObject(oa)) {
        p->open_access = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(oa, "is_oa"));
        const char *oas = jstr(oa, "oa_status");
        if (oas) p->oa_status = st_strdup(oas);
        const char *oa_url = jstr(oa, "oa_url");
        if (oa_url && *oa_url) {
            if (strstr(oa_url, ".pdf") || strstr(oa_url, "/pdf/")) {
                add_alt_pdf_url(p, oa_url);
            } else if (p->open_access) {
                add_oa_landing_url(p, oa_url);
            }
            char aid[64];
            extract_arxiv_id_from_url(oa_url, aid, sizeof(aid));
            if (aid[0] && !p->arxiv_id) p->arxiv_id = st_strdup(aid);
            if (!p->pmcid) {
                char pmc[48];
                extract_pmcid_from_str(oa_url, pmc, sizeof(pmc));
                if (pmc[0]) {
                    p->pmcid = st_strdup(pmc);
                    char xurl[256];
                    snprintf(xurl, sizeof(xurl), "https://www.ebi.ac.uk/europepmc/webservices/rest/%s/fullTextXML", pmc);
                    p->fulltext_xml_url = st_strdup(xurl);
                }
            }
        }
    }

    const cJSON *best_oa = cJSON_GetObjectItemCaseSensitive(work, "best_oa_location");
    if (cJSON_IsObject(best_oa)) {
        const char *pdf = jstr(best_oa, "pdf_url");
        if (pdf && *pdf) {
            add_alt_pdf_url(p, pdf);
            p->open_access = true;
        }
        const char *lic = jstr(best_oa, "license");
        if (lic && !p->license_info) p->license_info = st_strdup(lic);
        const char *lp = jstr(best_oa, "landing_page_url");
        if (lp && *lp) {
            add_oa_landing_url(p, lp);
            char aid[64];
            extract_arxiv_id_from_url(lp, aid, sizeof(aid));
            if (aid[0] && !p->arxiv_id) p->arxiv_id = st_strdup(aid);
            if (!p->pmcid) {
                char pmc[48];
                extract_pmcid_from_str(lp, pmc, sizeof(pmc));
                if (pmc[0]) {
                    p->pmcid = st_strdup(pmc);
                    char xurl[256];
                    snprintf(xurl, sizeof(xurl), "https://www.ebi.ac.uk/europepmc/webservices/rest/%s/fullTextXML", pmc);
                    p->fulltext_xml_url = st_strdup(xurl);
                }
            }
        }
    }

    /* Inspect ALL locations for arXiv ID, PMCID, HTTPS/HTTP-upgraded PDF URLs, and OA repository landing pages */
    const cJSON *locs = cJSON_GetObjectItemCaseSensitive(work, "locations");
    if (cJSON_IsArray(locs)) {
        int ln = cJSON_GetArraySize(locs);
        for (int i = 0; i < ln; i++) {
            const cJSON *loc = cJSON_GetArrayItem(locs, i);
            const char *lp = jstr(loc, "landing_page_url");
            const char *pu = jstr(loc, "pdf_url");
            bool loc_oa = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(loc, "is_oa"));
            char aid[64] = {0};
            if (lp) extract_arxiv_id_from_url(lp, aid, sizeof(aid));
            if (!aid[0] && pu) extract_arxiv_id_from_url(pu, aid, sizeof(aid));
            if (aid[0] && !p->arxiv_id) {
                p->arxiv_id = st_strdup(aid);
                p->open_access = true;
            }
            if (!p->pmcid && lp) {
                char pmc[48];
                extract_pmcid_from_str(lp, pmc, sizeof(pmc));
                if (pmc[0]) {
                    p->pmcid = st_strdup(pmc);
                    char xurl[256];
                    snprintf(xurl, sizeof(xurl), "https://www.ebi.ac.uk/europepmc/webservices/rest/%s/fullTextXML", pmc);
                    p->fulltext_xml_url = st_strdup(xurl);
                    p->open_access = true;
                }
            }
            if (pu && *pu) {
                add_alt_pdf_url(p, pu);
                p->open_access = true;
            }
            if (loc_oa && lp && *lp) {
                add_oa_landing_url(p, lp);
                p->open_access = true;
            }
        }
    }

    if (!p->arxiv_id && p->doi) {
        char aid[64];
        extract_arxiv_id_from_doi(p->doi, aid, sizeof(aid));
        if (aid[0]) {
            p->arxiv_id = st_strdup(aid);
            p->open_access = true;
        }
    }
    if (p->arxiv_id) {
        char apdf[160];
        snprintf(apdf, sizeof(apdf), "https://arxiv.org/pdf/%s.pdf", p->arxiv_id);
        add_alt_pdf_url(p, apdf);
    }

    if (!p->landing_url && p->doi) {
        char durl[320];
        snprintf(durl, sizeof(durl), "https://doi.org/%s", p->doi);
        p->landing_url = st_strdup(durl);
    }

    p->full_text_available = (p->pdf_url != NULL && p->pdf_url[0] != '\0') ||
                             (p->fulltext_xml_url != NULL && p->fulltext_xml_url[0] != '\0') ||
                             (p->oa_landing_count > 0);
    p->indexing_status = st_strdup(p->full_text_available ? "full_text_available" : "metadata_only");

    const cJSON *rscore = cJSON_GetObjectItemCaseSensitive(work, "relevance_score");
    p->relevance_score = cJSON_IsNumber(rscore) ? rscore->valuedouble : base_score;
}

int st_parse_openalex_works_json(const char *json_text, StDiscoveredPaper **out_list, size_t *out_count, size_t *out_total_est) {
    *out_list = NULL;
    *out_count = 0;
    if (out_total_est) *out_total_est = 0;
    if (!json_text || !*json_text) return -1;

    cJSON *root = cJSON_Parse(json_text);
    if (!root || !cJSON_IsObject(root)) {
        cJSON_Delete(root);
        return -1;
    }

    const cJSON *results = cJSON_GetObjectItemCaseSensitive(root, "results");
    if (cJSON_IsArray(results)) {
        const cJSON *meta = cJSON_GetObjectItemCaseSensitive(root, "meta");
        if (meta && out_total_est) {
            const cJSON *cnt = cJSON_GetObjectItemCaseSensitive(meta, "count");
            if (cJSON_IsNumber(cnt)) *out_total_est = (size_t)cnt->valuedouble;
        }
        int n = cJSON_GetArraySize(results);
        if (n > 0) {
            StDiscoveredPaper *arr = (StDiscoveredPaper *)calloc((size_t)n, sizeof(StDiscoveredPaper));
            if (arr) {
                for (int i = 0; i < n; i++) {
                    parse_openalex_single_work(cJSON_GetArrayItem(results, i), 100.0 - (double)i, &arr[i]);
                }
                *out_list = arr;
                *out_count = (size_t)n;
            }
        }
    } else if (jstr(root, "id") || jstr(root, "display_name")) {
        /* Single work object (from DOI lookup /works/https://doi.org/...) */
        StDiscoveredPaper *arr = (StDiscoveredPaper *)calloc(1, sizeof(StDiscoveredPaper));
        if (arr) {
            parse_openalex_single_work(root, 100.0, &arr[0]);
            *out_list = arr;
            *out_count = 1;
            if (out_total_est) *out_total_est = 1;
        }
    }

    cJSON_Delete(root);
    return 0;
}

/* ============================================================================
 * 2. Crossref REST API Response Parser
 * ============================================================================ */

static void parse_crossref_item(const cJSON *item, double base_score, StDiscoveredPaper *p) {
    memset(p, 0, sizeof(*p));
    p->provider = st_strdup("crossref");

    const cJSON *tarr = cJSON_GetObjectItemCaseSensitive(item, "title");
    if (cJSON_IsArray(tarr) && cJSON_GetArraySize(tarr) > 0 && cJSON_IsString(cJSON_GetArrayItem(tarr, 0))) {
        p->title = st_strdup(cJSON_GetArrayItem(tarr, 0)->valuestring);
    } else {
        p->title = st_strdup("Untitled Work");
    }

    const char *raw_doi = jstr(item, "DOI");
    if (raw_doi) {
        char ndoi[256];
        st_normalize_doi(raw_doi, ndoi, sizeof(ndoi));
        if (ndoi[0]) p->doi = st_strdup(ndoi);
    }

    /* Year from issued / published-print / published-online / created */
    const char *date_keys[] = { "issued", "published-print", "published-online", "created" };
    for (size_t d = 0; d < 4 && !p->has_year; d++) {
        const cJSON *dt = cJSON_GetObjectItemCaseSensitive(item, date_keys[d]);
        const cJSON *parts = dt ? cJSON_GetObjectItemCaseSensitive(dt, "date-parts") : NULL;
        if (cJSON_IsArray(parts) && cJSON_GetArraySize(parts) > 0) {
            const cJSON *first = cJSON_GetArrayItem(parts, 0);
            if (cJSON_IsArray(first) && cJSON_GetArraySize(first) > 0) {
                const cJSON *y = cJSON_GetArrayItem(first, 0);
                if (cJSON_IsNumber(y) && y->valueint >= 1800 && y->valueint <= 2100) {
                    p->has_year = 1;
                    p->year = y->valueint;
                }
            }
        }
    }

    /* Authors */
    p->authors_array = cJSON_CreateArray();
    char abuf[2048] = {0};
    const cJSON *auths = cJSON_GetObjectItemCaseSensitive(item, "author");
    if (cJSON_IsArray(auths)) {
        int an = cJSON_GetArraySize(auths);
        for (int i = 0; i < an && i < 20; i++) {
            const cJSON *a = cJSON_GetArrayItem(auths, i);
            const char *given = jstr(a, "given");
            const char *family = jstr(a, "family");
            const char *name = jstr(a, "name");
            char full[192] = {0};
            if (given && family) snprintf(full, sizeof(full), "%s %s", given, family);
            else if (family) snprintf(full, sizeof(full), "%s", family);
            else if (name) snprintf(full, sizeof(full), "%s", name);
            if (full[0]) {
                cJSON_AddItemToArray(p->authors_array, cJSON_CreateString(full));
                if (abuf[0]) strncat(abuf, ", ", sizeof(abuf) - strlen(abuf) - 1);
                strncat(abuf, full, sizeof(abuf) - strlen(abuf) - 1);
            }
        }
    }
    p->authors_csv = st_strdup(abuf[0] ? abuf : "Unknown Author");

    /* Venue */
    const cJSON *ct = cJSON_GetObjectItemCaseSensitive(item, "container-title");
    if (cJSON_IsArray(ct) && cJSON_GetArraySize(ct) > 0 && cJSON_IsString(cJSON_GetArrayItem(ct, 0))) {
        p->venue = st_strdup(cJSON_GetArrayItem(ct, 0)->valuestring);
    } else if (jstr(item, "publisher")) {
        p->venue = st_strdup(jstr(item, "publisher"));
    }

    /* Abstract (strip JATS XML tags) */
    const char *raw_abs = jstr(item, "abstract");
    if (raw_abs) {
        char cleaned[4096];
        strip_html_tags(raw_abs, cleaned, sizeof(cleaned));
        if (cleaned[0]) p->abstract_text = st_strdup(cleaned);
    }

    /* Landing URL */
    const char *u = jstr(item, "URL");
    if (u) p->landing_url = st_strdup(u);
    else if (p->doi) {
        char durl[320];
        snprintf(durl, sizeof(durl), "https://doi.org/%s", p->doi);
        p->landing_url = st_strdup(durl);
    }

    /* License & OA check (only treat as OA if an open CC/public license is declared) */
    const cJSON *lics = cJSON_GetObjectItemCaseSensitive(item, "license");
    if (cJSON_IsArray(lics) && cJSON_GetArraySize(lics) > 0) {
        const cJSON *l0 = cJSON_GetArrayItem(lics, 0);
        const char *lurl = jstr(l0, "URL");
        if (lurl) {
            p->license_info = st_strdup(lurl);
            if (strstr(lurl, "creativecommons.org") || strstr(lurl, "openaccess")) {
                p->open_access = true;
                p->oa_status = st_strdup("open_license");
            }
        }
    }

    /* Check for arXiv DOI */
    if (p->doi) {
        char aid[64];
        extract_arxiv_id_from_doi(p->doi, aid, sizeof(aid));
        if (aid[0]) {
            p->arxiv_id = st_strdup(aid);
            p->open_access = true;
            char apdf[160];
            snprintf(apdf, sizeof(apdf), "https://arxiv.org/pdf/%s.pdf", aid);
            p->pdf_url = st_strdup(apdf);
        }
    }

    /* Only use Crossref link application/pdf when open_access is confirmed */
    if (!p->pdf_url && p->open_access) {
        const cJSON *links = cJSON_GetObjectItemCaseSensitive(item, "link");
        if (cJSON_IsArray(links)) {
            int ln = cJSON_GetArraySize(links);
            for (int i = 0; i < ln; i++) {
                const cJSON *lk = cJSON_GetArrayItem(links, i);
                const char *ct_str = jstr(lk, "content-type");
                const char *lurl = jstr(lk, "URL");
                if (ct_str && strstr(ct_str, "pdf") && lurl && strncmp(lurl, "https://", 8) == 0) {
                    p->pdf_url = st_strdup(lurl);
                    break;
                }
            }
        }
    }

    p->full_text_available = (p->pdf_url != NULL && p->pdf_url[0] != '\0');
    p->indexing_status = st_strdup(p->full_text_available ? "full_text_available" : "metadata_only");

    const cJSON *score = cJSON_GetObjectItemCaseSensitive(item, "score");
    p->relevance_score = cJSON_IsNumber(score) ? score->valuedouble : base_score;
}

int st_parse_crossref_works_json(const char *json_text, StDiscoveredPaper **out_list, size_t *out_count, size_t *out_total_est) {
    *out_list = NULL;
    *out_count = 0;
    if (out_total_est) *out_total_est = 0;
    if (!json_text || !*json_text) return -1;

    cJSON *root = cJSON_Parse(json_text);
    if (!root || !cJSON_IsObject(root)) {
        cJSON_Delete(root);
        return -1;
    }

    const cJSON *msg = cJSON_GetObjectItemCaseSensitive(root, "message");
    if (!cJSON_IsObject(msg)) {
        cJSON_Delete(root);
        return -1;
    }

    const cJSON *items = cJSON_GetObjectItemCaseSensitive(msg, "items");
    if (cJSON_IsArray(items)) {
        const cJSON *tot = cJSON_GetObjectItemCaseSensitive(msg, "total-results");
        if (out_total_est && cJSON_IsNumber(tot)) *out_total_est = (size_t)tot->valuedouble;

        int n = cJSON_GetArraySize(items);
        if (n > 0) {
            StDiscoveredPaper *arr = (StDiscoveredPaper *)calloc((size_t)n, sizeof(StDiscoveredPaper));
            if (arr) {
                for (int i = 0; i < n; i++) {
                    parse_crossref_item(cJSON_GetArrayItem(items, i), 80.0 - (double)i, &arr[i]);
                }
                *out_list = arr;
                *out_count = (size_t)n;
            }
        }
    } else if (jstr(msg, "DOI")) {
        /* Single work from /works/{doi} */
        StDiscoveredPaper *arr = (StDiscoveredPaper *)calloc(1, sizeof(StDiscoveredPaper));
        if (arr) {
            parse_crossref_item(msg, 100.0, &arr[0]);
            *out_list = arr;
            *out_count = 1;
            if (out_total_est) *out_total_est = 1;
        }
    }

    cJSON_Delete(root);
    return 0;
}

/* ============================================================================
 * 3. arXiv Atom XML Parser
 * ============================================================================ */

static char *xml_tag_clean(const char *start, const char *limit, const char *open_tag, const char *close_tag) {
    const char *s = strstr(start, open_tag);
    if (!s || (limit && s >= limit)) return NULL;
    s += strlen(open_tag);
    /* If open_tag did not end with '>', skip attributes to '>' */
    if (open_tag[strlen(open_tag) - 1] != '>') {
        const char *gt = strchr(s, '>');
        if (!gt || (limit && gt >= limit)) return NULL;
        s = gt + 1;
    }
    const char *e = strstr(s, close_tag);
    if (!e || (limit && e > limit) || e <= s) return NULL;

    size_t len = (size_t)(e - s);
    char *out = (char *)malloc(len + 1);
    if (!out) return NULL;
    size_t w = 0;
    bool prev_ws = true;
    for (size_t i = 0; i < len; i++) {
        if (isspace((unsigned char)s[i])) {
            if (!prev_ws) { out[w++] = ' '; prev_ws = true; }
        } else {
            out[w++] = s[i];
            prev_ws = false;
        }
    }
    while (w > 0 && out[w - 1] == ' ') w--;
    out[w] = '\0';
    return out;
}

int st_parse_arxiv_atom_xml(const char *xml_text, StDiscoveredPaper **out_list, size_t *out_count, size_t *out_total_est) {
    *out_list = NULL;
    *out_count = 0;
    if (out_total_est) *out_total_est = 0;
    if (!xml_text || !*xml_text) return -1;

    char *tot_s = xml_tag_clean(xml_text, NULL, "<opensearch:totalResults", "</opensearch:totalResults>");
    if (tot_s && out_total_est) {
        *out_total_est = (size_t)strtoull(tot_s, NULL, 10);
    }
    free(tot_s);

    size_t cap = 16, cnt = 0;
    StDiscoveredPaper *arr = (StDiscoveredPaper *)calloc(cap, sizeof(StDiscoveredPaper));
    if (!arr) return -1;

    const char *cur = xml_text;
    while ((cur = strstr(cur, "<entry>")) != NULL) {
        const char *eend = strstr(cur, "</entry>");
        if (!eend) break;

        char *id_url = xml_tag_clean(cur, eend, "<id>", "</id>");
        char *title = xml_tag_clean(cur, eend, "<title>", "</title>");
        char *summary = xml_tag_clean(cur, eend, "<summary>", "</summary>");
        char *published = xml_tag_clean(cur, eend, "<published>", "</published>");
        char *doi = xml_tag_clean(cur, eend, "<arxiv:doi", "</arxiv:doi>");

        if (!title || !*title || strcmp(title, "Error") == 0) {
            free(id_url); free(title); free(summary); free(published); free(doi);
            cur = eend + 8;
            continue;
        }

        if (cnt == cap) {
            cap *= 2;
            StDiscoveredPaper *g = (StDiscoveredPaper *)realloc(arr, cap * sizeof(StDiscoveredPaper));
            if (!g) {
                free(id_url); free(title); free(summary); free(published); free(doi);
                break;
            }
            arr = g;
        }

        StDiscoveredPaper *p = &arr[cnt];
        memset(p, 0, sizeof(*p));
        p->provider = st_strdup("arxiv");
        p->title = title;
        p->abstract_text = summary;
        p->venue = st_strdup("arXiv");
        p->open_access = true;
        p->oa_status = st_strdup("green");
        p->license_info = st_strdup("arXiv Open Access");

        if (published && strlen(published) >= 4) {
            int y = atoi(published);
            if (y >= 1990 && y <= 2100) {
                p->has_year = 1;
                p->year = y;
            }
        }
        free(published);

        if (doi) {
            char ndoi[256];
            st_normalize_doi(doi, ndoi, sizeof(ndoi));
            if (ndoi[0]) p->doi = st_strdup(ndoi);
            free(doi);
        }

        char aid[64] = {0};
        if (id_url) {
            extract_arxiv_id_from_url(id_url, aid, sizeof(aid));
            free(id_url);
        }
        if (aid[0]) {
            p->arxiv_id = st_strdup(aid);
            char abs_u[160], pdf_u[160];
            snprintf(abs_u, sizeof(abs_u), "https://arxiv.org/abs/%s", aid);
            snprintf(pdf_u, sizeof(pdf_u), "https://arxiv.org/pdf/%s.pdf", aid);
            p->landing_url = st_strdup(abs_u);
            p->pdf_url = st_strdup(pdf_u);
        }

        p->authors_array = cJSON_CreateArray();
        char abuf[2048] = {0};
        const char *ac = cur;
        while ((ac = strstr(ac, "<author>")) != NULL && ac < eend) {
            const char *aend = strstr(ac, "</author>");
            if (!aend || aend > eend) break;
            char *name = xml_tag_clean(ac, aend, "<name>", "</name>");
            if (name && *name) {
                cJSON_AddItemToArray(p->authors_array, cJSON_CreateString(name));
                if (abuf[0]) strncat(abuf, ", ", sizeof(abuf) - strlen(abuf) - 1);
                strncat(abuf, name, sizeof(abuf) - strlen(abuf) - 1);
            }
            free(name);
            ac = aend + 9;
        }
        p->authors_csv = st_strdup(abuf[0] ? abuf : "Unknown Author");

        p->full_text_available = (p->pdf_url != NULL && p->pdf_url[0] != '\0');
        p->indexing_status = st_strdup(p->full_text_available ? "full_text_available" : "metadata_only");
        p->relevance_score = 90.0 - (double)cnt;
        cnt++;
        cur = eend + 8;
    }

    if (cnt == 0) {
        free(arr);
        arr = NULL;
    }
    *out_list = arr;
    *out_count = cnt;
    return 0;
}

/* ============================================================================
 * 4A. CORE API v3 & Europe PMC REST API Parsers
 * ============================================================================ */

int st_parse_core_works_json(const char *json_text, StDiscoveredPaper **out_list, size_t *out_count, size_t *out_total_est) {
    *out_list = NULL;
    *out_count = 0;
    if (out_total_est) *out_total_est = 0;
    if (!json_text || !*json_text) return -1;

    cJSON *root = cJSON_Parse(json_text);
    if (!root || !cJSON_IsObject(root)) {
        cJSON_Delete(root);
        return -1;
    }

    const cJSON *th = cJSON_GetObjectItemCaseSensitive(root, "totalHits");
    if (out_total_est && cJSON_IsNumber(th)) *out_total_est = (size_t)th->valuedouble;

    const cJSON *results = cJSON_GetObjectItemCaseSensitive(root, "results");
    if (!cJSON_IsArray(results)) {
        cJSON_Delete(root);
        return 0;
    }

    int n = cJSON_GetArraySize(results);
    if (n <= 0) {
        cJSON_Delete(root);
        return 0;
    }

    StDiscoveredPaper *arr = (StDiscoveredPaper *)calloc((size_t)n, sizeof(StDiscoveredPaper));
    if (!arr) {
        cJSON_Delete(root);
        return -1;
    }

    size_t valid = 0;
    for (int i = 0; i < n; i++) {
        const cJSON *it = cJSON_GetArrayItem(results, i);
        const char *title = jstr(it, "title");
        if (!title || !*title) continue;

        StDiscoveredPaper *p = &arr[valid];
        p->provider = st_strdup("core");
        p->title = st_strdup(title);

        const cJSON *id_it = cJSON_GetObjectItemCaseSensitive(it, "id");
        if (cJSON_IsNumber(id_it)) {
            char cid[64];
            snprintf(cid, sizeof(cid), "%.0f", id_it->valuedouble);
            p->core_id = st_strdup(cid);
            char lurl[128];
            snprintf(lurl, sizeof(lurl), "https://core.ac.uk/works/%s", cid);
            p->landing_url = st_strdup(lurl);
        } else if (cJSON_IsString(id_it) && id_it->valuestring) {
            p->core_id = st_strdup(id_it->valuestring);
        }

        const char *raw_doi = jstr(it, "doi");
        if (raw_doi) {
            char nd[256];
            st_normalize_doi(raw_doi, nd, sizeof(nd));
            if (nd[0]) p->doi = st_strdup(nd);
        }
        const char *aid = jstr(it, "arxivId");
        if (aid) {
            char clean_a[64], err_a[64];
            if (st_validate_arxiv_input(aid, clean_a, sizeof(clean_a), err_a, sizeof(err_a)) == 0) {
                p->arxiv_id = st_strdup(clean_a);
            }
        }

        const cJSON *yr = cJSON_GetObjectItemCaseSensitive(it, "yearPublished");
        if (cJSON_IsNumber(yr) && yr->valueint >= 1800 && yr->valueint <= 2100) {
            p->has_year = 1;
            p->year = yr->valueint;
        }

        if (jstr(it, "abstract")) p->abstract_text = st_strdup(jstr(it, "abstract"));

        const cJSON *jarr = cJSON_GetObjectItemCaseSensitive(it, "journals");
        if (cJSON_IsArray(jarr) && cJSON_GetArraySize(jarr) > 0) {
            const char *jt = jstr(cJSON_GetArrayItem(jarr, 0), "title");
            if (jt) p->venue = st_strdup(jt);
        } else if (jstr(it, "publisher")) {
            p->venue = st_strdup(jstr(it, "publisher"));
        }

        p->authors_array = cJSON_CreateArray();
        char abuf[2048] = {0};
        const cJSON *auths = cJSON_GetObjectItemCaseSensitive(it, "authors");
        if (cJSON_IsArray(auths)) {
            int an = cJSON_GetArraySize(auths);
            for (int j = 0; j < an && j < 20; j++) {
                const char *nm = jstr(cJSON_GetArrayItem(auths, j), "name");
                if (nm) {
                    cJSON_AddItemToArray(p->authors_array, cJSON_CreateString(nm));
                    if (abuf[0]) strncat(abuf, ", ", sizeof(abuf) - strlen(abuf) - 1);
                    strncat(abuf, nm, sizeof(abuf) - strlen(abuf) - 1);
                }
            }
        }
        p->authors_csv = st_strdup(abuf[0] ? abuf : "Unknown Author");

        const char *dl = jstr(it, "downloadUrl");
        if (dl && strncmp(dl, "https://", 8) == 0) {
            p->pdf_url = st_strdup(dl);
            p->open_access = true;
            p->oa_status = st_strdup("green");
        }
        if (!p->pdf_url) {
            const cJSON *sfu = cJSON_GetObjectItemCaseSensitive(it, "sourceFulltextUrls");
            if (cJSON_IsArray(sfu)) {
                int sn = cJSON_GetArraySize(sfu);
                for (int s = 0; s < sn; s++) {
                    const cJSON *u = cJSON_GetArrayItem(sfu, s);
                    if (cJSON_IsString(u) && u->valuestring && strncmp(u->valuestring, "https://", 8) == 0) {
                        p->pdf_url = st_strdup(u->valuestring);
                        p->open_access = true;
                        p->oa_status = st_strdup("green");
                        break;
                    }
                }
            }
        }
        if (!p->pdf_url && p->arxiv_id) {
            char apdf[160];
            snprintf(apdf, sizeof(apdf), "https://arxiv.org/pdf/%s.pdf", p->arxiv_id);
            p->pdf_url = st_strdup(apdf);
            p->open_access = true;
        }

        /* CORE API v3 often includes verified extracted fullText directly */
        const char *ft = jstr(it, "fullText");
        if (ft && strlen(ft) >= 1200) {
            p->inline_full_text = st_strdup(ft);
            p->open_access = true;
            if (!p->oa_status) p->oa_status = st_strdup("green");
        }

        p->license_info = st_strdup("CORE Open Access Aggregator (see source URL for license)");
        p->full_text_available = (p->pdf_url != NULL || p->inline_full_text != NULL);
        p->indexing_status = st_strdup(p->full_text_available ? "full_text_available" : "metadata_only");
        p->relevance_score = 88.0 - (double)valid;
        valid++;
    }

    cJSON_Delete(root);
    *out_list = arr;
    *out_count = valid;
    return 0;
}

int st_parse_europe_pmc_json(const char *json_text, StDiscoveredPaper **out_list, size_t *out_count, size_t *out_total_est) {
    *out_list = NULL;
    *out_count = 0;
    if (out_total_est) *out_total_est = 0;
    if (!json_text || !*json_text) return -1;

    cJSON *root = cJSON_Parse(json_text);
    if (!root || !cJSON_IsObject(root)) {
        cJSON_Delete(root);
        return -1;
    }

    const cJSON *hc = cJSON_GetObjectItemCaseSensitive(root, "hitCount");
    if (out_total_est && cJSON_IsNumber(hc)) *out_total_est = (size_t)hc->valuedouble;

    const cJSON *rl = cJSON_GetObjectItemCaseSensitive(root, "resultList");
    const cJSON *results = rl ? cJSON_GetObjectItemCaseSensitive(rl, "result") : NULL;
    if (!cJSON_IsArray(results)) {
        cJSON_Delete(root);
        return 0;
    }

    int n = cJSON_GetArraySize(results);
    if (n <= 0) {
        cJSON_Delete(root);
        return 0;
    }

    StDiscoveredPaper *arr = (StDiscoveredPaper *)calloc((size_t)n, sizeof(StDiscoveredPaper));
    if (!arr) {
        cJSON_Delete(root);
        return -1;
    }

    size_t valid = 0;
    for (int i = 0; i < n; i++) {
        const cJSON *it = cJSON_GetArrayItem(results, i);
        const char *title = jstr(it, "title");
        if (!title || !*title) continue;

        StDiscoveredPaper *p = &arr[valid];
        p->provider = st_strdup("europe_pmc");
        char clean_t[1024];
        strip_html_tags(title, clean_t, sizeof(clean_t));
        p->title = st_strdup(clean_t[0] ? clean_t : title);

        const char *pmcid = jstr(it, "pmcid");
        if (pmcid) p->pmcid = st_strdup(pmcid);

        const char *raw_doi = jstr(it, "doi");
        if (raw_doi) {
            char nd[256];
            st_normalize_doi(raw_doi, nd, sizeof(nd));
            if (nd[0]) p->doi = st_strdup(nd);
        }

        const char *py = jstr(it, "pubYear");
        if (py) {
            int y = atoi(py);
            if (y >= 1800 && y <= 2100) { p->has_year = 1; p->year = y; }
        }

        const char *jtitle = jstr(it, "journalTitle");
        if (!jtitle) {
            const cJSON *ji = cJSON_GetObjectItemCaseSensitive(it, "journalInfo");
            const cJSON *jo = ji ? cJSON_GetObjectItemCaseSensitive(ji, "journal") : NULL;
            if (jo) jtitle = jstr(jo, "title");
        }
        if (jtitle) p->venue = st_strdup(jtitle);

        const char *abs_raw = jstr(it, "abstractText");
        if (abs_raw) {
            char clean_a[4096];
            strip_html_tags(abs_raw, clean_a, sizeof(clean_a));
            if (clean_a[0]) p->abstract_text = st_strdup(clean_a);
        }

        p->authors_array = cJSON_CreateArray();
        char abuf[2048] = {0};
        const cJSON *al = cJSON_GetObjectItemCaseSensitive(it, "authorList");
        const cJSON *aarr = al ? cJSON_GetObjectItemCaseSensitive(al, "author") : NULL;
        if (cJSON_IsArray(aarr)) {
            int an = cJSON_GetArraySize(aarr);
            for (int j = 0; j < an && j < 20; j++) {
                const char *fn = jstr(cJSON_GetArrayItem(aarr, j), "fullName");
                if (fn) {
                    cJSON_AddItemToArray(p->authors_array, cJSON_CreateString(fn));
                    if (abuf[0]) strncat(abuf, ", ", sizeof(abuf) - strlen(abuf) - 1);
                    strncat(abuf, fn, sizeof(abuf) - strlen(abuf) - 1);
                }
            }
        } else if (jstr(it, "authorString")) {
            snprintf(abuf, sizeof(abuf), "%s", jstr(it, "authorString"));
            cJSON_AddItemToArray(p->authors_array, cJSON_CreateString(abuf));
        }
        p->authors_csv = st_strdup(abuf[0] ? abuf : "Unknown Author");

        const char *is_oa = jstr(it, "isOpenAccess");
        p->open_access = (is_oa && (strcasecmp(is_oa, "Y") == 0));
        if (p->open_access) p->oa_status = st_strdup("gold");

        if (pmcid && pmcid[0]) {
            char lurl[160];
            snprintf(lurl, sizeof(lurl), "https://europepmc.org/article/PMC/%s", pmcid);
            p->landing_url = st_strdup(lurl);
            if (p->open_access) {
                char xurl[256];
                snprintf(xurl, sizeof(xurl), "https://www.ebi.ac.uk/europepmc/webservices/rest/%s/fullTextXML", pmcid);
                p->fulltext_xml_url = st_strdup(xurl);
            }
        } else if (p->doi) {
            char durl[320];
            snprintf(durl, sizeof(durl), "https://doi.org/%s", p->doi);
            p->landing_url = st_strdup(durl);
        }

        /* Also scan fullTextUrlList for direct HTTPS OA PDF links */
        const cJSON *ftul = cJSON_GetObjectItemCaseSensitive(it, "fullTextUrlList");
        const cJSON *ftarr = ftul ? cJSON_GetObjectItemCaseSensitive(ftul, "fullTextUrl") : NULL;
        if (cJSON_IsArray(ftarr)) {
            int fn = cJSON_GetArraySize(ftarr);
            for (int f = 0; f < fn; f++) {
                const cJSON *fu = cJSON_GetArrayItem(ftarr, f);
                const char *avail = jstr(fu, "availabilityCode");
                const char *style = jstr(fu, "documentStyle");
                const char *u = jstr(fu, "url");
                if (u && strncmp(u, "https://", 8) == 0 && avail && strcasecmp(avail, "OA") == 0) {
                    p->open_access = true;
                    if (style && strcasecmp(style, "pdf") == 0 && !p->pdf_url) {
                        p->pdf_url = st_strdup(u);
                    }
                }
            }
        }

        p->license_info = st_strdup(p->open_access ? "Europe PMC Open Access (see article XML/URL for license)" : "Restricted");
        p->full_text_available = (p->fulltext_xml_url != NULL || p->pdf_url != NULL);
        p->indexing_status = st_strdup(p->full_text_available ? "full_text_available" : "metadata_only");
        p->relevance_score = 89.0 - (double)valid;
        valid++;
    }

    cJSON_Delete(root);
    *out_list = arr;
    *out_count = valid;
    return 0;
}

/* ============================================================================
 * 4. Semantic Scholar & Unpaywall JSON Parsers (Optional Providers)
 * ============================================================================ */

int st_parse_semantic_scholar_json(const char *json_text, StDiscoveredPaper **out_list, size_t *out_count, size_t *out_total_est) {
    *out_list = NULL;
    *out_count = 0;
    if (out_total_est) *out_total_est = 0;
    if (!json_text || !*json_text) return -1;

    cJSON *root = cJSON_Parse(json_text);
    if (!root || !cJSON_IsObject(root)) {
        cJSON_Delete(root);
        return -1;
    }

    const cJSON *tot = cJSON_GetObjectItemCaseSensitive(root, "total");
    if (out_total_est && cJSON_IsNumber(tot)) *out_total_est = (size_t)tot->valuedouble;

    const cJSON *data = cJSON_GetObjectItemCaseSensitive(root, "data");
    if (!cJSON_IsArray(data)) {
        cJSON_Delete(root);
        return 0;
    }

    int n = cJSON_GetArraySize(data);
    if (n <= 0) {
        cJSON_Delete(root);
        return 0;
    }

    StDiscoveredPaper *arr = (StDiscoveredPaper *)calloc((size_t)n, sizeof(StDiscoveredPaper));
    if (!arr) {
        cJSON_Delete(root);
        return -1;
    }

    for (int i = 0; i < n; i++) {
        const cJSON *it = cJSON_GetArrayItem(data, i);
        StDiscoveredPaper *p = &arr[i];
        p->provider = st_strdup("semantic_scholar");
        p->title = st_strdup(jstr(it, "title") ? jstr(it, "title") : "Untitled Work");
        if (jstr(it, "paperId")) p->semantic_scholar_id = st_strdup(jstr(it, "paperId"));
        if (jstr(it, "abstract")) p->abstract_text = st_strdup(jstr(it, "abstract"));
        if (jstr(it, "venue")) p->venue = st_strdup(jstr(it, "venue"));
        if (jstr(it, "url")) p->landing_url = st_strdup(jstr(it, "url"));

        const cJSON *yr = cJSON_GetObjectItemCaseSensitive(it, "year");
        if (cJSON_IsNumber(yr) && yr->valueint >= 1800 && yr->valueint <= 2100) {
            p->has_year = 1;
            p->year = yr->valueint;
        }

        const cJSON *eids = cJSON_GetObjectItemCaseSensitive(it, "externalIds");
        if (cJSON_IsObject(eids)) {
            const char *doi = jstr(eids, "DOI");
            if (doi) {
                char ndoi[256];
                st_normalize_doi(doi, ndoi, sizeof(ndoi));
                if (ndoi[0]) p->doi = st_strdup(ndoi);
            }
            const char *aid = jstr(eids, "ArXiv");
            if (aid) p->arxiv_id = st_strdup(aid);
        }

        const cJSON *oapdf = cJSON_GetObjectItemCaseSensitive(it, "openAccessPdf");
        if (cJSON_IsObject(oapdf)) {
            const char *pu = jstr(oapdf, "url");
            if (pu && strncmp(pu, "https://", 8) == 0) {
                p->pdf_url = st_strdup(pu);
                p->open_access = true;
            }
            const char *st = jstr(oapdf, "status");
            if (st) p->oa_status = st_strdup(st);
        }
        if (p->arxiv_id && !p->pdf_url) {
            char apdf[160];
            snprintf(apdf, sizeof(apdf), "https://arxiv.org/pdf/%s.pdf", p->arxiv_id);
            p->pdf_url = st_strdup(apdf);
            p->open_access = true;
        }

        p->authors_array = cJSON_CreateArray();
        char abuf[2048] = {0};
        const cJSON *auths = cJSON_GetObjectItemCaseSensitive(it, "authors");
        if (cJSON_IsArray(auths)) {
            int an = cJSON_GetArraySize(auths);
            for (int j = 0; j < an && j < 20; j++) {
                const char *nm = jstr(cJSON_GetArrayItem(auths, j), "name");
                if (nm) {
                    cJSON_AddItemToArray(p->authors_array, cJSON_CreateString(nm));
                    if (abuf[0]) strncat(abuf, ", ", sizeof(abuf) - strlen(abuf) - 1);
                    strncat(abuf, nm, sizeof(abuf) - strlen(abuf) - 1);
                }
            }
        }
        p->authors_csv = st_strdup(abuf[0] ? abuf : "Unknown Author");
        p->full_text_available = (p->pdf_url != NULL && p->pdf_url[0] != '\0');
        p->indexing_status = st_strdup(p->full_text_available ? "full_text_available" : "metadata_only");
        p->relevance_score = 85.0 - (double)i;
    }

    cJSON_Delete(root);
    *out_list = arr;
    *out_count = (size_t)n;
    return 0;
}

int st_parse_unpaywall_json(
    const char *json_text,
    char *out_pdf_url,
    size_t pdf_sz,
    char *out_license,
    size_t lic_sz,
    char *out_oa_status,
    size_t status_sz
) {
    if (out_pdf_url && pdf_sz > 0) out_pdf_url[0] = '\0';
    if (out_license && lic_sz > 0) out_license[0] = '\0';
    if (out_oa_status && status_sz > 0) out_oa_status[0] = '\0';
    if (!json_text || !*json_text) return -1;

    cJSON *root = cJSON_Parse(json_text);
    if (!root || !cJSON_IsObject(root)) {
        cJSON_Delete(root);
        return -1;
    }

    const char *oas = jstr(root, "oa_status");
    if (oas && out_oa_status && status_sz > 0) snprintf(out_oa_status, status_sz, "%s", oas);

    bool is_oa = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(root, "is_oa"));
    const cJSON *best = cJSON_GetObjectItemCaseSensitive(root, "best_oa_location");
    int rc = -1;
    if (is_oa && cJSON_IsObject(best)) {
        const char *pdf = jstr(best, "url_for_pdf");
        const char *lic = jstr(best, "license");
        if (lic && out_license && lic_sz > 0) snprintf(out_license, lic_sz, "%s", lic);
        if (pdf && strncmp(pdf, "https://", 8) == 0 && out_pdf_url && pdf_sz > 0) {
            snprintf(out_pdf_url, pdf_sz, "%s", pdf);
            rc = 0;
        }
    }
    cJSON_Delete(root);
    return rc;
}

int st_unpaywall_lookup_doi(
    StRepository *repo,
    const char *doi,
    const volatile int *cancel_flag,
    char *out_pdf_url,
    size_t pdf_sz,
    char *out_license,
    size_t lic_sz,
    char *out_oa_status,
    size_t status_sz
) {
    if (!doi || !*doi) return -1;
    StOnlineConfig cfg;
    st_load_online_config(&cfg);
    if (!cfg.unpaywall_email[0]) return -1; /* Unpaywall strictly requires a real email */

    char ndoi[256];
    st_normalize_doi(doi, ndoi, sizeof(ndoi));
    if (!ndoi[0]) return -1;

    char cache_key[320];
    snprintf(cache_key, sizeof(cache_key), "unpaywall:%s", ndoi);
    if (repo) {
        char *cached = st_repo_cache_get(repo, cache_key);
        if (cached) {
            int rc = st_parse_unpaywall_json(cached, out_pdf_url, pdf_sz, out_license, lic_sz, out_oa_status, status_sz);
            free(cached);
            return rc;
        }
    }

    char *enc_doi = st_url_encode(ndoi);
    char *enc_email = st_url_encode(cfg.unpaywall_email);
    char url[768];
    snprintf(url, sizeof(url), "https://api.unpaywall.org/v2/%s?email=%s", enc_doi ? enc_doi : ndoi, enc_email ? enc_email : "");
    free(enc_doi);
    free(enc_email);

    StHttpResponse resp;
    int hrc = st_http_get(url, "unpaywall", NULL, 512U * 1024U, cfg.per_request_timeout_sec, 1, cancel_flag, &resp);
    if (hrc != 0 || !resp.body) {
        st_http_response_free(&resp);
        return -1;
    }

    if (repo) {
        st_repo_cache_put(repo, cache_key, "unpaywall", (const char *)resp.body, 3600);
    }
    int rc = st_parse_unpaywall_json((const char *)resp.body, out_pdf_url, pdf_sz, out_license, lic_sz, out_oa_status, status_sz);
    st_http_response_free(&resp);
    return rc;
}

static int parse_unpaywall_multi(
    const char *json_text,
    char out_pdf_urls[][1024],
    size_t max_pdf_urls,
    size_t *out_pdf_count,
    char out_oa_landings[][1024],
    size_t max_landings,
    size_t *out_landing_count,
    char *out_license,
    size_t lic_sz
) {
    if (out_pdf_count) *out_pdf_count = 0;
    if (out_landing_count) *out_landing_count = 0;
    if (out_license && lic_sz > 0) out_license[0] = '\0';
    if (!json_text || !*json_text) return -1;

    cJSON *root = cJSON_Parse(json_text);
    if (!root || !cJSON_IsObject(root)) {
        cJSON_Delete(root);
        return -1;
    }

    if (!cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(root, "is_oa"))) {
        cJSON_Delete(root);
        return -1;
    }

    size_t pcnt = 0, lcnt = 0;
    const cJSON *best = cJSON_GetObjectItemCaseSensitive(root, "best_oa_location");
    if (cJSON_IsObject(best)) {
        const char *lic = jstr(best, "license");
        if (lic && out_license && lic_sz > 0) snprintf(out_license, lic_sz, "%s", lic);
        const char *pdf = jstr(best, "url_for_pdf");
        if (pdf && *pdf && pcnt < max_pdf_urls) {
            normalize_https_url(pdf, out_pdf_urls[pcnt], 1024);
            if (out_pdf_urls[pcnt][0]) pcnt++;
        }
        const char *lp = jstr(best, "url_for_landing_page");
        if (lp && *lp && lcnt < max_landings) {
            normalize_https_url(lp, out_oa_landings[lcnt], 1024);
            if (out_oa_landings[lcnt][0]) lcnt++;
        }
    }

    const cJSON *oa_locs = cJSON_GetObjectItemCaseSensitive(root, "oa_locations");
    if (cJSON_IsArray(oa_locs)) {
        int n = cJSON_GetArraySize(oa_locs);
        for (int i = 0; i < n; i++) {
            const cJSON *loc = cJSON_GetArrayItem(oa_locs, i);
            const char *pdf = jstr(loc, "url_for_pdf");
            if (pdf && *pdf && pcnt < max_pdf_urls) {
                char norm[1024];
                normalize_https_url(pdf, norm, sizeof(norm));
                bool dup = false;
                for (size_t j = 0; j < pcnt; j++) if (strcmp(out_pdf_urls[j], norm) == 0) dup = true;
                if (!dup && norm[0]) snprintf(out_pdf_urls[pcnt++], 1024, "%s", norm);
            }
            const char *lp = jstr(loc, "url_for_landing_page");
            if (lp && *lp && lcnt < max_landings) {
                char norm[1024];
                normalize_https_url(lp, norm, sizeof(norm));
                bool dup = false;
                for (size_t j = 0; j < lcnt; j++) if (strcmp(out_oa_landings[j], norm) == 0) dup = true;
                if (!dup && norm[0]) snprintf(out_oa_landings[lcnt++], 1024, "%s", norm);
            }
        }
    }

    cJSON_Delete(root);
    if (out_pdf_count) *out_pdf_count = pcnt;
    if (out_landing_count) *out_landing_count = lcnt;
    return (pcnt > 0 || lcnt > 0) ? 0 : -1;
}

int st_unpaywall_lookup_doi_multi(
    StRepository *repo,
    const char *doi,
    const volatile int *cancel_flag,
    char out_pdf_urls[][1024],
    size_t max_pdf_urls,
    size_t *out_pdf_count,
    char out_oa_landings[][1024],
    size_t max_landings,
    size_t *out_landing_count,
    char *out_license,
    size_t lic_sz
) {
    if (out_pdf_count) *out_pdf_count = 0;
    if (out_landing_count) *out_landing_count = 0;
    if (!doi || !*doi) return -1;
    StOnlineConfig cfg;
    st_load_online_config(&cfg);
    if (!cfg.unpaywall_email[0]) return -1;

    char ndoi[256];
    st_normalize_doi(doi, ndoi, sizeof(ndoi));
    if (!ndoi[0]) return -1;

    char cache_key[320];
    snprintf(cache_key, sizeof(cache_key), "unpaywall:%s", ndoi);
    if (repo) {
        char *cached = st_repo_cache_get(repo, cache_key);
        if (cached) {
            int rc = parse_unpaywall_multi(cached, out_pdf_urls, max_pdf_urls, out_pdf_count,
                                           out_oa_landings, max_landings, out_landing_count,
                                           out_license, lic_sz);
            free(cached);
            return rc;
        }
    }

    char *enc_doi = st_url_encode(ndoi);
    char *enc_email = st_url_encode(cfg.unpaywall_email);
    char url[768];
    snprintf(url, sizeof(url), "https://api.unpaywall.org/v2/%s?email=%s",
             enc_doi ? enc_doi : ndoi, enc_email ? enc_email : "");
    free(enc_doi);
    free(enc_email);

    StHttpResponse resp;
    int hrc = st_http_get(url, "unpaywall", NULL, 512U * 1024U, cfg.per_request_timeout_sec, 1, cancel_flag, &resp);
    if (hrc != 0 || !resp.body) {
        st_http_response_free(&resp);
        return -1;
    }
    if (repo) st_repo_cache_put(repo, cache_key, "unpaywall", (const char *)resp.body, 3600);
    int rc = parse_unpaywall_multi((const char *)resp.body, out_pdf_urls, max_pdf_urls, out_pdf_count,
                                   out_oa_landings, max_landings, out_landing_count,
                                   out_license, lic_sz);
    st_http_response_free(&resp);
    return rc;
}

int st_semantic_scholar_lookup_doi(
    StRepository *repo,
    const char *doi,
    const volatile int *cancel_flag,
    char *out_pdf_url,
    size_t pdf_sz,
    char *out_arxiv_id,
    size_t arxiv_sz,
    char *out_pmcid,
    size_t pmcid_sz
) {
    if (out_pdf_url && pdf_sz > 0) out_pdf_url[0] = '\0';
    if (out_arxiv_id && arxiv_sz > 0) out_arxiv_id[0] = '\0';
    if (out_pmcid && pmcid_sz > 0) out_pmcid[0] = '\0';
    if (!doi || !*doi) return -1;

    char ndoi[256];
    st_normalize_doi(doi, ndoi, sizeof(ndoi));
    if (!ndoi[0]) return -1;

    char cache_key[320];
    snprintf(cache_key, sizeof(cache_key), "s2doi:%s", ndoi);
    char *json_body = NULL;
    if (repo) json_body = st_repo_cache_get(repo, cache_key);

    if (!json_body) {
        StOnlineConfig cfg;
        st_load_online_config(&cfg);
        char *enc_doi = st_url_encode(ndoi);
        char url[768];
        snprintf(url, sizeof(url),
                 "https://api.semanticscholar.org/graph/v1/paper/DOI:%s?fields=openAccessPdf,externalIds",
                 enc_doi ? enc_doi : ndoi);
        free(enc_doi);
        char hdr[320] = {0};
        if (cfg.semantic_scholar_api_key[0]) {
            snprintf(hdr, sizeof(hdr), "x-api-key: %s", cfg.semantic_scholar_api_key);
        }
        StHttpResponse resp;
        int hrc = st_http_get(url, "semantic_scholar", hdr[0] ? hdr : NULL, 256U * 1024U, 10, 0, cancel_flag, &resp);
        if (hrc != 0 || !resp.body) {
            st_http_response_free(&resp);
            return -1;
        }
        if (repo) st_repo_cache_put(repo, cache_key, "semantic_scholar", (const char *)resp.body, 3600);
        json_body = st_strdup((const char *)resp.body);
        st_http_response_free(&resp);
    }

    if (!json_body) return -1;
    cJSON *root = cJSON_Parse(json_body);
    free(json_body);
    if (!root || !cJSON_IsObject(root)) {
        cJSON_Delete(root);
        return -1;
    }

    bool found = false;
    const cJSON *oapdf = cJSON_GetObjectItemCaseSensitive(root, "openAccessPdf");
    if (cJSON_IsObject(oapdf)) {
        const char *pu = jstr(oapdf, "url");
        if (pu && *pu && out_pdf_url && pdf_sz > 0) {
            normalize_https_url(pu, out_pdf_url, pdf_sz);
            if (out_pdf_url[0]) found = true;
        }
    }
    const cJSON *eids = cJSON_GetObjectItemCaseSensitive(root, "externalIds");
    if (cJSON_IsObject(eids)) {
        const char *aid = jstr(eids, "ArXiv");
        if (aid && *aid && out_arxiv_id && arxiv_sz > 0) {
            char err[64];
            if (st_validate_arxiv_input(aid, out_arxiv_id, arxiv_sz, err, sizeof(err)) == 0) {
                found = true;
            }
        }
        const char *pmc = jstr(eids, "PubMedCentral");
        if (pmc && *pmc && out_pmcid && pmcid_sz > 0) {
            if (strncasecmp(pmc, "PMC", 3) == 0) snprintf(out_pmcid, pmcid_sz, "%s", pmc);
            else snprintf(out_pmcid, pmcid_sz, "PMC%s", pmc);
            found = true;
        }
    }
    cJSON_Delete(root);
    return found ? 0 : -1;
}

/* ============================================================================
 * 5. Candidate Deduplication via Separate-Chaining Hash Table (DSA)
 * ============================================================================ */

typedef struct StDedupeNode {
    char *key;
    size_t target_idx;
    struct StDedupeNode *next;
} StDedupeNode;

typedef struct {
    StDedupeNode **buckets;
    size_t bucket_count;
} StDedupeMap;

static uint64_t dedupe_hash(const char *s) {
    uint64_t h = UINT64_C(14695981039346656037);
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        h ^= (uint64_t)(*p);
        h *= UINT64_C(1099511628211);
    }
    return h;
}

static bool dedupe_lookup(const StDedupeMap *map, const char *key, size_t *out_idx) {
    if (!key || !*key) return false;
    size_t b = (size_t)(dedupe_hash(key) & (map->bucket_count - 1));
    for (StDedupeNode *n = map->buckets[b]; n; n = n->next) {
        if (strcmp(n->key, key) == 0) {
            *out_idx = n->target_idx;
            return true;
        }
    }
    return false;
}

static void dedupe_put(StDedupeMap *map, const char *key, size_t target_idx) {
    if (!key || !*key) return;
    size_t existing = 0;
    if (dedupe_lookup(map, key, &existing)) return;
    size_t b = (size_t)(dedupe_hash(key) & (map->bucket_count - 1));
    StDedupeNode *node = (StDedupeNode *)malloc(sizeof(StDedupeNode));
    if (!node) return;
    node->key = st_strdup(key);
    node->target_idx = target_idx;
    node->next = map->buckets[b];
    map->buckets[b] = node;
}

static void dedupe_free(StDedupeMap *map) {
    for (size_t i = 0; i < map->bucket_count; i++) {
        StDedupeNode *n = map->buckets[i];
        while (n) {
            StDedupeNode *nxt = n->next;
            free(n->key);
            free(n);
            n = nxt;
        }
    }
    free(map->buckets);
}

static void build_title_year_key(const char *title, int has_year, int year, char *out, size_t out_sz) {
    out[0] = '\0';
    if (!title || !*title) return;
    char norm[200];
    size_t w = 0;
    for (const unsigned char *p = (const unsigned char *)title; *p && w + 1 < sizeof(norm); p++) {
        if (isalnum(*p)) norm[w++] = (char)tolower(*p);
    }
    norm[w] = '\0';
    if (w < 10) return; /* Too short for safe secondary title matching */
    if (has_year && year > 0) snprintf(out, out_sz, "ty:%s:%d", norm, year);
    else snprintf(out, out_sz, "ty:%s:0", norm);
}

static void strip_arxiv_version(const char *aid, char *out, size_t out_sz) {
    out[0] = '\0';
    if (!aid || !*aid) return;
    snprintf(out, out_sz, "ax:%s", aid);
    char *v = strchr(out + 3, 'v');
    if (v && isdigit((unsigned char)v[1])) *v = '\0';
    for (char *p = out; *p; p++) *p = (char)tolower((unsigned char)*p);
}

static void merge_candidate_into(StDiscoveredPaper *dst, StDiscoveredPaper *src) {
    if (!dst->doi && src->doi) { dst->doi = src->doi; src->doi = NULL; }
    if (!dst->openalex_id && src->openalex_id) { dst->openalex_id = src->openalex_id; src->openalex_id = NULL; }
    if (!dst->arxiv_id && src->arxiv_id) { dst->arxiv_id = src->arxiv_id; src->arxiv_id = NULL; }
    if (!dst->semantic_scholar_id && src->semantic_scholar_id) { dst->semantic_scholar_id = src->semantic_scholar_id; src->semantic_scholar_id = NULL; }
    if (!dst->pmcid && src->pmcid) { dst->pmcid = src->pmcid; src->pmcid = NULL; }
    if (!dst->core_id && src->core_id) { dst->core_id = src->core_id; src->core_id = NULL; }
    if (!dst->subject && src->subject) { dst->subject = src->subject; src->subject = NULL; }
    if (!dst->abstract_text && src->abstract_text) { dst->abstract_text = src->abstract_text; src->abstract_text = NULL; }
    if (!dst->venue && src->venue) { dst->venue = src->venue; src->venue = NULL; }
    if (!dst->license_info && src->license_info) { dst->license_info = src->license_info; src->license_info = NULL; }
    if (!dst->pdf_url && src->pdf_url) { dst->pdf_url = src->pdf_url; src->pdf_url = NULL; }
    else if (src->pdf_url) { add_alt_pdf_url(dst, src->pdf_url); }
    for (size_t i = 0; i < src->alt_pdf_count && i < 8; i++) {
        if (src->alt_pdf_urls[i]) add_alt_pdf_url(dst, src->alt_pdf_urls[i]);
    }
    for (size_t i = 0; i < src->oa_landing_count && i < 4; i++) {
        if (src->oa_landing_urls[i]) add_oa_landing_url(dst, src->oa_landing_urls[i]);
    }
    if (!dst->fulltext_xml_url && src->fulltext_xml_url) { dst->fulltext_xml_url = src->fulltext_xml_url; src->fulltext_xml_url = NULL; }
    if (!dst->inline_full_text && src->inline_full_text) { dst->inline_full_text = src->inline_full_text; src->inline_full_text = NULL; }
    if (!dst->landing_url && src->landing_url) { dst->landing_url = src->landing_url; src->landing_url = NULL; }
    if (!dst->has_year && src->has_year) { dst->has_year = 1; dst->year = src->year; }
    if (src->open_access) dst->open_access = true;
    if ((dst->pdf_url && dst->pdf_url[0]) || (dst->fulltext_xml_url && dst->fulltext_xml_url[0]) || dst->inline_full_text) {
        dst->full_text_available = true;
        if (!dst->local_paper_id) {
            free(dst->indexing_status);
            dst->indexing_status = st_strdup("full_text_available");
        }
    }
    if (src->relevance_score > dst->relevance_score) {
        dst->relevance_score = src->relevance_score;
    }
}

size_t st_deduplicate_candidates(StDiscoveredPaper *papers, size_t count) {
    if (!papers || count <= 1) return count;

    StDedupeMap map;
    map.bucket_count = 256;
    while (map.bucket_count < count * 4) map.bucket_count <<= 1;
    map.buckets = (StDedupeNode **)calloc(map.bucket_count, sizeof(StDedupeNode *));
    if (!map.buckets) return count;

    size_t write_idx = 0;
    for (size_t i = 0; i < count; i++) {
        char k_doi[280] = {0};
        char k_oa[128] = {0};
        char k_ax[80] = {0};
        char k_pmc[64] = {0};
        char k_core[64] = {0};
        char k_ty[240] = {0};

        if (papers[i].doi && papers[i].doi[0]) {
            char nd[256];
            st_normalize_doi(papers[i].doi, nd, sizeof(nd));
            if (nd[0]) snprintf(k_doi, sizeof(k_doi), "doi:%s", nd);
        }
        if (papers[i].openalex_id && papers[i].openalex_id[0]) {
            snprintf(k_oa, sizeof(k_oa), "oa:%s", papers[i].openalex_id);
        }
        if (papers[i].arxiv_id && papers[i].arxiv_id[0]) {
            strip_arxiv_version(papers[i].arxiv_id, k_ax, sizeof(k_ax));
        }
        if (papers[i].pmcid && papers[i].pmcid[0]) {
            snprintf(k_pmc, sizeof(k_pmc), "pmc:%s", papers[i].pmcid);
        }
        if (papers[i].core_id && papers[i].core_id[0]) {
            snprintf(k_core, sizeof(k_core), "core:%s", papers[i].core_id);
        }
        build_title_year_key(papers[i].title, papers[i].has_year, papers[i].year, k_ty, sizeof(k_ty));

        size_t match_idx = 0;
        bool matched = false;
        /* Primary stable identifiers first */
        if (k_doi[0] && dedupe_lookup(&map, k_doi, &match_idx)) matched = true;
        else if (k_oa[0] && dedupe_lookup(&map, k_oa, &match_idx)) matched = true;
        else if (k_ax[0] && dedupe_lookup(&map, k_ax, &match_idx)) matched = true;
        else if (k_pmc[0] && dedupe_lookup(&map, k_pmc, &match_idx)) matched = true;
        else if (k_core[0] && dedupe_lookup(&map, k_core, &match_idx)) matched = true;
        /* Secondary title + year candidate matching */
        else if (k_ty[0] && dedupe_lookup(&map, k_ty, &match_idx)) matched = true;

        if (matched) {
            merge_candidate_into(&papers[match_idx], &papers[i]);
            st_discovered_paper_free(&papers[i]);
            /* Register any newly merged primary keys on the surviving index */
            if (k_doi[0]) dedupe_put(&map, k_doi, match_idx);
            if (k_oa[0]) dedupe_put(&map, k_oa, match_idx);
            if (k_ax[0]) dedupe_put(&map, k_ax, match_idx);
            if (k_pmc[0]) dedupe_put(&map, k_pmc, match_idx);
            if (k_core[0]) dedupe_put(&map, k_core, match_idx);
            if (k_ty[0]) dedupe_put(&map, k_ty, match_idx);
        } else {
            if (write_idx != i) {
                papers[write_idx] = papers[i];
                memset(&papers[i], 0, sizeof(StDiscoveredPaper));
            }
            if (k_doi[0]) dedupe_put(&map, k_doi, write_idx);
            if (k_oa[0]) dedupe_put(&map, k_oa, write_idx);
            if (k_ax[0]) dedupe_put(&map, k_ax, write_idx);
            if (k_pmc[0]) dedupe_put(&map, k_pmc, write_idx);
            if (k_core[0]) dedupe_put(&map, k_core, write_idx);
            if (k_ty[0]) dedupe_put(&map, k_ty, write_idx);
            write_idx++;
        }
    }

    dedupe_free(&map);
    return write_idx;
}

/* ============================================================================
 * 6. Provider Query Builders & Live Multi-Provider Search
 * ============================================================================ */

static void append_papers(StDiscoveredPaper **dst, size_t *dst_cnt, size_t *dst_cap, StDiscoveredPaper *src, size_t src_cnt) {
    if (!src || src_cnt == 0) return;
    if (*dst_cnt + src_cnt > *dst_cap) {
        size_t next = (*dst_cap == 0) ? 16 : *dst_cap;
        while (next < *dst_cnt + src_cnt) next *= 2;
        StDiscoveredPaper *g = (StDiscoveredPaper *)realloc(*dst, next * sizeof(StDiscoveredPaper));
        if (!g) {
            for (size_t i = 0; i < src_cnt; i++) st_discovered_paper_free(&src[i]);
            free(src);
            return;
        }
        *dst = g;
        *dst_cap = next;
    }
    memcpy(*dst + *dst_cnt, src, src_cnt * sizeof(StDiscoveredPaper));
    *dst_cnt += src_cnt;
    free(src);
}

static int query_openalex(
    StRepository *repo,
    const StSearchRequest *req,
    const StOnlineConfig *cfg,
    const volatile int *cancel_flag,
    StDiscoveredPaper **out_list,
    size_t *out_cnt,
    size_t *out_est,
    char *warn_buf,
    size_t warn_sz
) {
    *out_list = NULL;
    *out_cnt = 0;
    *out_est = 0;

    char url[1536];
    char *enc_q = st_url_encode(req->query);
    int per_page = req->per_page > 0 ? req->per_page : 10;
    int page = req->page > 0 ? req->page : 1;

    if (req->field && strcmp(req->field, "doi") == 0) {
        char ndoi[256];
        st_normalize_doi(req->query, ndoi, sizeof(ndoi));
        char *enc_doi = st_url_encode(ndoi);
        snprintf(url, sizeof(url), "https://api.openalex.org/works/https://doi.org/%s", enc_doi ? enc_doi : ndoi);
        free(enc_doi);
    } else {
        char filter_buf[512] = {0};
        if (req->field && strcmp(req->field, "title") == 0) {
            snprintf(filter_buf, sizeof(filter_buf), "title.search:%s", enc_q ? enc_q : "");
        } else if (req->field && strcmp(req->field, "author") == 0) {
            snprintf(filter_buf, sizeof(filter_buf), "raw_author_name.search:%s", enc_q ? enc_q : "");
        } else if (req->field && strcmp(req->field, "fulltext") == 0) {
            snprintf(filter_buf, sizeof(filter_buf), "fulltext.search:%s", enc_q ? enc_q : "");
        }
        if (req->year_from > 0 && req->year_to > 0) {
            if (filter_buf[0]) strncat(filter_buf, ",", sizeof(filter_buf) - strlen(filter_buf) - 1);
            char yb[64];
            snprintf(yb, sizeof(yb), "publication_year:%d-%d", req->year_from, req->year_to);
            strncat(filter_buf, yb, sizeof(filter_buf) - strlen(filter_buf) - 1);
        } else if (req->year_from > 0) {
            if (filter_buf[0]) strncat(filter_buf, ",", sizeof(filter_buf) - strlen(filter_buf) - 1);
            char yb[64];
            snprintf(yb, sizeof(yb), "from_publication_date:%d-01-01", req->year_from);
            strncat(filter_buf, yb, sizeof(filter_buf) - strlen(filter_buf) - 1);
        } else if (req->year_to > 0) {
            if (filter_buf[0]) strncat(filter_buf, ",", sizeof(filter_buf) - strlen(filter_buf) - 1);
            char yb[64];
            snprintf(yb, sizeof(yb), "to_publication_date:%d-12-31", req->year_to);
            strncat(filter_buf, yb, sizeof(filter_buf) - strlen(filter_buf) - 1);
        }
        if (req->open_access_only) {
            if (filter_buf[0]) strncat(filter_buf, ",", sizeof(filter_buf) - strlen(filter_buf) - 1);
            strncat(filter_buf, "is_oa:true", sizeof(filter_buf) - strlen(filter_buf) - 1);
        }

        const char *sort_param = (req->sort && strcmp(req->sort, "year") == 0)
                                     ? "publication_year:desc"
                                     : "relevance_score:desc";

        if (!req->field || strcmp(req->field, "all") == 0 || !*req->field) {
            if (filter_buf[0]) {
                snprintf(url, sizeof(url),
                         "https://api.openalex.org/works?search=%s&filter=%s&sort=%s&page=%d&per-page=%d",
                         enc_q ? enc_q : "", filter_buf, sort_param, page, per_page);
            } else {
                snprintf(url, sizeof(url),
                         "https://api.openalex.org/works?search=%s&sort=%s&page=%d&per-page=%d",
                         enc_q ? enc_q : "", sort_param, page, per_page);
            }
        } else {
            snprintf(url, sizeof(url),
                     "https://api.openalex.org/works?filter=%s&sort=%s&page=%d&per-page=%d",
                     filter_buf, sort_param, page, per_page);
        }
    }
    free(enc_q);

    /* Cache key excludes API key */
    char ckey_hash[65];
    st_sha256_hex(url, strlen(url), ckey_hash);
    char cache_key[96];
    snprintf(cache_key, sizeof(cache_key), "openalex:%s", ckey_hash);

    if (repo) {
        char *cached = st_repo_cache_get(repo, cache_key);
        if (cached) {
            int prc = st_parse_openalex_works_json(cached, out_list, out_cnt, out_est);
            free(cached);
            return prc;
        }
    }

    /* Append optional api_key and mailto */
    char sep = strchr(url, '?') ? '&' : '?';
    if (cfg->openalex_api_key[0]) {
        char *ek = st_url_encode(cfg->openalex_api_key);
        size_t l = strlen(url);
        snprintf(url + l, sizeof(url) - l, "%capi_key=%s", sep, ek ? ek : "");
        free(ek);
        sep = '&';
    }
    if (cfg->contact_email[0]) {
        char *em = st_url_encode(cfg->contact_email);
        size_t l = strlen(url);
        snprintf(url + l, sizeof(url) - l, "%cmailto=%s", sep, em ? em : "");
        free(em);
    }

    StHttpResponse hresp;
    int tsec = req->timeout_sec > 0 ? req->timeout_sec : cfg->per_request_timeout_sec;
    int rc = st_http_get(url, "openalex", NULL, 4U * 1024U * 1024U, tsec, 2, cancel_flag, &hresp);
    if (rc != 0 || !hresp.body) {
        if (warn_buf && warn_sz > 0) {
            snprintf(warn_buf, warn_sz, "OpenAlex: %s", hresp.error[0] ? hresp.error : "request failed");
        }
        st_http_response_free(&hresp);
        return -1;
    }

    if (repo) st_repo_cache_put(repo, cache_key, "openalex", (const char *)hresp.body, 1800);
    int prc = st_parse_openalex_works_json((const char *)hresp.body, out_list, out_cnt, out_est);
    st_http_response_free(&hresp);
    return prc;
}

static int query_crossref(
    StRepository *repo,
    const StSearchRequest *req,
    const StOnlineConfig *cfg,
    const volatile int *cancel_flag,
    StDiscoveredPaper **out_list,
    size_t *out_cnt,
    size_t *out_est,
    char *warn_buf,
    size_t warn_sz
) {
    *out_list = NULL;
    *out_cnt = 0;
    *out_est = 0;

    char url[1536];
    char *enc_q = st_url_encode(req->query);
    int per_page = req->per_page > 0 ? req->per_page : 10;
    int page = req->page > 0 ? req->page : 1;
    int offset = (page - 1) * per_page;

    if (req->field && strcmp(req->field, "doi") == 0) {
        char ndoi[256];
        st_normalize_doi(req->query, ndoi, sizeof(ndoi));
        char *enc_doi = st_url_encode(ndoi);
        snprintf(url, sizeof(url), "https://api.crossref.org/works/%s", enc_doi ? enc_doi : ndoi);
        free(enc_doi);
    } else {
        const char *qparam = "query";
        if (req->field && strcmp(req->field, "title") == 0) qparam = "query.title";
        else if (req->field && strcmp(req->field, "author") == 0) qparam = "query.author";

        char filter_buf[256] = {0};
        if (req->year_from > 0) {
            snprintf(filter_buf, sizeof(filter_buf), "from-pub-date:%d", req->year_from);
        }
        if (req->year_to > 0) {
            if (filter_buf[0]) strncat(filter_buf, ",", sizeof(filter_buf) - strlen(filter_buf) - 1);
            char yb[48];
            snprintf(yb, sizeof(yb), "until-pub-date:%d", req->year_to);
            strncat(filter_buf, yb, sizeof(filter_buf) - strlen(filter_buf) - 1);
        }
        const char *sort_p = (req->sort && strcmp(req->sort, "year") == 0) ? "&sort=published&order=desc" : "";

        if (filter_buf[0]) {
            snprintf(url, sizeof(url),
                     "https://api.crossref.org/works?%s=%s&filter=%s&rows=%d&offset=%d%s",
                     qparam, enc_q ? enc_q : "", filter_buf, per_page, offset, sort_p);
        } else {
            snprintf(url, sizeof(url),
                     "https://api.crossref.org/works?%s=%s&rows=%d&offset=%d%s",
                     qparam, enc_q ? enc_q : "", per_page, offset, sort_p);
        }
    }
    free(enc_q);

    char ckey_hash[65];
    st_sha256_hex(url, strlen(url), ckey_hash);
    char cache_key[96];
    snprintf(cache_key, sizeof(cache_key), "crossref:%s", ckey_hash);

    if (repo) {
        char *cached = st_repo_cache_get(repo, cache_key);
        if (cached) {
            int prc = st_parse_crossref_works_json(cached, out_list, out_cnt, out_est);
            free(cached);
            return prc;
        }
    }

    if (cfg->crossref_mailto[0]) {
        char *em = st_url_encode(cfg->crossref_mailto);
        char sep = strchr(url, '?') ? '&' : '?';
        size_t l = strlen(url);
        snprintf(url + l, sizeof(url) - l, "%cmailto=%s", sep, em ? em : "");
        free(em);
    }

    StHttpResponse hresp;
    int tsec = req->timeout_sec > 0 ? req->timeout_sec : cfg->per_request_timeout_sec;
    int rc = st_http_get(url, "crossref", NULL, 4U * 1024U * 1024U, tsec, 2, cancel_flag, &hresp);
    if (rc != 0 || !hresp.body) {
        if (warn_buf && warn_sz > 0) {
            snprintf(warn_buf, warn_sz, "Crossref: %s", hresp.error[0] ? hresp.error : "request failed");
        }
        st_http_response_free(&hresp);
        return -1;
    }

    if (repo) st_repo_cache_put(repo, cache_key, "crossref", (const char *)hresp.body, 1800);
    int prc = st_parse_crossref_works_json((const char *)hresp.body, out_list, out_cnt, out_est);
    st_http_response_free(&hresp);
    return prc;
}

static int query_arxiv(
    StRepository *repo,
    const StSearchRequest *req,
    const StOnlineConfig *cfg,
    const volatile int *cancel_flag,
    StDiscoveredPaper **out_list,
    size_t *out_cnt,
    size_t *out_est,
    char *warn_buf,
    size_t warn_sz
) {
    *out_list = NULL;
    *out_cnt = 0;
    *out_est = 0;

    int per_page = req->per_page > 0 ? req->per_page : 10;
    int page = req->page > 0 ? req->page : 1;
    int start = (page - 1) * per_page;

    char url[1536];
    char aid_check[64] = {0};
    char err_tmp[64];

    if (st_validate_arxiv_input(req->query, aid_check, sizeof(aid_check), err_tmp, sizeof(err_tmp)) == 0) {
        snprintf(url, sizeof(url), "https://export.arxiv.org/api/query?id_list=%s", aid_check);
    } else if (req->field && strcmp(req->field, "doi") == 0) {
        /* arXiv Atom API doesn't index arbitrary DOIs unless it's an arXiv DOI */
        extract_arxiv_id_from_doi(req->query, aid_check, sizeof(aid_check));
        if (!aid_check[0]) return 0;
        snprintf(url, sizeof(url), "https://export.arxiv.org/api/query?id_list=%s", aid_check);
    } else {
        const char *prefix = "all";
        if (req->field && strcmp(req->field, "title") == 0) prefix = "ti";
        else if (req->field && strcmp(req->field, "author") == 0) prefix = "au";

        /* Build clean arXiv boolean query: prefix:word1+AND+prefix:word2 */
        char sq[768] = {0};
        const char *p = req->query;
        int terms = 0;
        while (*p && terms < 8) {
            while (*p && !isalnum((unsigned char)*p)) p++;
            if (!*p) break;
            const char *wstart = p;
            while (*p && (isalnum((unsigned char)*p) || *p == '-')) p++;
            size_t wlen = (size_t)(p - wstart);
            if (wlen < 2 || wlen > 48) continue;
            char word[64];
            memcpy(word, wstart, wlen);
            word[wlen] = '\0';
            if (terms > 0) strncat(sq, "+AND+", sizeof(sq) - strlen(sq) - 1);
            char piece[96];
            snprintf(piece, sizeof(piece), "%s:%s", prefix, word);
            strncat(sq, piece, sizeof(sq) - strlen(sq) - 1);
            terms++;
        }
        if (!sq[0]) return 0;

        const char *sort_by = (req->sort && strcmp(req->sort, "year") == 0) ? "submittedDate" : "relevance";
        snprintf(url, sizeof(url),
                 "https://export.arxiv.org/api/query?search_query=%s&start=%d&max_results=%d&sortBy=%s&sortOrder=descending",
                 sq, start, per_page, sort_by);
    }

    char ckey_hash[65];
    st_sha256_hex(url, strlen(url), ckey_hash);
    char cache_key[96];
    snprintf(cache_key, sizeof(cache_key), "arxiv:%s", ckey_hash);

    if (repo) {
        char *cached = st_repo_cache_get(repo, cache_key);
        if (cached) {
            int prc = st_parse_arxiv_atom_xml(cached, out_list, out_cnt, out_est);
            free(cached);
            return prc;
        }
    }

    StHttpResponse hresp;
    int tsec = req->timeout_sec > 0 ? req->timeout_sec : cfg->per_request_timeout_sec;
    int rc = st_http_get(url, "arxiv", NULL, 2U * 1024U * 1024U, tsec, 2, cancel_flag, &hresp);
    if (rc != 0 || !hresp.body) {
        if (warn_buf && warn_sz > 0) {
            snprintf(warn_buf, warn_sz, "arXiv: %s", hresp.error[0] ? hresp.error : "request failed");
        }
        st_http_response_free(&hresp);
        return -1;
    }

    if (repo) st_repo_cache_put(repo, cache_key, "arxiv", (const char *)hresp.body, 1800);
    int prc = st_parse_arxiv_atom_xml((const char *)hresp.body, out_list, out_cnt, out_est);
    st_http_response_free(&hresp);
    return prc;
}

static int query_semantic_scholar(
    StRepository *repo,
    const StSearchRequest *req,
    const StOnlineConfig *cfg,
    const volatile int *cancel_flag,
    StDiscoveredPaper **out_list,
    size_t *out_cnt,
    size_t *out_est,
    char *warn_buf,
    size_t warn_sz
) {
    *out_list = NULL;
    *out_cnt = 0;
    *out_est = 0;

    int per_page = req->per_page > 0 ? req->per_page : 10;
    int page = req->page > 0 ? req->page : 1;
    int offset = (page - 1) * per_page;

    char *enc_q = st_url_encode(req->query);
    char url[1536];
    snprintf(url, sizeof(url),
             "https://api.semanticscholar.org/graph/v1/paper/search?query=%s&offset=%d&limit=%d"
             "&fields=title,authors,year,abstract,venue,externalIds,openAccessPdf,url",
             enc_q ? enc_q : "", offset, per_page);
    free(enc_q);

    if (req->year_from > 0 || req->year_to > 0) {
        char yb[64];
        if (req->year_from > 0 && req->year_to > 0) snprintf(yb, sizeof(yb), "&year=%d-%d", req->year_from, req->year_to);
        else if (req->year_from > 0) snprintf(yb, sizeof(yb), "&year=%d-", req->year_from);
        else snprintf(yb, sizeof(yb), "&year=-%d", req->year_to);
        strncat(url, yb, sizeof(url) - strlen(url) - 1);
    }
    if (req->open_access_only) {
        strncat(url, "&openAccessPdf", sizeof(url) - strlen(url) - 1);
    }

    char ckey_hash[65];
    st_sha256_hex(url, strlen(url), ckey_hash);
    char cache_key[96];
    snprintf(cache_key, sizeof(cache_key), "s2:%s", ckey_hash);

    if (repo) {
        char *cached = st_repo_cache_get(repo, cache_key);
        if (cached) {
            int prc = st_parse_semantic_scholar_json(cached, out_list, out_cnt, out_est);
            free(cached);
            return prc;
        }
    }

    char hdr[320] = {0};
    if (cfg->semantic_scholar_api_key[0]) {
        snprintf(hdr, sizeof(hdr), "x-api-key: %s", cfg->semantic_scholar_api_key);
    }

    StHttpResponse hresp;
    int tsec = req->timeout_sec > 0 ? req->timeout_sec : cfg->per_request_timeout_sec;
    int rc = st_http_get(url, "semantic_scholar", hdr[0] ? hdr : NULL, 2U * 1024U * 1024U, tsec, 1, cancel_flag, &hresp);
    if (rc != 0 || !hresp.body) {
        if (warn_buf && warn_sz > 0) {
            snprintf(warn_buf, warn_sz, "Semantic Scholar: %s", hresp.error[0] ? hresp.error : "request failed");
        }
        st_http_response_free(&hresp);
        return -1;
    }

    if (repo) st_repo_cache_put(repo, cache_key, "semantic_scholar", (const char *)hresp.body, 1800);
    int prc = st_parse_semantic_scholar_json((const char *)hresp.body, out_list, out_cnt, out_est);
    st_http_response_free(&hresp);
    return prc;
}

static int query_core(
    StRepository *repo,
    const StSearchRequest *req,
    const StOnlineConfig *cfg,
    const volatile int *cancel_flag,
    StDiscoveredPaper **out_list,
    size_t *out_cnt,
    size_t *out_est,
    char *warn_buf,
    size_t warn_sz
) {
    *out_list = NULL;
    *out_cnt = 0;
    *out_est = 0;

    int per_page = req->per_page > 0 ? req->per_page : 10;
    if (per_page > 50) per_page = 50;
    int page = req->page > 0 ? req->page : 1;
    int offset = (page - 1) * per_page;

    char qexpr[768];
    if (req->field && strcmp(req->field, "doi") == 0) {
        char nd[256];
        st_normalize_doi(req->query, nd, sizeof(nd));
        snprintf(qexpr, sizeof(qexpr), "doi:\"%s\"", nd);
    } else if (req->field && strcmp(req->field, "title") == 0) {
        snprintf(qexpr, sizeof(qexpr), "title:(%s)", req->query);
    } else if (req->field && strcmp(req->field, "author") == 0) {
        snprintf(qexpr, sizeof(qexpr), "authors:(%s)", req->query);
    } else {
        snprintf(qexpr, sizeof(qexpr), "%s", req->query);
    }

    if (req->year_from > 0) {
        char yb[48];
        snprintf(yb, sizeof(yb), " AND yearPublished>=%d", req->year_from);
        strncat(qexpr, yb, sizeof(qexpr) - strlen(qexpr) - 1);
    }
    if (req->year_to > 0) {
        char yb[48];
        snprintf(yb, sizeof(yb), " AND yearPublished<=%d", req->year_to);
        strncat(qexpr, yb, sizeof(qexpr) - strlen(qexpr) - 1);
    }
    if (req->open_access_only) {
        strncat(qexpr, " AND _exists_:downloadUrl", sizeof(qexpr) - strlen(qexpr) - 1);
    }

    char *enc_q = st_url_encode(qexpr);
    char url[1536];
    snprintf(url, sizeof(url),
             "https://api.core.ac.uk/v3/search/works/?q=%s&limit=%d&offset=%d",
             enc_q ? enc_q : "", per_page, offset);
    free(enc_q);

    char ckey_hash[65];
    st_sha256_hex(url, strlen(url), ckey_hash);
    char cache_key[96];
    snprintf(cache_key, sizeof(cache_key), "core:%s", ckey_hash);

    if (repo) {
        char *cached = st_repo_cache_get(repo, cache_key);
        if (cached) {
            int prc = st_parse_core_works_json(cached, out_list, out_cnt, out_est);
            free(cached);
            return prc;
        }
    }

    char hdr[320] = {0};
    if (cfg->core_api_key[0]) {
        snprintf(hdr, sizeof(hdr), "Authorization: Bearer %s", cfg->core_api_key);
    }

    StHttpResponse hresp;
    int tsec = req->timeout_sec > 0 ? req->timeout_sec : cfg->per_request_timeout_sec;
    int rc = st_http_get(url, "core", hdr[0] ? hdr : NULL, 8U * 1024U * 1024U, tsec, 1, cancel_flag, &hresp);
    if (rc != 0 || !hresp.body) {
        if (warn_buf && warn_sz > 0) {
            snprintf(warn_buf, warn_sz, "CORE: %s", hresp.error[0] ? hresp.error : "request failed");
        }
        st_http_response_free(&hresp);
        return -1;
    }

    if (repo) st_repo_cache_put(repo, cache_key, "core", (const char *)hresp.body, 1800);
    int prc = st_parse_core_works_json((const char *)hresp.body, out_list, out_cnt, out_est);
    st_http_response_free(&hresp);
    return prc;
}

static int query_europe_pmc(
    StRepository *repo,
    const StSearchRequest *req,
    const StOnlineConfig *cfg,
    const volatile int *cancel_flag,
    StDiscoveredPaper **out_list,
    size_t *out_cnt,
    size_t *out_est,
    char *warn_buf,
    size_t warn_sz
) {
    *out_list = NULL;
    *out_cnt = 0;
    *out_est = 0;

    int per_page = req->per_page > 0 ? req->per_page : 10;
    if (per_page > 100) per_page = 100;
    int page = req->page > 0 ? req->page : 1;

    char qexpr[768];
    if (req->field && strcmp(req->field, "doi") == 0) {
        char nd[256];
        st_normalize_doi(req->query, nd, sizeof(nd));
        snprintf(qexpr, sizeof(qexpr), "DOI:\"%s\"", nd);
    } else if (req->field && strcmp(req->field, "title") == 0) {
        snprintf(qexpr, sizeof(qexpr), "TITLE:\"%s\"", req->query);
    } else if (req->field && strcmp(req->field, "author") == 0) {
        snprintf(qexpr, sizeof(qexpr), "AUTH:\"%s\"", req->query);
    } else {
        snprintf(qexpr, sizeof(qexpr), "(%s)", req->query);
    }

    if (req->open_access_only) {
        strncat(qexpr, " AND OPEN_ACCESS:y AND HAS_FT:y", sizeof(qexpr) - strlen(qexpr) - 1);
    }
    if (req->year_from > 0 || req->year_to > 0) {
        int yf = req->year_from > 0 ? req->year_from : 1900;
        int yt = req->year_to > 0 ? req->year_to : 2030;
        char yb[64];
        snprintf(yb, sizeof(yb), " AND PUB_YEAR:[%d TO %d]", yf, yt);
        strncat(qexpr, yb, sizeof(qexpr) - strlen(qexpr) - 1);
    }
    if (req->sort && strcmp(req->sort, "year") == 0) {
        strncat(qexpr, " sort_date:y", sizeof(qexpr) - strlen(qexpr) - 1);
    }

    char *enc_q = st_url_encode(qexpr);
    char url[1536];
    snprintf(url, sizeof(url),
             "https://www.ebi.ac.uk/europepmc/webservices/rest/search?query=%s&format=json&resultType=core&pageSize=%d&page=%d",
             enc_q ? enc_q : "", per_page, page);
    free(enc_q);

    char ckey_hash[65];
    st_sha256_hex(url, strlen(url), ckey_hash);
    char cache_key[96];
    snprintf(cache_key, sizeof(cache_key), "epmc:%s", ckey_hash);

    if (repo) {
        char *cached = st_repo_cache_get(repo, cache_key);
        if (cached) {
            int prc = st_parse_europe_pmc_json(cached, out_list, out_cnt, out_est);
            free(cached);
            return prc;
        }
    }

    StHttpResponse hresp;
    int tsec = req->timeout_sec > 0 ? req->timeout_sec : (cfg->per_request_timeout_sec < 10 ? cfg->per_request_timeout_sec : 10);
    int rc = st_http_get(url, "europe_pmc", NULL, 4U * 1024U * 1024U, tsec, 1, cancel_flag, &hresp);
    if (rc != 0 || !hresp.body) {
        if (warn_buf && warn_sz > 0) {
            snprintf(warn_buf, warn_sz, "Europe PMC: %s", hresp.error[0] ? hresp.error : "request failed");
        }
        st_http_response_free(&hresp);
        return -1;
    }

    if (repo) st_repo_cache_put(repo, cache_key, "europe_pmc", (const char *)hresp.body, 1800);
    int prc = st_parse_europe_pmc_json((const char *)hresp.body, out_list, out_cnt, out_est);
    st_http_response_free(&hresp);
    return prc;
}

static int compare_discovered_relevance(const void *a, const void *b, void *ctx) {
    bool sort_by_year = ctx && (*(const bool *)ctx);
    const StDiscoveredPaper *pa = (const StDiscoveredPaper *)a;
    const StDiscoveredPaper *pb = (const StDiscoveredPaper *)b;
    if (sort_by_year) {
        int ya = pa->has_year ? pa->year : 0;
        int yb = pb->has_year ? pb->year : 0;
        if (ya > yb) return -1;
        if (ya < yb) return 1;
    }
    if (pa->relevance_score > pb->relevance_score) return -1;
    if (pa->relevance_score < pb->relevance_score) return 1;
    if (pa->full_text_available != pb->full_text_available) return pa->full_text_available ? -1 : 1;
    return strcmp(pa->title ? pa->title : "", pb->title ? pb->title : "");
}

static void enrich_local_status(StRepository *repo, StDiscoveredPaper *p) {
    if (!repo || !p) return;
    st_repo_lock(repo);
    const StPaperRecord *rec = NULL;
    if (p->doi) rec = st_repo_find_by_doi(repo, p->doi);
    if (!rec && p->openalex_id) rec = st_repo_find_by_openalex_id(repo, p->openalex_id);
    if (!rec && p->arxiv_id) rec = st_repo_find_by_arxiv_id(repo, p->arxiv_id);
    if (!rec && p->pmcid) rec = st_repo_find_by_pmcid(repo, p->pmcid);
    if (!rec && p->core_id) rec = st_repo_find_by_core_id(repo, p->core_id);
    if (!rec && p->landing_url) rec = st_repo_find_by_source_url(repo, p->landing_url);
    if (!rec && p->title) rec = st_repo_find_by_title_year(repo, p->title, p->has_year, p->year);

    if (rec && rec->indexed) {
        free(p->indexing_status);
        p->indexing_status = st_strdup("indexed");
        free(p->local_paper_id);
        p->local_paper_id = st_strdup(rec->id);
        p->full_text_available = true;
    }
    st_repo_unlock(repo);
}

int st_academic_search(
    StRepository *repo,
    const StSearchRequest *req,
    const volatile int *cancel_flag,
    StSearchResponse *out_resp
) {
    if (!req || !req->query || !req->query[0] || !out_resp) return -1;
    memset(out_resp, 0, sizeof(*out_resp));

    StOnlineConfig cfg;
    st_load_online_config(&cfg);

    int page = req->page > 0 ? req->page : 1;
    int per_page = (req->per_page > 0 && req->per_page <= 50) ? req->per_page : 10;
    out_resp->page = page;
    out_resp->per_page = per_page;

    const char *prov = (req->provider && req->provider[0]) ? req->provider : "all";
    bool run_openalex = (strcmp(prov, "all") == 0 || strcmp(prov, "openalex") == 0);
    bool run_crossref = (strcmp(prov, "all") == 0 || strcmp(prov, "crossref") == 0);
    bool run_arxiv = (strcmp(prov, "all") == 0 || strcmp(prov, "arxiv") == 0);
    bool run_core = (strcmp(prov, "core") == 0) ||
                    (strcmp(prov, "all") == 0 && cfg.core_api_key[0] != '\0');
    bool run_epmc = (strcmp(prov, "europe_pmc") == 0) || (strcmp(prov, "all") == 0);
    bool run_s2 = (strcmp(prov, "semantic_scholar") == 0) ||
                  (strcmp(prov, "all") == 0 && cfg.semantic_scholar_api_key[0] != '\0');

    StDiscoveredPaper *merged = NULL;
    size_t merged_cnt = 0, merged_cap = 0;

    /* 1. OpenAlex (primary multidisciplinary provider) */
    if (run_openalex && !(cancel_flag && *cancel_flag)) {
        add_str_list(&out_resp->providers_searched, &out_resp->providers_searched_count, "openalex");
        StDiscoveredPaper *lst = NULL;
        size_t cnt = 0, est = 0;
        char warn[256] = {0};
        if (query_openalex(repo, req, &cfg, cancel_flag, &lst, &cnt, &est, warn, sizeof(warn)) == 0) {
            out_resp->total_raw_candidates += cnt;
            out_resp->estimated_catalog_total += est;
            append_papers(&merged, &merged_cnt, &merged_cap, lst, cnt);
        } else {
            out_resp->incomplete = true;
            add_str_list(&out_resp->warnings, &out_resp->warnings_count, warn[0] ? warn : "OpenAlex search failed.");
        }
    }

    /* 2. arXiv (open-access preprints with direct PDF) */
    if (run_arxiv && !(cancel_flag && *cancel_flag)) {
        add_str_list(&out_resp->providers_searched, &out_resp->providers_searched_count, "arxiv");
        StDiscoveredPaper *lst = NULL;
        size_t cnt = 0, est = 0;
        char warn[256] = {0};
        if (query_arxiv(repo, req, &cfg, cancel_flag, &lst, &cnt, &est, warn, sizeof(warn)) == 0) {
            out_resp->total_raw_candidates += cnt;
            out_resp->estimated_catalog_total += est;
            append_papers(&merged, &merged_cnt, &merged_cap, lst, cnt);
        } else {
            out_resp->incomplete = true;
            add_str_list(&out_resp->warnings, &out_resp->warnings_count, warn[0] ? warn : "arXiv search failed.");
        }
    }

    /* 3. Crossref (DOI & publication metadata) */
    if (run_crossref && !(cancel_flag && *cancel_flag)) {
        add_str_list(&out_resp->providers_searched, &out_resp->providers_searched_count, "crossref");
        StDiscoveredPaper *lst = NULL;
        size_t cnt = 0, est = 0;
        char warn[256] = {0};
        if (query_crossref(repo, req, &cfg, cancel_flag, &lst, &cnt, &est, warn, sizeof(warn)) == 0) {
            out_resp->total_raw_candidates += cnt;
            out_resp->estimated_catalog_total += est;
            append_papers(&merged, &merged_cnt, &merged_cap, lst, cnt);
        } else {
            out_resp->incomplete = true;
            add_str_list(&out_resp->warnings, &out_resp->warnings_count, warn[0] ? warn : "Crossref search failed.");
        }
    }

    /* 4. CORE API v3 */
    if (run_core && !(cancel_flag && *cancel_flag)) {
        add_str_list(&out_resp->providers_searched, &out_resp->providers_searched_count, "core");
        StDiscoveredPaper *lst = NULL;
        size_t cnt = 0, est = 0;
        char warn[256] = {0};
        if (query_core(repo, req, &cfg, cancel_flag, &lst, &cnt, &est, warn, sizeof(warn)) == 0) {
            out_resp->total_raw_candidates += cnt;
            out_resp->estimated_catalog_total += est;
            append_papers(&merged, &merged_cnt, &merged_cap, lst, cnt);
        } else {
            out_resp->incomplete = true;
            add_str_list(&out_resp->warnings, &out_resp->warnings_count, warn[0] ? warn : "CORE search failed.");
        }
    }

    /* 5. Europe PMC REST API */
    if (run_epmc && cfg.europe_pmc_enabled && !(cancel_flag && *cancel_flag)) {
        add_str_list(&out_resp->providers_searched, &out_resp->providers_searched_count, "europe_pmc");
        StDiscoveredPaper *lst = NULL;
        size_t cnt = 0, est = 0;
        char warn[256] = {0};
        if (query_europe_pmc(repo, req, &cfg, cancel_flag, &lst, &cnt, &est, warn, sizeof(warn)) == 0) {
            out_resp->total_raw_candidates += cnt;
            out_resp->estimated_catalog_total += est;
            append_papers(&merged, &merged_cnt, &merged_cap, lst, cnt);
        } else {
            out_resp->incomplete = true;
            add_str_list(&out_resp->warnings, &out_resp->warnings_count, warn[0] ? warn : "Europe PMC search failed.");
        }
    }

    /* 6. Semantic Scholar (optional) */
    if (run_s2 && !(cancel_flag && *cancel_flag)) {
        add_str_list(&out_resp->providers_searched, &out_resp->providers_searched_count, "semantic_scholar");
        StDiscoveredPaper *lst = NULL;
        size_t cnt = 0, est = 0;
        char warn[256] = {0};
        if (query_semantic_scholar(repo, req, &cfg, cancel_flag, &lst, &cnt, &est, warn, sizeof(warn)) == 0) {
            out_resp->total_raw_candidates += cnt;
            out_resp->estimated_catalog_total += est;
            append_papers(&merged, &merged_cnt, &merged_cap, lst, cnt);
        } else {
            out_resp->incomplete = true;
            add_str_list(&out_resp->warnings, &out_resp->warnings_count, warn[0] ? warn : "Semantic Scholar search failed.");
        }
    }

    /* Deduplicate candidates across providers via C hash table */
    merged_cnt = st_deduplicate_candidates(merged, merged_cnt);

    /* Apply post-filters (year range + open_access_only) consistently across all providers */
    size_t kept = 0;
    for (size_t i = 0; i < merged_cnt; i++) {
        bool ok = true;
        if (req->open_access_only && !merged[i].open_access) ok = false;
        if (req->year_from > 0 && (!merged[i].has_year || merged[i].year < req->year_from)) ok = false;
        if (req->year_to > 0 && (!merged[i].has_year || merged[i].year > req->year_to)) ok = false;
        if (!ok) {
            st_discovered_paper_free(&merged[i]);
        } else {
            if (kept != i) {
                merged[kept] = merged[i];
                memset(&merged[i], 0, sizeof(StDiscoveredPaper));
            }
            enrich_local_status(repo, &merged[kept]);
            kept++;
        }
    }
    merged_cnt = kept;

    /* Sort using explicit Merge Sort */
    bool sort_by_year = (req->sort && strcmp(req->sort, "year") == 0);
    if (merged_cnt > 1) {
        st_merge_sort(merged, merged_cnt, sizeof(StDiscoveredPaper), compare_discovered_relevance, &sort_by_year);
    }

    out_resp->papers = merged;
    out_resp->count = merged_cnt;
    return 0;
}

/* ============================================================================
 * 7. JSON Serialization & Provider Status
 * ============================================================================ */

cJSON *st_discovered_paper_to_json(const StDiscoveredPaper *p) {
    if (!p) return NULL;
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "title", p->title ? p->title : "Untitled");
    if (p->authors_array) {
        cJSON_AddItemToObject(o, "authors", cJSON_Duplicate(p->authors_array, true));
    } else {
        cJSON *arr = cJSON_CreateArray();
        if (p->authors_csv && *p->authors_csv) cJSON_AddItemToArray(arr, cJSON_CreateString(p->authors_csv));
        cJSON_AddItemToObject(o, "authors", arr);
    }
    if (p->has_year) cJSON_AddNumberToObject(o, "year", p->year);
    else cJSON_AddNullToObject(o, "year");
    if (p->abstract_text) cJSON_AddStringToObject(o, "abstract", p->abstract_text);
    else cJSON_AddNullToObject(o, "abstract");
    if (p->doi) cJSON_AddStringToObject(o, "doi", p->doi);
    else cJSON_AddNullToObject(o, "doi");
    if (p->openalex_id) cJSON_AddStringToObject(o, "openalex_id", p->openalex_id);
    else cJSON_AddNullToObject(o, "openalex_id");
    if (p->arxiv_id) cJSON_AddStringToObject(o, "arxiv_id", p->arxiv_id);
    else cJSON_AddNullToObject(o, "arxiv_id");
    if (p->semantic_scholar_id) cJSON_AddStringToObject(o, "semantic_scholar_id", p->semantic_scholar_id);
    else cJSON_AddNullToObject(o, "semantic_scholar_id");
    if (p->pmcid) cJSON_AddStringToObject(o, "pmcid", p->pmcid);
    else cJSON_AddNullToObject(o, "pmcid");
    if (p->core_id) cJSON_AddStringToObject(o, "core_id", p->core_id);
    else cJSON_AddNullToObject(o, "core_id");
    if (p->subject) cJSON_AddStringToObject(o, "subject", p->subject);
    else cJSON_AddNullToObject(o, "subject");
    if (p->venue) cJSON_AddStringToObject(o, "venue", p->venue);
    else cJSON_AddNullToObject(o, "venue");
    cJSON_AddStringToObject(o, "provider", p->provider ? p->provider : "openalex");
    cJSON_AddBoolToObject(o, "open_access", p->open_access);
    if (p->oa_status) cJSON_AddStringToObject(o, "oa_status", p->oa_status);
    else cJSON_AddNullToObject(o, "oa_status");
    if (p->license_info) cJSON_AddStringToObject(o, "license", p->license_info);
    else cJSON_AddNullToObject(o, "license");
    if (p->landing_url) cJSON_AddStringToObject(o, "landing_url", p->landing_url);
    else cJSON_AddNullToObject(o, "landing_url");
    if (p->pdf_url) cJSON_AddStringToObject(o, "pdf_url", p->pdf_url);
    else cJSON_AddNullToObject(o, "pdf_url");
    if (p->fulltext_xml_url) cJSON_AddStringToObject(o, "fulltext_xml_url", p->fulltext_xml_url);
    else cJSON_AddNullToObject(o, "fulltext_xml_url");
    cJSON_AddBoolToObject(o, "full_text_available", p->full_text_available);
    cJSON_AddStringToObject(o, "indexing_status", p->indexing_status ? p->indexing_status : "metadata_only");
    if (p->local_paper_id) cJSON_AddStringToObject(o, "local_paper_id", p->local_paper_id);
    else cJSON_AddNullToObject(o, "local_paper_id");
    cJSON_AddNumberToObject(o, "relevance_score", floor(p->relevance_score * 100.0 + 0.5) / 100.0);
    return o;
}

cJSON *st_search_response_to_json(const StSearchResponse *resp) {
    cJSON *root = cJSON_CreateObject();
    cJSON_AddNumberToObject(root, "page", resp->page);
    cJSON_AddNumberToObject(root, "per_page", resp->per_page);
    cJSON_AddNumberToObject(root, "discovered_count", (double)resp->count);
    cJSON_AddNumberToObject(root, "total_raw_candidates", (double)resp->total_raw_candidates);
    cJSON_AddNumberToObject(root, "estimated_catalog_total", (double)resp->estimated_catalog_total);
    cJSON_AddBoolToObject(root, "incomplete", resp->incomplete);

    cJSON *provs = cJSON_AddArrayToObject(root, "providers_searched");
    for (size_t i = 0; i < resp->providers_searched_count; i++) {
        cJSON_AddItemToArray(provs, cJSON_CreateString(resp->providers_searched[i]));
    }
    cJSON *warns = cJSON_AddArrayToObject(root, "warnings");
    for (size_t i = 0; i < resp->warnings_count; i++) {
        cJSON_AddItemToArray(warns, cJSON_CreateString(resp->warnings[i]));
    }

    cJSON *arr = cJSON_AddArrayToObject(root, "papers");
    for (size_t i = 0; i < resp->count; i++) {
        cJSON_AddItemToArray(arr, st_discovered_paper_to_json(&resp->papers[i]));
    }

    cJSON_AddStringToObject(
        root, "catalog_notice",
        "Global discovery queries external academic metadata catalogs. Discovered papers are NOT "
        "automatically indexed; only papers with legally accessible full text that are explicitly "
        "imported and indexed participate in similarity comparisons."
    );
    return root;
}

int st_discovered_paper_from_json(const cJSON *obj, StDiscoveredPaper *out) {
    if (!obj || !cJSON_IsObject(obj) || !out) return -1;
    memset(out, 0, sizeof(*out));
    out->title = st_strdup(jstr(obj, "title") ? jstr(obj, "title") : "Imported Academic Paper");
    const cJSON *auths = cJSON_GetObjectItemCaseSensitive(obj, "authors");
    if (cJSON_IsArray(auths)) {
        out->authors_array = cJSON_Duplicate(auths, true);
        char abuf[2048] = {0};
        int n = cJSON_GetArraySize(auths);
        for (int i = 0; i < n && i < 20; i++) {
            const cJSON *it = cJSON_GetArrayItem(auths, i);
            if (cJSON_IsString(it) && it->valuestring) {
                if (abuf[0]) strncat(abuf, ", ", sizeof(abuf) - strlen(abuf) - 1);
                strncat(abuf, it->valuestring, sizeof(abuf) - strlen(abuf) - 1);
            }
        }
        out->authors_csv = st_strdup(abuf[0] ? abuf : "Unknown Author");
    } else if (jstr(obj, "authors_csv")) {
        out->authors_csv = st_strdup(jstr(obj, "authors_csv"));
    } else {
        out->authors_csv = st_strdup("Unknown Author");
    }

    const cJSON *yr = cJSON_GetObjectItemCaseSensitive(obj, "year");
    if (cJSON_IsNumber(yr) && yr->valueint >= 1800 && yr->valueint <= 2100) {
        out->has_year = 1;
        out->year = yr->valueint;
    }
    if (jstr(obj, "abstract")) out->abstract_text = st_strdup(jstr(obj, "abstract"));
    if (jstr(obj, "doi")) {
        char nd[256];
        st_normalize_doi(jstr(obj, "doi"), nd, sizeof(nd));
        if (nd[0]) out->doi = st_strdup(nd);
    }
    if (jstr(obj, "openalex_id")) out->openalex_id = st_strdup(jstr(obj, "openalex_id"));
    if (jstr(obj, "arxiv_id")) out->arxiv_id = st_strdup(jstr(obj, "arxiv_id"));
    if (jstr(obj, "semantic_scholar_id")) out->semantic_scholar_id = st_strdup(jstr(obj, "semantic_scholar_id"));
    if (jstr(obj, "pmcid")) out->pmcid = st_strdup(jstr(obj, "pmcid"));
    if (jstr(obj, "core_id")) out->core_id = st_strdup(jstr(obj, "core_id"));
    if (jstr(obj, "subject")) out->subject = st_strdup(jstr(obj, "subject"));
    if (jstr(obj, "venue")) out->venue = st_strdup(jstr(obj, "venue"));
    out->provider = st_strdup(jstr(obj, "provider") ? jstr(obj, "provider") : "openalex");
    out->open_access = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(obj, "open_access"));
    if (jstr(obj, "oa_status")) out->oa_status = st_strdup(jstr(obj, "oa_status"));
    if (jstr(obj, "license")) out->license_info = st_strdup(jstr(obj, "license"));
    if (jstr(obj, "landing_url")) out->landing_url = st_strdup(jstr(obj, "landing_url"));
    if (jstr(obj, "pdf_url")) out->pdf_url = st_strdup(jstr(obj, "pdf_url"));
    if (jstr(obj, "fulltext_xml_url")) out->fulltext_xml_url = st_strdup(jstr(obj, "fulltext_xml_url"));
    out->full_text_available = (out->pdf_url != NULL || out->arxiv_id != NULL || out->fulltext_xml_url != NULL);
    out->indexing_status = st_strdup(out->full_text_available ? "full_text_available" : "metadata_only");
    return 0;
}

cJSON *st_academic_providers_status_json(void) {
    StOnlineConfig cfg;
    st_load_online_config(&cfg);
    cJSON *root = cJSON_CreateObject();
    cJSON *provs = cJSON_AddArrayToObject(root, "providers");

    cJSON *p1 = cJSON_CreateObject();
    cJSON_AddStringToObject(p1, "id", "openalex");
    cJSON_AddStringToObject(p1, "name", "OpenAlex");
    cJSON_AddStringToObject(p1, "role", "Primary multidisciplinary catalog");
    cJSON_AddBoolToObject(p1, "enabled", true);
    cJSON_AddBoolToObject(p1, "api_key_configured", cfg.openalex_api_key[0] != '\0');
    cJSON_AddItemToArray(provs, p1);

    cJSON *p2 = cJSON_CreateObject();
    cJSON_AddStringToObject(p2, "id", "arxiv");
    cJSON_AddStringToObject(p2, "name", "arXiv");
    cJSON_AddStringToObject(p2, "role", "Open-access preprints and full-text PDFs");
    cJSON_AddBoolToObject(p2, "enabled", true);
    cJSON_AddBoolToObject(p2, "api_key_configured", true);
    cJSON_AddItemToArray(provs, p2);

    cJSON *p3 = cJSON_CreateObject();
    cJSON_AddStringToObject(p3, "id", "crossref");
    cJSON_AddStringToObject(p3, "name", "Crossref");
    cJSON_AddStringToObject(p3, "role", "DOI and scholarly publication metadata");
    cJSON_AddBoolToObject(p3, "enabled", true);
    cJSON_AddBoolToObject(p3, "polite_pool_configured", cfg.crossref_mailto[0] != '\0');
    cJSON_AddItemToArray(provs, p3);

    cJSON *p4 = cJSON_CreateObject();
    cJSON_AddStringToObject(p4, "id", "core");
    cJSON_AddStringToObject(p4, "name", "CORE");
    cJSON_AddStringToObject(p4, "role", "Open-access full-text aggregator (API v3)");
    cJSON_AddBoolToObject(p4, "enabled", true);
    cJSON_AddBoolToObject(p4, "api_key_configured", cfg.core_api_key[0] != '\0');
    cJSON_AddItemToArray(provs, p4);

    cJSON *p5 = cJSON_CreateObject();
    cJSON_AddStringToObject(p5, "id", "europe_pmc");
    cJSON_AddStringToObject(p5, "name", "Europe PMC");
    cJSON_AddStringToObject(p5, "role", "Life sciences, medicine, biology & JATS XML full text");
    cJSON_AddBoolToObject(p5, "enabled", cfg.europe_pmc_enabled);
    cJSON_AddBoolToObject(p5, "api_key_configured", true);
    cJSON_AddItemToArray(provs, p5);

    cJSON *p6 = cJSON_CreateObject();
    cJSON_AddStringToObject(p6, "id", "unpaywall");
    cJSON_AddStringToObject(p6, "name", "Unpaywall");
    cJSON_AddStringToObject(p6, "role", "Optional DOI open-access full-text resolver");
    cJSON_AddBoolToObject(p6, "enabled", cfg.unpaywall_email[0] != '\0');
    cJSON_AddBoolToObject(p6, "email_configured", cfg.unpaywall_email[0] != '\0');
    cJSON_AddItemToArray(provs, p6);

    cJSON *p7 = cJSON_CreateObject();
    cJSON_AddStringToObject(p7, "id", "semantic_scholar");
    cJSON_AddStringToObject(p7, "name", "Semantic Scholar");
    cJSON_AddStringToObject(p7, "role", "Optional academic graph search");
    cJSON_AddBoolToObject(p7, "enabled", cfg.semantic_scholar_api_key[0] != '\0');
    cJSON_AddBoolToObject(p7, "api_key_configured", cfg.semantic_scholar_api_key[0] != '\0');
    cJSON_AddItemToArray(provs, p7);

    cJSON *limits = cJSON_AddObjectToObject(root, "defaults");
    cJSON_AddNumberToObject(limits, "max_queries", cfg.max_queries);
    cJSON_AddNumberToObject(limits, "max_candidates_per_query", cfg.max_candidates_per_query);
    cJSON_AddNumberToObject(limits, "max_downloads", cfg.max_downloads);
    cJSON_AddNumberToObject(limits, "max_disk_mb", cfg.max_disk_mb);
    cJSON_AddNumberToObject(limits, "bulk_max_disk_mb", cfg.bulk_max_disk_mb);
    cJSON_AddNumberToObject(limits, "online_timeout_sec", cfg.online_timeout_sec);
    return root;
}
