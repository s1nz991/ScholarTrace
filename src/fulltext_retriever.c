#define _POSIX_C_SOURCE 200809L

#include "st_fulltext_retriever.h"
#include "st_doc_parser.h"
#include "st_http_client.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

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

    /* Check for PDF magic header within first 1024 bytes (per PDF spec) */
    size_t scan_lim = len < 1024 ? len : 1024;
    for (size_t i = 0; i + 5 <= scan_lim; i++) {
        if (memcmp(bytes + i, "%PDF-", 5) == 0) {
            return "pdf";
        }
    }

    /* Explicitly reject HTML pages (paywalls, login walls, splash pages) */
    if (content_type && (strncasecmp(content_type, "text/html", 9) == 0 ||
                         strncasecmp(content_type, "application/xhtml", 17) == 0)) {
        return NULL;
    }

    /* Reject obvious HTML payloads even if Content-Type was misconfigured */
    size_t skip = 0;
    while (skip < len && isspace(bytes[skip])) skip++;
    if (skip + 15 <= len &&
        (strncasecmp((const char *)(bytes + skip), "<!doctype html", 14) == 0 ||
         strncasecmp((const char *)(bytes + skip), "<html", 5) == 0)) {
        return NULL;
    }

    /* Accept genuine plain text if declared text/plain and sufficient printable content */
    if (content_type && strncasecmp(content_type, "text/plain", 10) == 0 && len >= 200) {
        return "txt";
    }

    return NULL;
}

static void build_candidate_urls(
    StRepository *repo,
    const StDiscoveredPaper *cand,
    const volatile int *cancel_flag,
    char urls[][1024],
    size_t *out_count,
    size_t max_urls,
    char *out_license,
    size_t lic_sz
) {
    *out_count = 0;
    if (out_license && lic_sz > 0) {
        snprintf(out_license, lic_sz, "%s", cand->license_info ? cand->license_info : "");
    }

    /* 1. Direct arXiv PDF (most reliable legal OA source) */
    if (cand->arxiv_id && cand->arxiv_id[0] && *out_count < max_urls) {
        char clean_aid[64];
        char err[64];
        if (st_validate_arxiv_input(cand->arxiv_id, clean_aid, sizeof(clean_aid), err, sizeof(err)) == 0) {
            snprintf(urls[(*out_count)++], 1024, "https://arxiv.org/pdf/%s.pdf", clean_aid);
        }
    }

    /* 2. Candidate's own verified HTTPS pdf_url */
    if (cand->pdf_url && strncmp(cand->pdf_url, "https://", 8) == 0 && *out_count < max_urls) {
        bool dup = false;
        for (size_t i = 0; i < *out_count; i++) {
            if (strcmp(urls[i], cand->pdf_url) == 0) dup = true;
        }
        if (!dup) {
            snprintf(urls[(*out_count)++], 1024, "%s", cand->pdf_url);
        }
    }

    /* 3. Unpaywall DOI lookup (optional when email configured) */
    if (*out_count < max_urls && cand->doi && cand->doi[0]) {
        char up_pdf[1024] = {0};
        char up_lic[128] = {0};
        char up_oas[32] = {0};
        if (st_unpaywall_lookup_doi(repo, cand->doi, cancel_flag,
                                    up_pdf, sizeof(up_pdf), up_lic, sizeof(up_lic),
                                    up_oas, sizeof(up_oas)) == 0 && up_pdf[0]) {
            bool dup = false;
            for (size_t i = 0; i < *out_count; i++) {
                if (strcmp(urls[i], up_pdf) == 0) dup = true;
            }
            if (!dup) snprintf(urls[(*out_count)++], 1024, "%s", up_pdf);
            if (up_lic[0] && out_license && !out_license[0]) {
                snprintf(out_license, lic_sz, "%s", up_lic);
            }
        }
    }

    /* 4. If still no OA PDF URL and DOI is present, query OpenAlex by DOI for legal OA location */
    if (*out_count == 0 && cand->doi && cand->doi[0] && !(cancel_flag && *cancel_flag)) {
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
            if (sr.count > 0 && sr.papers[0].pdf_url && strncmp(sr.papers[0].pdf_url, "https://", 8) == 0) {
                snprintf(urls[(*out_count)++], 1024, "%s", sr.papers[0].pdf_url);
                if (sr.papers[0].license_info && out_license && !out_license[0]) {
                    snprintf(out_license, lic_sz, "%s", sr.papers[0].license_info);
                }
            }
            st_search_response_free(&sr);
        }
    }
}

