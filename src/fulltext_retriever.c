#define _POSIX_C_SOURCE 200809L

#include "st_fulltext_retriever.h"
#include "st_doc_parser.h"
#include "st_http_client.h"
#include "st_platform.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static double now_ms(void) {
    return st_monotonic_ms_f64();
}

static void set_outcome(StRetrieveOutcome *o, const char *status, const char *msg) {
    if (!o) return;
    snprintf(o->indexing_status, sizeof(o->indexing_status), "%s", status ? status : "import_failed");
    snprintf(o->message, sizeof(o->message), "%s", msg ? msg : "Full-text import failed.");
}

const char *st_detect_valid_fulltext_format(
    const unsigned char *bytes,
    size_t len,
    const char *content_type
) {
    if (!bytes || len < 5) return NULL;

    /* 1. PDF magic header within first 1024 bytes */
    size_t scan_lim = len < 1024 ? len : 1024;
    for (size_t i = 0; i + 5 <= scan_lim; i++) {
        if (memcmp(bytes + i, "%PDF-", 5) == 0) {
            return "pdf";
        }
    }

    /* 2. Reject HTML pages (paywalls, login walls, splash pages) */
    if (content_type && (strncasecmp(content_type, "text/html", 9) == 0 ||
                         strncasecmp(content_type, "application/xhtml", 17) == 0)) {
        return NULL;
    }

    size_t skip = 0;
    while (skip < len && isspace(bytes[skip])) skip++;
    if (skip + 15 <= len &&
        (strncasecmp((const char *)(bytes + skip), "<!doctype html", 14) == 0 ||
         strncasecmp((const char *)(bytes + skip), "<html", 5) == 0)) {
        return NULL;
    }

    /* 3. JATS full-text XML (Europe PMC /{PMCID}/fullTextXML) */
    if (len >= 200) {
        size_t xscan = len < 2048 ? len : 2048;
        char head[2049];
        memcpy(head, bytes, xscan);
        head[xscan] = '\0';
        if ((strstr(head, "<article") != NULL || strstr(head, "<pmc-articleset") != NULL) &&
            (strstr(head, "<body>") != NULL || strstr(head, "<body ") != NULL ||
             strstr(head, "<article-meta") != NULL)) {
            return "xml";
        }
    }

    /* 4. Genuine plain text */
    if (content_type && strncasecmp(content_type, "text/plain", 10) == 0 && len >= 200) {
        return "txt";
    }

    return NULL;
}