int st_retrieve_and_index_paper(
    StRepository *repo,
    const StDiscoveredPaper *candidate,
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

    /* Step 1: Check local repository cache/deduplication before any network call */
    st_repo_lock(repo);
    const StPaperRecord *existing = NULL;
    if (candidate->doi) existing = st_repo_find_by_doi(repo, candidate->doi);
    if (!existing && candidate->openalex_id) existing = st_repo_find_by_openalex_id(repo, candidate->openalex_id);
    if (!existing && candidate->arxiv_id) existing = st_repo_find_by_arxiv_id(repo, candidate->arxiv_id);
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

    /* Step 2: Enforce conservative disk usage budget before downloading */
    StOnlineConfig cfg;
    st_load_online_config(&cfg);
    const char *papers_dir = st_repo_get_papers_dir(repo);
    size_t used_bytes = st_dir_disk_usage_bytes(papers_dir);
    size_t max_disk_bytes = (size_t)cfg.max_disk_mb * 1024U * 1024U;
    if (used_bytes >= max_disk_bytes) {
        set_outcome(out_outcome, "import_failed",
                    "Local paper cache reached configured disk limit (SCHOLARTRACE_MAX_DISK_MB).");
        return -1;
    }

    /* Step 3: Resolve legal open-access full-text URLs */
    char urls[4][1024];
    size_t url_cnt = 0;
    char resolved_license[256] = {0};
    build_candidate_urls(repo, candidate, cancel_flag, urls, &url_cnt, 4, resolved_license, sizeof(resolved_license));

    if (url_cnt == 0) {
        out_outcome->full_text_unavailable = true;
        set_outcome(out_outcome, "full_text_unavailable",
                    "No legally accessible open-access full-text PDF URL is available for this paper.");
        return -1;
    }

    /* Step 4: Try candidate OA URLs with strict SSRF, redirect, size, and MIME/magic validation */
    int dl_timeout = timeout_sec > 0 ? timeout_sec : cfg.per_request_timeout_sec;
    StHttpResponse dl;
    memset(&dl, 0, sizeof(dl));
    const char *fmt = NULL;
    char last_err[256] = "Full-text PDF could not be retrieved.";

    for (size_t u = 0; u < url_cnt; u++) {
        if (cancel_flag && *cancel_flag) {
            out_outcome->cancelled = true;
            set_outcome(out_outcome, "import_failed", "Download cancelled.");
            return -1;
        }
        st_http_response_free(&dl);
        int rc = st_http_get(urls[u], "download", NULL, cfg.max_download_bytes, dl_timeout, 1, cancel_flag, &dl);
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

    if (!fmt || !dl.body) {
        st_http_response_free(&dl);
        out_outcome->full_text_unavailable = true;
        set_outcome(out_outcome, "full_text_unavailable", last_err);
        return -1;
    }

    /* Step 5: Extract actual full text via existing document parser (pdftotext for PDF) */
    char hash_hex[65];
    st_sha256_hex(dl.body, dl.body_len, hash_hex);
    char safe_fname[128];
    snprintf(safe_fname, sizeof(safe_fname), "oa_%.16s.%s", hash_hex, fmt);

    StParsedDoc parsed;
    char parse_err[256] = {0};
    if (st_parse_uploaded_bytes(safe_fname, dl.body, dl.body_len, &parsed, parse_err, sizeof(parse_err)) != 0) {
        st_http_response_free(&dl);
        set_outcome(out_outcome, "import_failed", parse_err[0] ? parse_err : "Failed extracting text from downloaded PDF.");
        return -1;
    }

    /* Persist downloaded PDF into local cache directory */
    char stored_path[512];
    snprintf(stored_path, sizeof(stored_path), "%s/%s", papers_dir, safe_fname);
    FILE *fp = fopen(stored_path, "wb");
    if (fp) {
        fwrite(dl.body, 1, dl.body_len, fp);
        fclose(fp);
    }
    st_http_response_free(&dl);

    /* Step 6: Incrementally index into SQLite + live inverted index (deduplicating on checksum/DOI) */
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
    params.provider = candidate->provider ? candidate->provider : "openalex";
    params.venue = candidate->venue;
    params.abstract_text = candidate->abstract_text;
    params.open_access = true;
    params.oa_url = candidate->landing_url ? candidate->landing_url : out_outcome->resolved_pdf_url;
    params.pdf_url = out_outcome->resolved_pdf_url;
    params.indexing_status = "indexed";
    params.source_url = candidate->landing_url ? candidate->landing_url : out_outcome->resolved_pdf_url;
    params.license_info = resolved_license[0] ? resolved_license : "Open Access (see source URL for license)";
    params.source_type = (candidate->arxiv_id && candidate->arxiv_id[0]) ? "arxiv_open_access" : "online_open_access";
    params.original_filename = safe_fname;
    params.stored_file_path = stored_path;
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

    if (arc != 0) {
        set_outcome(out_outcome, "import_failed", add_err[0] ? add_err : "Failed indexing extracted paper text.");
        return -1;
    }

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