/* Pure-C JATS XML text extractor for Europe PMC fullTextXML */
char *st_extract_jats_xml_text(const char *xml, size_t xml_len, size_t *out_len) {
    if (out_len) *out_len = 0;
    if (!xml || xml_len == 0) return NULL;

    /* Require actual <body> section so metadata-only XML is never treated as full text */
    const char *body_start = strstr(xml, "<body");
    if (!body_start) return NULL;

    size_t cap = xml_len / 2 + 1024;
    char *out = (char *)malloc(cap);
    if (!out) return NULL;
    size_t w = 0;

    /* Extract from <article-title>, <abstract>, and <body> (skipping <ref-list> / <back>) */
    const char *scan_start = strstr(xml, "<article-title");
    if (!scan_start || scan_start > body_start) scan_start = body_start;
    const char *body_end = strstr(body_start, "</body>");
    const char *scan_end = body_end ? (body_end + 7) : (xml + xml_len);

    bool in_tag = false;
    bool prev_ws = true;
    char tag_buf[64];
    size_t tag_len = 0;
    bool skip_subtree = false;
    char skip_tag[32] = {0};

    for (const char *p = scan_start; p < scan_end; p++) {
        if (w + 16 >= cap) {
            cap *= 2;
            char *g = (char *)realloc(out, cap);
            if (!g) { free(out); return NULL; }
            out = g;
        }
        char c = *p;
        if (c == '<') {
            in_tag = true;
            tag_len = 0;
            continue;
        }
        if (c == '>') {
            in_tag = false;
            tag_buf[tag_len] = '\0';
            /* Trim attributes from tag name */
            char *sp = strpbrk(tag_buf, " \t\r\n");
            if (sp) *sp = '\0';

            if (!skip_subtree) {
                if (strcmp(tag_buf, "table-wrap") == 0 || strcmp(tag_buf, "ref-list") == 0 ||
                    strcmp(tag_buf, "tex-math") == 0 || strcmp(tag_buf, "mml:math") == 0) {
                    skip_subtree = true;
                    snprintf(skip_tag, sizeof(skip_tag), "/%s", tag_buf);
                } else if (strcmp(tag_buf, "/p") == 0 || strcmp(tag_buf, "/title") == 0 ||
                           strcmp(tag_buf, "/sec") == 0 || strcmp(tag_buf, "/abstract") == 0 ||
                           strcmp(tag_buf, "/article-title") == 0) {
                    if (w > 0 && out[w - 1] != '\n') {
                        out[w++] = '\n';
                        out[w++] = '\n';
                        prev_ws = true;
                    }
                } else if (!prev_ws && w > 0) {
                    out[w++] = ' ';
                    prev_ws = true;
                }
            } else if (strcmp(tag_buf, skip_tag) == 0) {
                skip_subtree = false;
                skip_tag[0] = '\0';
            }
            continue;
        }
        if (in_tag) {
            if (tag_len + 1 < sizeof(tag_buf)) tag_buf[tag_len++] = c;
            continue;
        }
        if (skip_subtree) continue;

        /* Decode basic XML entities */
        if (c == '&') {
            if (strncmp(p, "&amp;", 5) == 0) { out[w++] = '&'; p += 4; prev_ws = false; continue; }
            if (strncmp(p, "&lt;", 4) == 0) { out[w++] = '<'; p += 3; prev_ws = false; continue; }
            if (strncmp(p, "&gt;", 4) == 0) { out[w++] = '>'; p += 3; prev_ws = false; continue; }
            if (strncmp(p, "&quot;", 6) == 0) { out[w++] = '"'; p += 5; prev_ws = false; continue; }
            if (strncmp(p, "&apos;", 6) == 0) { out[w++] = '\''; p += 5; prev_ws = false; continue; }
            if (strncmp(p, "&#", 2) == 0) {
                const char *semi = strchr(p, ';');
                if (semi && (size_t)(semi - p) <= 10) {
                    out[w++] = ' ';
                    p = semi;
                    prev_ws = true;
                    continue;
                }
            }
        }

        if (isspace((unsigned char)c)) {
            if (!prev_ws && w > 0) {
                out[w++] = ' ';
                prev_ws = true;
            }
        } else {
            out[w++] = c;
            prev_ws = false;
        }
    }

    while (w > 0 && isspace((unsigned char)out[w - 1])) w--;
    out[w] = '\0';
    if (w < 200) {
        free(out);
        return NULL;
    }
    if (out_len) *out_len = w;
    return out;
}

static size_t count_rough_words(const char *s, size_t len) {
    size_t words = 0;
    bool in_w = false;
    for (size_t i = 0; i < len; i++) {
        if (isalnum((unsigned char)s[i])) {
            if (!in_w) { words++; in_w = true; }
        } else {
            in_w = false;
        }
    }
    return words;
}

static void add_unique_url(char urls[][1024], size_t *cnt, size_t max_urls, const char *raw) {
    if (!raw || !*raw || *cnt >= max_urls) return;
    char norm[1024] = {0};
    if (strncmp(raw, "https://", 8) == 0) {
        snprintf(norm, sizeof(norm), "%s", raw);
    } else if (strncmp(raw, "http://", 7) == 0) {
        snprintf(norm, sizeof(norm), "https://%s", raw + 7);
    } else {
        return;
    }
    for (size_t i = 0; i < *cnt; i++) {
        if (strcmp(urls[i], norm) == 0) return;
    }
    snprintf(urls[(*cnt)++], 1024, "%s", norm);
}

/* Extract a legal PDF link from an Open-Access institutional repository HTML landing page
 * (e.g., DSpace / EPrints / Highwire / JMLR <meta name="citation_pdf_url" content="...">
 * or <link rel="alternate" type="application/pdf" href="...">).
 * Strictly NEVER bypasses paywalls or login walls; only reads public OA metadata tags.
 */
static bool extract_oa_pdf_link_from_html(
    const char *html,
    size_t html_len,
    const char *base_url,
    char *out_url,
    size_t out_sz
) {
    if (!html || html_len < 32 || !out_url || out_sz == 0) return false;
    out_url[0] = '\0';

    /* Look for meta tag with citation_pdf_url (standard Google Scholar / DSpace / JMLR tag) */
    const char *p = html;
    const char *end = html + html_len;
    while (p < end) {
        const char *tag = strstr(p, "<meta");
        if (!tag) tag = strstr(p, "<META");
        if (!tag || tag >= end) break;
        const char *close = strchr(tag, '>');
        if (!close || close >= end) break;
        size_t tlen = (size_t)(close - tag + 1);
        if (tlen < 1024) {
            char tbuf[1024];
            memcpy(tbuf, tag, tlen);
            tbuf[tlen] = '\0';
            char lower[1024];
            for (size_t i = 0; i <= tlen; i++) lower[i] = (char)tolower((unsigned char)tbuf[i]);
            if (strstr(lower, "citation_pdf_url") != NULL || strstr(lower, "eprints.document_url") != NULL) {
                const char *cp = strstr(lower, "content=");
                if (cp) {
                    size_t off = (size_t)(cp - lower) + 8;
                    char quote = tbuf[off];
                    if (quote == '"' || quote == '\'') {
                        off++;
                        const char *vs = tbuf + off;
                        const char *ve = strchr(vs, quote);
                        if (ve && ve > vs) {
                            char raw_u[1024];
                            size_t ulen = (size_t)(ve - vs);
                            if (ulen >= sizeof(raw_u)) ulen = sizeof(raw_u) - 1;
                            memcpy(raw_u, vs, ulen);
                            raw_u[ulen] = '\0';
                            if (strncmp(raw_u, "https://", 8) == 0) {
                                snprintf(out_url, out_sz, "%s", raw_u);
                                return true;
                            } else if (strncmp(raw_u, "http://", 7) == 0) {
                                snprintf(out_url, out_sz, "https://%s", raw_u + 7);
                                return true;
                            } else if (raw_u[0] == '/' && base_url) {
                                const char *as = strstr(base_url, "://");
                                const char *path = as ? strchr(as + 3, '/') : NULL;
                                size_t olen = path ? (size_t)(path - base_url) : strlen(base_url);
                                snprintf(out_url, out_sz, "%.*s%s", (int)olen, base_url, raw_u);
                                return true;
                            }
                        }
                    }
                }
            }
        }
        p = close + 1;
    }

    /* Fallback: look for direct DSpace /bitstream/.../.pdf or JMLR /papers/volume.../.pdf href */
    p = html;
    while (p < end) {
        const char *href = strstr(p, "href=");
        if (!href || href >= end) break;
        href += 5;
        char q = *href;
        if (q != '"' && q != '\'') { p = href; continue; }
        href++;
        const char *hend = strchr(href, q);
        if (!hend || hend >= end) break;
        size_t ulen = (size_t)(hend - href);
        if (ulen >= 6 && ulen < 900) {
            char raw_u[1024];
            memcpy(raw_u, href, ulen);
            raw_u[ulen] = '\0';
            /* Only accept explicit .pdf paths on open repository / JMLR / bitstream links */
            if (strstr(raw_u, ".pdf") != NULL &&
                (strstr(raw_u, "/bitstream/") != NULL || strstr(raw_u, "/download") != NULL ||
                 strstr(raw_u, "/papers/") != NULL || strstr(raw_u, "/files/") != NULL ||
                 strstr(raw_u, "/pdf/") != NULL)) {
                if (strncmp(raw_u, "https://", 8) == 0) {
                    snprintf(out_url, out_sz, "%s", raw_u);
                    return true;
                } else if (strncmp(raw_u, "http://", 7) == 0) {
                    snprintf(out_url, out_sz, "https://%s", raw_u + 7);
                    return true;
                } else if (raw_u[0] == '/' && base_url) {
                    const char *as = strstr(base_url, "://");
                    const char *path = as ? strchr(as + 3, '/') : NULL;
                    size_t olen = path ? (size_t)(path - base_url) : strlen(base_url);
                    snprintf(out_url, out_sz, "%.*s%s", (int)olen, base_url, raw_u);
                    return true;
                }
            }
        }
        p = hend + 1;
    }

    return false;
}

static void build_candidate_urls(
    StRepository *repo,
    const StDiscoveredPaper *cand,
    bool allow_secondary_lookup,
    const volatile int *cancel_flag,
    char urls[][1024],
    size_t *out_count,
    size_t max_urls,
    char oa_landings[][1024],
    size_t *out_landing_count,
    size_t max_landings,
    char *out_license,
    size_t lic_sz
) {
    *out_count = 0;
    if (out_landing_count) *out_landing_count = 0;
    if (out_license && lic_sz > 0) {
        snprintf(out_license, lic_sz, "%s", cand->license_info ? cand->license_info : "");
    }

    /* 1. Direct arXiv PDF (highly reliable legal OA source) */
    if (cand->arxiv_id && cand->arxiv_id[0]) {
        char clean_aid[64];
        char err[64];
        if (st_validate_arxiv_input(cand->arxiv_id, clean_aid, sizeof(clean_aid), err, sizeof(err)) == 0) {
            char au[256];
            snprintf(au, sizeof(au), "https://arxiv.org/pdf/%s.pdf", clean_aid);
            add_unique_url(urls, out_count, max_urls, au);
        }
    }

    /* 2. Europe PMC official JATS fullTextXML (fast, structured, no pdftotext needed) */
    if (cand->fulltext_xml_url && cand->fulltext_xml_url[0]) {
        add_unique_url(urls, out_count, max_urls, cand->fulltext_xml_url);
    } else if (cand->pmcid && cand->pmcid[0]) {
        char xurl[256];
        snprintf(xurl, sizeof(xurl), "https://www.ebi.ac.uk/europepmc/webservices/rest/%s/fullTextXML", cand->pmcid);
        add_unique_url(urls, out_count, max_urls, xurl);
    }

    /* 3. Candidate's own verified PDF URLs (primary + all OpenAlex/Unpaywall alternates) */
    if (cand->pdf_url && cand->pdf_url[0]) {
        add_unique_url(urls, out_count, max_urls, cand->pdf_url);
    }
    for (size_t i = 0; i < cand->alt_pdf_count && i < 8; i++) {
        if (cand->alt_pdf_urls[i]) add_unique_url(urls, out_count, max_urls, cand->alt_pdf_urls[i]);
    }
    if (oa_landings && out_landing_count) {
        for (size_t i = 0; i < cand->oa_landing_count && i < 4; i++) {
            if (cand->oa_landing_urls[i]) {
                add_unique_url(oa_landings, out_landing_count, max_landings, cand->oa_landing_urls[i]);
            }
        }
    }

    /* 4. Unpaywall multi-location DOI lookup (when email configured) */
    if (allow_secondary_lookup && *out_count < max_urls && cand->doi && cand->doi[0]) {
        char up_pdfs[4][1024];
        size_t up_pcnt = 0;
        char up_lands[4][1024];
        size_t up_lcnt = 0;
        char up_lic[128] = {0};
        if (st_unpaywall_lookup_doi_multi(repo, cand->doi, cancel_flag,
                                          up_pdfs, 4, &up_pcnt,
                                          up_lands, 4, &up_lcnt,
                                          up_lic, sizeof(up_lic)) == 0) {
            for (size_t i = 0; i < up_pcnt; i++) add_unique_url(urls, out_count, max_urls, up_pdfs[i]);
            if (oa_landings && out_landing_count) {
                for (size_t i = 0; i < up_lcnt; i++) add_unique_url(oa_landings, out_landing_count, max_landings, up_lands[i]);
            }
            if (up_lic[0] && out_license && !out_license[0]) snprintf(out_license, lic_sz, "%s", up_lic);
        }
    }

    /* 5. Europe PMC DOI lookup (free, fast, recovers PMC JATS XML & OA PDFs for life-science/sensors papers) */
    if (allow_secondary_lookup && *out_count < max_urls && cand->doi && cand->doi[0] &&
        !cand->pmcid && !(cancel_flag && *cancel_flag)) {
        StSearchRequest req;
        memset(&req, 0, sizeof(req));
        req.query = cand->doi;
        req.field = "doi";
        req.provider = "europe_pmc";
        req.open_access_only = true;
        req.page = 1;
        req.per_page = 1;
        req.timeout_sec = 8;
        StSearchResponse sr;
        if (st_academic_search(repo, &req, cancel_flag, &sr) == 0) {
            if (sr.count > 0) {
                if (sr.papers[0].fulltext_xml_url) add_unique_url(urls, out_count, max_urls, sr.papers[0].fulltext_xml_url);
                if (sr.papers[0].pdf_url) add_unique_url(urls, out_count, max_urls, sr.papers[0].pdf_url);
            }
            st_search_response_free(&sr);
        }
    }

    /* 6. Semantic Scholar DOI lookup for legal openAccessPdf / arXiv / PMC (when direct PDF not yet found) */
    if (allow_secondary_lookup && *out_count == 0 && cand->doi && cand->doi[0] && !(cancel_flag && *cancel_flag)) {
        char s2_pdf[1024] = {0};
        char s2_aid[64] = {0};
        char s2_pmc[48] = {0};
        if (st_semantic_scholar_lookup_doi(repo, cand->doi, cancel_flag,
                                           s2_pdf, sizeof(s2_pdf),
                                           s2_aid, sizeof(s2_aid),
                                           s2_pmc, sizeof(s2_pmc)) == 0) {
            if (s2_aid[0]) {
                char au[256];
                snprintf(au, sizeof(au), "https://arxiv.org/pdf/%s.pdf", s2_aid);
                add_unique_url(urls, out_count, max_urls, au);
            }
            if (s2_pmc[0]) {
                char xurl[256];
                snprintf(xurl, sizeof(xurl), "https://www.ebi.ac.uk/europepmc/webservices/rest/%s/fullTextXML", s2_pmc);
                add_unique_url(urls, out_count, max_urls, xurl);
            }
            if (s2_pdf[0]) add_unique_url(urls, out_count, max_urls, s2_pdf);
        }
    }

    /* 7. OpenAlex DOI lookup when no URL exists or a non-OpenAlex provider supplied the candidate */
    if (allow_secondary_lookup && *out_count < max_urls && cand->doi && cand->doi[0] &&
        (*out_count == 0 || !cand->provider || strcmp(cand->provider, "openalex") != 0) &&
        !(cancel_flag && *cancel_flag)) {
        StSearchRequest req;
        memset(&req, 0, sizeof(req));
        req.query = cand->doi;
        req.field = "doi";
        req.provider = "openalex";
        req.page = 1;
        req.per_page = 1;
        req.timeout_sec = 10;
        StSearchResponse sr;
        if (st_academic_search(repo, &req, cancel_flag, &sr) == 0) {
            if (sr.count > 0) {
                if (sr.papers[0].fulltext_xml_url) add_unique_url(urls, out_count, max_urls, sr.papers[0].fulltext_xml_url);
                if (sr.papers[0].pdf_url) add_unique_url(urls, out_count, max_urls, sr.papers[0].pdf_url);
                for (size_t j = 0; j < sr.papers[0].alt_pdf_count && j < 8; j++) {
                    if (sr.papers[0].alt_pdf_urls[j]) add_unique_url(urls, out_count, max_urls, sr.papers[0].alt_pdf_urls[j]);
                }
                if (oa_landings && out_landing_count) {
                    for (size_t j = 0; j < sr.papers[0].oa_landing_count && j < 4; j++) {
                        if (sr.papers[0].oa_landing_urls[j]) {
                            add_unique_url(oa_landings, out_landing_count, max_landings, sr.papers[0].oa_landing_urls[j]);
                        }
                    }
                }
                if (sr.papers[0].license_info && out_license && !out_license[0]) {
                    snprintf(out_license, lic_sz, "%s", sr.papers[0].license_info);
                }
            }
            st_search_response_free(&sr);
        }
    }
}

int st_retrieve_and_index_paper_ex(
    StRepository *repo,
    const StDiscoveredPaper *candidate,
    const char *subject_tag,
    int max_disk_mb_override,
    bool keep_raw_file,
    size_t min_word_count,
    int timeout_sec,
    const volatile int *cancel_flag,
    StRetrieveOutcome *out_outcome
) {
    if (!out_outcome) return -1;
    memset(out_outcome, 0, sizeof(*out_outcome));
    if (!repo || !candidate) {
        set_outcome(out_outcome, "import_failed", "Invalid paper retrieval request.");
        return -1;
    }

    if (cancel_flag && *cancel_flag) {
        out_outcome->cancelled = true;
        set_outcome(out_outcome, "import_failed", "Import cancelled.");
        return -1;
    }

    double t_start = now_ms();

    /* Step 1: Check local repository cache/deduplication before any network call */
    st_repo_lock(repo);
    const StPaperRecord *existing = NULL;
    if (candidate->doi) existing = st_repo_find_by_doi(repo, candidate->doi);
    if (!existing && candidate->openalex_id) existing = st_repo_find_by_openalex_id(repo, candidate->openalex_id);
    if (!existing && candidate->arxiv_id) existing = st_repo_find_by_arxiv_id(repo, candidate->arxiv_id);
    if (!existing && candidate->pmcid) existing = st_repo_find_by_pmcid(repo, candidate->pmcid);
    if (!existing && candidate->core_id) existing = st_repo_find_by_core_id(repo, candidate->core_id);
    if (!existing && candidate->landing_url) existing = st_repo_find_by_source_url(repo, candidate->landing_url);
    if (!existing && candidate->title) {
        existing = st_repo_find_by_title_year(repo, candidate->title, candidate->has_year, candidate->year);
    }
    if (existing && existing->indexed) {
        out_outcome->success = true;
        out_outcome->was_already_indexed = true;
        snprintf(out_outcome->paper_id, sizeof(out_outcome->paper_id), "%s", existing->id);
        set_outcome(out_outcome, "indexed", "Paper is already cached and indexed in the local repository.");
        st_repo_unlock(repo);
        return 0;
    }
    st_repo_unlock(repo);

    /* Step 2: Enforce disk usage budget */
    StOnlineConfig cfg;
    st_load_online_config(&cfg);
    int disk_cap_mb = max_disk_mb_override > 0 ? max_disk_mb_override : cfg.max_disk_mb;
    StStorageStats sstats;
    if (st_repo_get_storage_stats(repo, &sstats) == 0) {
        size_t max_disk_bytes = (size_t)disk_cap_mb * 1024U * 1024U;
        if (sstats.total_storage_bytes >= max_disk_bytes) {
            set_outcome(out_outcome, "import_failed",
                        "Local repository storage reached configured disk budget.");
            return -1;
        }
    }

    /* Step 3: Resolve legal open-access full-text URLs + OA repository landing pages */
    char urls[12][1024];
    size_t url_cnt = 0;
    char oa_landings[6][1024];
    size_t oa_land_cnt = 0;
    char resolved_license[256] = {0};
    bool allow_secondary = (max_disk_mb_override <= 0); /* Skip extra API lookups in high-throughput bulk mode if URL already known */
    build_candidate_urls(repo, candidate, allow_secondary, cancel_flag,
                         urls, &url_cnt, 12,
                         oa_landings, &oa_land_cnt, 6,
                         resolved_license, sizeof(resolved_license));

    bool has_inline_ft = (candidate->inline_full_text &&
                          count_rough_words(candidate->inline_full_text, strlen(candidate->inline_full_text)) >=
                              (min_word_count > 0 ? min_word_count : 150));

    if (url_cnt == 0 && oa_land_cnt == 0 && !has_inline_ft) {
        out_outcome->full_text_unavailable = true;
        set_outcome(out_outcome, "full_text_unavailable",
                    "No legally accessible open-access full-text URL is available for this paper.");
        return -1;
    }

    /* Step 4: Download & validate format (PDF / JATS XML / plain text) with total per-paper budget */
    int dl_timeout = timeout_sec > 0 ? timeout_sec : cfg.per_request_timeout_sec;
    double total_budget_ms = (double)(dl_timeout < 10 ? 12 : (dl_timeout + 6)) * 1000.0;
    StHttpResponse dl;
    memset(&dl, 0, sizeof(dl));
    const char *fmt = NULL;
    char last_err[256] = "Full-text document could not be retrieved.";

    for (size_t u = 0; u < url_cnt; u++) {
        if (cancel_flag && *cancel_flag) {
            out_outcome->cancelled = true;
            set_outcome(out_outcome, "import_failed", "Download cancelled.");
            return -1;
        }
        double elapsed_ms = now_ms() - t_start;
        if (u > 0 && elapsed_ms >= total_budget_ms) break;
        int req_to = dl_timeout;
        int rem_s = (int)((total_budget_ms - elapsed_ms) / 1000.0);
        if (rem_s < 3) rem_s = 3;
        if (req_to > rem_s) req_to = rem_s;

        st_http_response_free(&dl);
        int rc = st_http_get(urls[u], "download", NULL, cfg.max_download_bytes, req_to, 0, cancel_flag, &dl);
        if (dl.cancelled) {
            st_http_response_free(&dl);
            out_outcome->cancelled = true;
            set_outcome(out_outcome, "import_failed", "Download cancelled.");
            return -1;
        }
        if (dl.timed_out) {
            snprintf(last_err, sizeof(last_err), "Download timed out.");
            out_outcome->timed_out = true;
            continue;
        }
        if (rc != 0 || !dl.body || dl.body_len == 0) {
            snprintf(last_err, sizeof(last_err), "%s", dl.error[0] ? dl.error : "Remote server rejected download.");
            continue;
        }

        fmt = st_detect_valid_fulltext_format(dl.body, dl.body_len, dl.content_type);
        if (fmt) {
            snprintf(out_outcome->resolved_pdf_url, sizeof(out_outcome->resolved_pdf_url), "%s",
                     dl.final_url[0] ? dl.final_url : urls[u]);
            break;
        }
        snprintf(last_err, sizeof(last_err),
                 "Remote URL returned non-extractable content (%s; likely landing page or access restriction).",
                 dl.content_type[0] ? dl.content_type : "non-PDF");
    }

    /* Step 4B: If direct PDF/XML failed, inspect explicitly Open-Access repository landing pages
     * (e.g., DSpace/EPrints/hdl.handle.net/JMLR) for standard <meta name="citation_pdf_url"> tags.
     * Strictly never bypasses paywalls; rejects any HTML response or non-PDF payload. */
    if (!fmt && oa_land_cnt > 0 && allow_secondary && !(cancel_flag && *cancel_flag)) {
        for (size_t li = 0; li < oa_land_cnt && !fmt; li++) {
            if (cancel_flag && *cancel_flag) break;
            if ((now_ms() - t_start) >= total_budget_ms) break;
            /* Skip known closed-publisher DOI landing pages that don't expose open PDFs */
            if (strstr(oa_landings[li], "ieeexplore.ieee.org") ||
                strstr(oa_landings[li], "dl.acm.org") ||
                strstr(oa_landings[li], "sciencedirect.com")) {
                continue;
            }
            StHttpResponse lresp;
            memset(&lresp, 0, sizeof(lresp));
            int lrc = st_http_get(oa_landings[li], "download", NULL, 2U * 1024U * 1024U,
                                  dl_timeout < 12 ? dl_timeout : 12, 0, cancel_flag, &lresp);
            if (lrc == 0 && lresp.body && lresp.body_len > 0) {
                /* Some OA landing URLs redirect straight to a PDF */
                const char *lfmt = st_detect_valid_fulltext_format(lresp.body, lresp.body_len, lresp.content_type);
                if (lfmt) {
                    st_http_response_free(&dl);
                    dl = lresp;
                    memset(&lresp, 0, sizeof(lresp));
                    fmt = lfmt;
                    snprintf(out_outcome->resolved_pdf_url, sizeof(out_outcome->resolved_pdf_url), "%s",
                             dl.final_url[0] ? dl.final_url : oa_landings[li]);
                    break;
                }
                char disc_pdf[1024] = {0};
                if (extract_oa_pdf_link_from_html((const char *)lresp.body, lresp.body_len,
                                                  lresp.final_url[0] ? lresp.final_url : oa_landings[li],
                                                  disc_pdf, sizeof(disc_pdf))) {
                    st_http_response_free(&lresp);
                    st_http_response_free(&dl);
                    int drc = st_http_get(disc_pdf, "download", NULL, cfg.max_download_bytes, dl_timeout, 0, cancel_flag, &dl);
                    if (drc == 0 && dl.body && dl.body_len > 0) {
                        fmt = st_detect_valid_fulltext_format(dl.body, dl.body_len, dl.content_type);
                        if (fmt) {
                            snprintf(out_outcome->resolved_pdf_url, sizeof(out_outcome->resolved_pdf_url), "%s",
                                     dl.final_url[0] ? dl.final_url : disc_pdf);
                            break;
                        }
                    }
                    continue;
                }
            }
            st_http_response_free(&lresp);
        }
    }

    out_outcome->retrieve_ms = now_ms() - t_start;
    double t_idx_start = now_ms();

    StParsedDoc parsed;
    memset(&parsed, 0, sizeof(parsed));
    char safe_fname[128] = {0};
    char stored_path[512] = {0};
    char parse_err[256] = {0};
    int prc = -1;

    if (fmt && dl.body) {
        char hash_hex[65];
        st_sha256_hex(dl.body, dl.body_len, hash_hex);
        snprintf(safe_fname, sizeof(safe_fname), "oa_%.16s.%s", hash_hex, fmt);

        if (strcmp(fmt, "xml") == 0) {
            size_t xlen = 0;
            char *extracted = st_extract_jats_xml_text((const char *)dl.body, dl.body_len, &xlen);
            if (extracted && xlen > 0) {
                prc = st_parse_plain_text(extracted, xlen, &parsed, parse_err, sizeof(parse_err));
                snprintf(parsed.file_format, sizeof(parsed.file_format), "xml");
                free(extracted);
            } else {
                snprintf(parse_err, sizeof(parse_err), "JATS XML contained no extractable body text.");
            }
        } else {
            prc = st_parse_uploaded_bytes(safe_fname, dl.body, dl.body_len, &parsed, parse_err, sizeof(parse_err));
        }

        if (prc == 0 && keep_raw_file && strcmp(fmt, "pdf") == 0) {
            const char *papers_dir = st_repo_get_papers_dir(repo);
            snprintf(stored_path, sizeof(stored_path), "%s/%s", papers_dir, safe_fname);
            FILE *fp = fopen(stored_path, "wb");
            if (fp) {
                fwrite(dl.body, 1, dl.body_len, fp);
                fclose(fp);
            }
        }
        st_http_response_free(&dl);
    } else {
        st_http_response_free(&dl);
        if (has_inline_ft) {
            size_t ilen = strlen(candidate->inline_full_text);
            prc = st_parse_plain_text(candidate->inline_full_text, ilen, &parsed, parse_err, sizeof(parse_err));
            snprintf(safe_fname, sizeof(safe_fname), "core_%s.txt", candidate->core_id ? candidate->core_id : "fulltext");
            if (candidate->landing_url) {
                snprintf(out_outcome->resolved_pdf_url, sizeof(out_outcome->resolved_pdf_url), "%s", candidate->landing_url);
            }
        } else {
            out_outcome->full_text_unavailable = true;
            set_outcome(out_outcome, "full_text_unavailable", last_err);
            return -1;
        }
    }

    if (prc != 0 || parsed.page_count == 0) {
        st_parsed_doc_free(&parsed);
        set_outcome(out_outcome, "import_failed", parse_err[0] ? parse_err : "Failed extracting text from document.");
        return -1;
    }

    /* Verify extracted full text meets minimum word threshold (never count stub/metadata-only files) */
    if (min_word_count > 0) {
        size_t rough_words = 0;
        for (size_t pg = 0; pg < parsed.page_count; pg++) {
            rough_words += count_rough_words(parsed.page_texts[pg], parsed.page_lens[pg]);
        }
        if (rough_words < min_word_count) {
            st_parsed_doc_free(&parsed);
            out_outcome->full_text_unavailable = true;
            set_outcome(out_outcome, "full_text_unavailable",
                        "Extracted document had too few words to qualify as full text (stub or scan without OCR).");
            return -1;
        }
    }

    /* Step 6: Incrementally index into SQLite + live inverted index */
    StPaperAddParams params;
    memset(&params, 0, sizeof(params));
    params.title = (candidate->title && candidate->title[0]) ? candidate->title : safe_fname;
    params.authors_csv = candidate->authors_csv;
    params.has_year = candidate->has_year;
    params.year = candidate->year;
    params.doi = candidate->doi;
    params.openalex_id = candidate->openalex_id;
    params.arxiv_id = candidate->arxiv_id;
    params.semantic_scholar_id = candidate->semantic_scholar_id;
    params.pmcid = candidate->pmcid;
    params.core_id = candidate->core_id;
    params.subject = (subject_tag && *subject_tag) ? subject_tag : candidate->subject;
    params.provider = candidate->provider ? candidate->provider : "openalex";
    params.venue = candidate->venue;
    params.abstract_text = candidate->abstract_text;
    params.open_access = true;
    params.oa_url = candidate->landing_url ? candidate->landing_url : out_outcome->resolved_pdf_url;
    params.pdf_url = out_outcome->resolved_pdf_url[0] ? out_outcome->resolved_pdf_url : candidate->pdf_url;
    params.indexing_status = "indexed";
    params.source_url = candidate->landing_url ? candidate->landing_url : out_outcome->resolved_pdf_url;
    params.license_info = resolved_license[0] ? resolved_license : "Open Access (see source URL for license)";
    params.source_type = (candidate->arxiv_id && candidate->arxiv_id[0]) ? "arxiv_open_access" : "online_open_access";
    params.original_filename = safe_fname;
    params.stored_file_path = stored_path[0] ? stored_path : NULL;
    params.extracted_text_path = "sqlite:papers.full_text";

    bool was_dup = false;
    char add_err[256] = {0};
    int arc = st_repo_add_paper_v2(
        repo,
        &parsed,
        &params,
        &was_dup,
        out_outcome->paper_id,
        sizeof(out_outcome->paper_id),
        add_err,
        sizeof(add_err)
    );
    st_parsed_doc_free(&parsed);

    out_outcome->index_ms = now_ms() - t_idx_start;

    if (arc != 0) {
        set_outcome(out_outcome, "import_failed", add_err[0] ? add_err : "Failed indexing extracted paper text.");
        return -1;
    }

    st_repo_lock(repo);
    const StPaperRecord *rec = st_repo_find_paper(repo, out_outcome->paper_id);
    if (rec) out_outcome->extracted_tokens = rec->token_count;
    st_repo_unlock(repo);

    out_outcome->success = true;
    out_outcome->was_already_indexed = was_dup;
    set_outcome(
        out_outcome,
        "indexed",
        was_dup ? "Paper content matched an already-indexed local document (deduplicated)."
                : "Full text downloaded, extracted, and incrementally indexed."
    );
    return 0;
}

int st_retrieve_and_index_paper(
    StRepository *repo,
    const StDiscoveredPaper *candidate,
    int timeout_sec,
    const volatile int *cancel_flag,
    StRetrieveOutcome *out_outcome
) {
    return st_retrieve_and_index_paper_ex(
        repo, candidate, NULL, 0, true, 150, timeout_sec, cancel_flag, out_outcome
    );
}
