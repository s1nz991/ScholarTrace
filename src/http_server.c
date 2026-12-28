#define _POSIX_C_SOURCE 200809L

#include "st_http_server.h"
#include "st_academic_search.h"
#include "st_analytics.h"
#include "st_bulk_importer.h"
#include "st_doc_parser.h"
#include "st_fulltext_retriever.h"
#include "st_hybrid_engine.h"
#include "st_online_analysis.h"
#include "st_platform.h"
#include "st_report.h"
#include "st_similarity.h"
#include "civetweb.h"
#include "cJSON.h"

#include <ctype.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static volatile sig_atomic_t g_stop_server = 0;

static void handle_signal(int sig) {
    (void)sig;
    g_stop_server = 1;
}

typedef struct {
    StRepository *repo;
    char web_dir[512];
} ServerCtx;

static void send_json_response(struct mg_connection *conn, int status_code, const char *status_text, const char *json_str) {
    size_t len = json_str ? strlen(json_str) : 2;
    const char *body = json_str ? json_str : "{}";
    mg_printf(
        conn,
        "HTTP/1.1 %d %s\r\n"
        "Content-Type: application/json; charset=utf-8\r\n"
        "Content-Length: %zu\r\n"
        "Cache-Control: no-store\r\n"
        "Connection: close\r\n\r\n",
        status_code, status_text, len
    );
    mg_write(conn, body, len);
}

static void send_error_json(struct mg_connection *conn, int status_code, const char *status_text, const char *detail) {
    cJSON *err = cJSON_CreateObject();
    cJSON_AddStringToObject(err, "detail", detail ? detail : "Request error");
    char *s = cJSON_PrintUnformatted(err);
    cJSON_Delete(err);
    send_json_response(conn, status_code, status_text, s);
    free(s);
}

static unsigned char *read_request_body(struct mg_connection *conn, size_t max_bytes, size_t *out_len) {
    *out_len = 0;
    size_t cap = 16384;
    size_t len = 0;
    unsigned char *buf = (unsigned char *)malloc(cap);
    if (!buf) return NULL;

    for (;;) {
        if (len + 8192 >= cap) {
            size_t next = cap * 2;
            if (next > max_bytes + 65536) next = max_bytes + 65536;
            if (len >= max_bytes + 65536) {
                free(buf);
                return NULL;
            }
            unsigned char *grown = (unsigned char *)realloc(buf, next);
            if (!grown) {
                free(buf);
                return NULL;
            }
            buf = grown;
            cap = next;
        }
        int r = mg_read(conn, buf + len, cap - len - 1);
        if (r <= 0) break;
        len += (size_t)r;
    }
    buf[len] = '\0';
    *out_len = len;
    return buf;
}

/* --- Minimal RFC 7578 multipart/form-data parser --- */

typedef struct {
    char name[128];
    char filename[256];
    const unsigned char *data;
    size_t data_len;
} MultipartPart;

typedef struct {
    MultipartPart *parts;
    size_t count;
    size_t cap;
} MultipartForm;

static void mp_free(MultipartForm *f) {
    free(f->parts);
    memset(f, 0, sizeof(*f));
}

static const unsigned char *mem_find(const unsigned char *hay, size_t hlen, const char *needle, size_t nlen) {
    if (nlen == 0 || nlen > hlen) return NULL;
    for (size_t i = 0; i + nlen <= hlen; i++) {
        if (hay[i] == (unsigned char)needle[0] && memcmp(hay + i, needle, nlen) == 0) {
            return hay + i;
        }
    }
    return NULL;
}

static void extract_quoted_param(const char *hdr, const char *key, char *out, size_t out_sz) {
    out[0] = '\0';
    const char *p = strstr(hdr, key);
    if (!p) return;
    p += strlen(key);
    if (*p == '"') {
        p++;
        size_t i = 0;
        while (*p && *p != '"' && i + 1 < out_sz) out[i++] = *p++;
        out[i] = '\0';
    } else {
        size_t i = 0;
        while (*p && *p != ';' && *p != '\r' && *p != '\n' && i + 1 < out_sz) out[i++] = *p++;
        out[i] = '\0';
    }
}

static int parse_multipart(const char *content_type, const unsigned char *body, size_t body_len, MultipartForm *out) {
    memset(out, 0, sizeof(*out));
    if (!content_type || !body || body_len == 0) return -1;

    const char *bptr = strstr(content_type, "boundary=");
    if (!bptr) return -1;
    bptr += 9;
    char boundary[200];
    size_t bi = 0;
    if (*bptr == '"') {
        bptr++;
        while (*bptr && *bptr != '"' && bi + 4 < sizeof(boundary)) boundary[bi++] = *bptr++;
    } else {
        while (*bptr && *bptr != ';' && !isspace((unsigned char)*bptr) && bi + 4 < sizeof(boundary)) boundary[bi++] = *bptr++;
    }
    boundary[bi] = '\0';
    if (bi == 0) return -1;

    char delim[210];
    snprintf(delim, sizeof(delim), "--%s", boundary);
    size_t dlen = strlen(delim);

    const unsigned char *pos = mem_find(body, body_len, delim, dlen);
    while (pos) {
        pos += dlen;
        size_t rem = (size_t)((body + body_len) - pos);
        if (rem >= 2 && pos[0] == '-' && pos[1] == '-') break; /* closing --boundary-- */
        if (rem >= 2 && pos[0] == '\r' && pos[1] == '\n') { pos += 2; rem -= 2; }
        else if (rem >= 1 && pos[0] == '\n') { pos += 1; rem -= 1; }

        const unsigned char *hdr_end = mem_find(pos, rem, "\r\n\r\n", 4);
        size_t sep_len = 4;
        if (!hdr_end) {
            hdr_end = mem_find(pos, rem, "\n\n", 2);
            sep_len = 2;
        }
        if (!hdr_end) break;

        size_t hdr_len = (size_t)(hdr_end - pos);
        char *hdr_str = st_strndup((const char *)pos, hdr_len);
        const unsigned char *data_start = hdr_end + sep_len;
        size_t data_rem = (size_t)((body + body_len) - data_start);
        const unsigned char *next_delim = mem_find(data_start, data_rem, delim, dlen);
        if (!next_delim) {
            free(hdr_str);
            break;
        }

        size_t data_len = (size_t)(next_delim - data_start);
        if (data_len >= 2 && data_start[data_len - 2] == '\r' && data_start[data_len - 1] == '\n') {
            data_len -= 2;
        } else if (data_len >= 1 && data_start[data_len - 1] == '\n') {
            data_len -= 1;
        }

        if (out->count == out->cap) {
            size_t ncap = out->cap == 0 ? 16 : out->cap * 2;
            MultipartPart *grown = (MultipartPart *)realloc(out->parts, ncap * sizeof(MultipartPart));
            if (!grown) {
                free(hdr_str);
                mp_free(out);
                return -1;
            }
            out->parts = grown;
            out->cap = ncap;
        }

        MultipartPart *pt = &out->parts[out->count++];
        memset(pt, 0, sizeof(*pt));
        extract_quoted_param(hdr_str, "name=", pt->name, sizeof(pt->name));
        extract_quoted_param(hdr_str, "filename=", pt->filename, sizeof(pt->filename));
        pt->data = data_start;
        pt->data_len = data_len;
        free(hdr_str);

        pos = next_delim;
    }
    return 0;
}

static const MultipartPart *mp_find(const MultipartForm *f, const char *name) {
    for (size_t i = 0; i < f->count; i++) {
        if (strcmp(f->parts[i].name, name) == 0) return &f->parts[i];
    }
    return NULL;
}

static char *mp_field_strdup(const MultipartForm *f, const char *name) {
    const MultipartPart *p = mp_find(f, name);
    if (!p || p->data_len == 0) return NULL;
    return st_strndup((const char *)p->data, p->data_len);
}

static bool mp_field_bool(const MultipartForm *f, const char *name, bool def_val) {
    const MultipartPart *p = mp_find(f, name);
    if (!p || p->data_len == 0) return def_val;
    if (p->data_len == 4 && (strncasecmp((const char *)p->data, "true", 4) == 0)) return true;
    if (p->data_len == 1 && p->data[0] == '1') return true;
    if (p->data_len == 5 && (strncasecmp((const char *)p->data, "false", 5) == 0)) return false;
    if (p->data_len == 1 && p->data[0] == '0') return false;
    return def_val;
}

static int mp_field_int(const MultipartForm *f, const char *name, int def_val) {
    char *s = mp_field_strdup(f, name);
    if (!s) return def_val;
    int v = atoi(s);
    free(s);
    return v;
}

/* --- API Route Handlers --- */

static int handle_health(struct mg_connection *conn, void *cbdata) {
    ServerCtx *ctx = (ServerCtx *)cbdata;
    st_repo_lock(ctx->repo);
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "status", "ok");
    cJSON_AddStringToObject(o, "service", "ScholarTrace");
    cJSON_AddStringToObject(o, "engine", "ISO C17 + Hybrid NLP");
    cJSON_AddStringToObject(o, "version", "3.0.0-unified");
    cJSON_AddNumberToObject(o, "indexed_papers", (double)st_index_document_count(st_repo_get_index(ctx->repo)));
    cJSON_AddNumberToObject(o, "unique_fingerprints", (double)st_index_unique_fingerprint_count(st_repo_get_index(ctx->repo)));
    st_repo_unlock(ctx->repo);
    char *s = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    send_json_response(conn, 200, "OK", s);
    free(s);
    return 200;
}

static int handle_stats(struct mg_connection *conn, void *cbdata) {
    ServerCtx *ctx = (ServerCtx *)cbdata;
    StRepoStats stats;
    st_repo_get_stats(ctx->repo, &stats);
    cJSON *o = st_repo_stats_to_json(&stats);
    char *s = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    send_json_response(conn, 200, "OK", s);
    free(s);
    return 200;
}

static int handle_references_list(struct mg_connection *conn, void *cbdata) {
    ServerCtx *ctx = (ServerCtx *)cbdata;
    const struct mg_request_info *ri = mg_get_request_info(conn);
    char search[256] = {0};
    char subject[64] = {0};
    char limit_s[16] = {0};
    char offset_s[16] = {0};
    if (ri->query_string) {
        size_t qlen = strlen(ri->query_string);
        mg_get_var(ri->query_string, qlen, "search", search, sizeof(search));
        mg_get_var(ri->query_string, qlen, "subject", subject, sizeof(subject));
        mg_get_var(ri->query_string, qlen, "limit", limit_s, sizeof(limit_s));
        mg_get_var(ri->query_string, qlen, "offset", offset_s, sizeof(offset_s));
    }
    int limit = limit_s[0] ? atoi(limit_s) : 0;
    int offset = offset_s[0] ? atoi(offset_s) : 0;
    cJSON *o = (limit > 0 || offset > 0 || subject[0])
        ? st_repo_list_papers_paginated_json(ctx->repo, search[0] ? search : NULL,
                                             subject[0] ? subject : NULL, limit, offset)
        : st_repo_list_papers_json(ctx->repo, search[0] ? search : NULL);
    char *s = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    send_json_response(conn, 200, "OK", s);
    free(s);
    return 200;
}

static int handle_references_upload(struct mg_connection *conn, void *cbdata) {
    ServerCtx *ctx = (ServerCtx *)cbdata;
    const struct mg_request_info *ri = mg_get_request_info(conn);
    if (strcmp(ri->request_method, "POST") != 0) {
        send_error_json(conn, 405, "Method Not Allowed", "Use POST for /api/references/upload");
        return 405;
    }

    const char *ct = mg_get_header(conn, "Content-Type");
    size_t body_len = 0;
    unsigned char *body = read_request_body(conn, ST_MAX_FILE_SIZE_BYTES + 262144, &body_len);
    if (!body) {
        send_error_json(conn, 413, "Payload Too Large", "Upload exceeded maximum size limit (25 MB).");
        return 413;
    }

    MultipartForm form;
    if (parse_multipart(ct, body, body_len, &form) != 0) {
        free(body);
        send_error_json(conn, 400, "Bad Request", "Expected multipart/form-data payload.");
        return 400;
    }

    const MultipartPart *file_part = mp_find(&form, "file");
    if (!file_part || !file_part->filename[0]) {
        mp_free(&form);
        free(body);
        send_error_json(conn, 400, "Bad Request", "Missing 'file' field in upload.");
        return 400;
    }

    char err[512] = {0};
    StParsedDoc parsed;
    if (st_parse_uploaded_bytes(file_part->filename, file_part->data, file_part->data_len, &parsed, err, sizeof(err)) != 0) {
        mp_free(&form);
        free(body);
        send_error_json(conn, 400, "Bad Request", err);
        return 400;
    }

    char safe_name[200];
    st_sanitize_filename(file_part->filename, safe_name, sizeof(safe_name));
    char *title = mp_field_strdup(&form, "title");
    char *authors = mp_field_strdup(&form, "authors");
    char *year_s = mp_field_strdup(&form, "year");
    char *doi = mp_field_strdup(&form, "doi");
    char *source_url = mp_field_strdup(&form, "source_url");
    char *license_info = mp_field_strdup(&form, "license_info");
    char *source_type = mp_field_strdup(&form, "source_type");

    /* Default title from sanitized filename stem if omitted */
    char fallback_title[200];
    snprintf(fallback_title, sizeof(fallback_title), "%s", safe_name);
    char *dot = strrchr(fallback_title, '.');
    if (dot) *dot = '\0';
    for (char *p = fallback_title; *p; p++) {
        if (*p == '_') *p = ' ';
    }

    char paper_id[64] = {0};
    int has_year = (year_s && *year_s) ? 1 : 0;
    int year = has_year ? atoi(year_s) : 0;

    int rc = st_repo_add_paper(
        ctx->repo,
        &parsed,
        (title && *title) ? title : fallback_title,
        authors,
        has_year,
        year,
        doi,
        source_url,
        license_info,
        source_type,
        safe_name,
        NULL,
        NULL,
        paper_id,
        sizeof(paper_id),
        err,
        sizeof(err)
    );

    st_parsed_doc_free(&parsed);
    free(title);
    free(authors);
    free(year_s);
    free(doi);
    free(source_url);
    free(license_info);
    free(source_type);
    mp_free(&form);
    free(body);

    if (rc != 0) {
        send_error_json(conn, 400, "Bad Request", err);
        return 400;
    }

    st_repo_lock(ctx->repo);
    cJSON *resp = st_repo_paper_to_json(st_repo_find_paper(ctx->repo, paper_id));
    st_repo_unlock(ctx->repo);
    char *s = cJSON_PrintUnformatted(resp);
    cJSON_Delete(resp);
    send_json_response(conn, 201, "Created", s);
    free(s);
    return 201;
}

static int handle_references_import(struct mg_connection *conn, void *cbdata) {
    ServerCtx *ctx = (ServerCtx *)cbdata;
    const struct mg_request_info *ri = mg_get_request_info(conn);
    if (strcmp(ri->request_method, "POST") != 0) {
        send_error_json(conn, 405, "Method Not Allowed", "Use POST for /api/references/import");
        return 405;
    }
    size_t body_len = 0;
    unsigned char *body = read_request_body(conn, 65536, &body_len);
    if (!body) {
        send_error_json(conn, 400, "Bad Request", "Empty or invalid request body.");
        return 400;
    }
    cJSON *req = cJSON_Parse((const char *)body);
    free(body);
    if (!req) {
        send_error_json(conn, 400, "Bad Request", "Malformed JSON body.");
        return 400;
    }
    cJSON *id_item = cJSON_GetObjectItemCaseSensitive(req, "identifier_or_url");
    if (!cJSON_IsString(id_item) || !id_item->valuestring) {
        cJSON_Delete(req);
        send_error_json(conn, 400, "Bad Request", "Missing 'identifier_or_url' string field.");
        return 400;
    }

    char paper_id[64] = {0};
    char err[512] = {0};
    int rc = st_repo_import_arxiv(ctx->repo, id_item->valuestring, paper_id, sizeof(paper_id), err, sizeof(err));
    cJSON_Delete(req);
    if (rc != 0) {
        send_error_json(conn, 400, "Bad Request", err);
        return 400;
    }

    st_repo_lock(ctx->repo);
    cJSON *resp = st_repo_paper_to_json(st_repo_find_paper(ctx->repo, paper_id));
    st_repo_unlock(ctx->repo);
    char *s = cJSON_PrintUnformatted(resp);
    cJSON_Delete(resp);
    send_json_response(conn, 201, "Created", s);
    free(s);
    return 201;
}

static int handle_references_dispatch(struct mg_connection *conn, void *cbdata) {
    ServerCtx *ctx = (ServerCtx *)cbdata;
    const struct mg_request_info *ri = mg_get_request_info(conn);
    const char *uri = ri->local_uri;

    if (strcmp(uri, "/api/references") == 0 || strcmp(uri, "/api/references/") == 0) {
        return handle_references_list(conn, cbdata);
    }
    if (strcmp(uri, "/api/references/upload") == 0) {
        return handle_references_upload(conn, cbdata);
    }
    if (strcmp(uri, "/api/references/import") == 0) {
        return handle_references_import(conn, cbdata);
    }

    /* DELETE /api/references/{id} */
    if (strncmp(uri, "/api/references/", 16) == 0 && strcmp(ri->request_method, "DELETE") == 0) {
        const char *paper_id = uri + 16;
        if (!*paper_id || strchr(paper_id, '/')) {
            send_error_json(conn, 400, "Bad Request", "Invalid paper ID.");
            return 400;
        }
        if (!st_repo_remove_paper(ctx->repo, paper_id)) {
            send_error_json(conn, 404, "Not Found", "Reference paper not found.");
            return 404;
        }
        cJSON *o = cJSON_CreateObject();
        cJSON_AddBoolToObject(o, "deleted", true);
        cJSON_AddStringToObject(o, "id", paper_id);
        cJSON_AddStringToObject(o, "message", "Reference paper and its inverted index entries were removed.");
        char *s = cJSON_PrintUnformatted(o);
        cJSON_Delete(o);
        send_json_response(conn, 200, "OK", s);
        free(s);
        return 200;
    }

    send_error_json(conn, 404, "Not Found", "Endpoint not found.");
    return 404;
}

static int handle_analyze(struct mg_connection *conn, void *cbdata) {
    ServerCtx *ctx = (ServerCtx *)cbdata;
    const struct mg_request_info *ri = mg_get_request_info(conn);
    if (strcmp(ri->request_method, "POST") != 0) {
        send_error_json(conn, 405, "Method Not Allowed", "Use POST for /api/analyze");
        return 405;
    }

    const char *ct = mg_get_header(conn, "Content-Type");
    size_t body_len = 0;
    unsigned char *body = read_request_body(conn, ST_MAX_FILE_SIZE_BYTES + 262144, &body_len);
    if (!body) {
        send_error_json(conn, 413, "Payload Too Large", "Submission exceeded maximum size limit (25 MB).");
        return 413;
    }

    MultipartForm form;
    if (parse_multipart(ct, body, body_len, &form) != 0) {
        free(body);
        send_error_json(conn, 400, "Bad Request", "Expected multipart/form-data submission.");
        return 400;
    }

    StAnalysisConfig cfg = st_default_config();
    cfg.k = mp_field_int(&form, "k", ST_DEFAULT_K);
    cfg.w = mp_field_int(&form, "w", ST_DEFAULT_W);
    cfg.min_passage_length = mp_field_int(&form, "min_passage_length", ST_DEFAULT_MIN_PASSAGE_LEN);
    cfg.enable_lcs = mp_field_bool(&form, "enable_lcs", true);
    cfg.exclude_bibliography = mp_field_bool(&form, "exclude_bibliography", cfg.exclude_bibliography);
    cfg.exclude_quotes = mp_field_bool(&form, "exclude_quotes", false);
    cfg.exclude_insignificant_matches = mp_field_bool(&form, "exclude_insignificant_matches", true);

    if (cfg.k < 2 || cfg.k > 12 || cfg.w < 1 || cfg.w > 12 ||
        cfg.min_passage_length < 3 || cfg.min_passage_length > 100) {
        mp_free(&form);
        free(body);
        send_error_json(conn, 400, "Bad Request", "Invalid DSA parameters (k: 2..12, w: 1..12, min_passage_length: 3..100).");
        return 400;
    }

    const MultipartPart *file_part = mp_find(&form, "file");
    const MultipartPart *text_part = mp_find(&form, "text");
    char *title = mp_field_strdup(&form, "title");

    char err[512] = {0};
    StParsedDoc parsed;
    char resolved_title[256];
    int prc = -1;

    if (file_part && file_part->filename[0]) {
        prc = st_parse_uploaded_bytes(file_part->filename, file_part->data, file_part->data_len, &parsed, err, sizeof(err));
        if (title && *title) {
            snprintf(resolved_title, sizeof(resolved_title), "%s", title);
        } else {
            st_sanitize_filename(file_part->filename, resolved_title, sizeof(resolved_title));
            char *dot = strrchr(resolved_title, '.');
            if (dot) *dot = '\0';
        }
    } else if (text_part && text_part->data_len > 0) {
        prc = st_parse_plain_text((const char *)text_part->data, text_part->data_len, &parsed, err, sizeof(err));
        snprintf(resolved_title, sizeof(resolved_title), "%s", (title && *title) ? title : "Pasted Academic Submission");
    } else {
        snprintf(err, sizeof(err), "Provide either an uploaded file (PDF, DOCX, TXT) or pasted academic text.");
    }

    free(title);
    mp_free(&form);
    free(body);

    if (prc != 0) {
        send_error_json(conn, 400, "Bad Request", err);
        return 400;
    }

    StTokenizedDoc qdoc;
    if (st_tokenize_parsed_doc(&parsed, "submission", cfg.exclude_bibliography, cfg.exclude_quotes, &qdoc) != 0 ||
        qdoc.eligible_token_count == 0) {
        st_tokenized_doc_free(&qdoc);
        st_parsed_doc_free(&parsed);
        send_error_json(conn, 400, "Bad Request", "No eligible words remain after normalization and active exclusions.");
        return 400;
    }

    st_repo_lock(ctx->repo);
    StInvertedIndex *transient = NULL;
    const StInvertedIndex *active_idx = st_repo_get_index(ctx->repo);
    if (cfg.k != st_repo_get_k(ctx->repo) || cfg.w != st_repo_get_w(ctx->repo)) {
        transient = st_repo_build_transient_index(ctx->repo, cfg.k, cfg.w);
        active_idx = transient;
    }

    StSimilarityResult analysis;
    int arc = st_analyze_document(&qdoc, active_idx, st_repo_doc_lookup_cb, ctx->repo, &cfg, &analysis);
    if (transient) st_index_destroy(transient);

    if (arc != 0) {
        st_repo_unlock(ctx->repo);
        st_tokenized_doc_free(&qdoc);
        st_parsed_doc_free(&parsed);
        send_error_json(conn, 500, "Internal Server Error", "Similarity analysis failed.");
        return 500;
    }

    /* Unlock before st_create_and_save_report? Build report while holding lock, save uses lock so unlock right before save. */
    /* Wait: st_create_and_save_report calls st_repo_save_report which acquires repo->lock!
       So we must NOT hold repo->lock across st_create_and_save_report. */
    st_repo_unlock(ctx->repo);

    cJSON *report = st_create_and_save_report(ctx->repo, resolved_title, parsed.file_format, &qdoc, &analysis);
    st_similarity_result_free(&analysis);
    st_tokenized_doc_free(&qdoc);
    st_parsed_doc_free(&parsed);

    if (!report) {
        send_error_json(conn, 500, "Internal Server Error", "Failed generating similarity report.");
        return 500;
    }

    char *s = cJSON_PrintUnformatted(report);
    cJSON_Delete(report);
    send_json_response(conn, 200, "OK", s);
    free(s);
    return 200;
}

static int handle_analyze_online_start(struct mg_connection *conn, void *cbdata) {
    ServerCtx *ctx = (ServerCtx *)cbdata;
    const struct mg_request_info *ri = mg_get_request_info(conn);
    if (strcmp(ri->request_method, "POST") != 0) {
        send_error_json(conn, 405, "Method Not Allowed", "Use POST for /api/analyze/online");
        return 405;
    }

    const char *ct = mg_get_header(conn, "Content-Type");
    size_t body_len = 0;
    unsigned char *body = read_request_body(conn, ST_MAX_FILE_SIZE_BYTES + 262144, &body_len);
    if (!body) {
        send_error_json(conn, 413, "Payload Too Large", "Submission exceeded maximum size limit (25 MB).");
        return 413;
    }

    MultipartForm form;
    if (parse_multipart(ct, body, body_len, &form) != 0) {
        free(body);
        send_error_json(conn, 400, "Bad Request", "Expected multipart/form-data submission.");
        return 400;
    }

    bool consent = mp_field_bool(&form, "consent_external_search", false);
    if (!consent) {
        mp_free(&form);
        free(body);
        send_error_json(conn, 400, "Bad Request",
                        "Explicit user consent (consent_external_search=true) is required before sending "
                        "extracted document keywords, phrases or citation DOIs to external academic search providers.");
        return 400;
    }

    StAnalysisConfig cfg = st_default_config();
    cfg.k = mp_field_int(&form, "k", ST_DEFAULT_K);
    cfg.w = mp_field_int(&form, "w", ST_DEFAULT_W);
    cfg.min_passage_length = mp_field_int(&form, "min_passage_length", ST_DEFAULT_MIN_PASSAGE_LEN);
    cfg.enable_lcs = mp_field_bool(&form, "enable_lcs", true);
    cfg.exclude_bibliography = mp_field_bool(&form, "exclude_bibliography", cfg.exclude_bibliography);
    cfg.exclude_quotes = mp_field_bool(&form, "exclude_quotes", false);
    cfg.exclude_insignificant_matches = mp_field_bool(&form, "exclude_insignificant_matches", true);

    if (cfg.k < 2 || cfg.k > 12 || cfg.w < 1 || cfg.w > 12 ||
        cfg.min_passage_length < 3 || cfg.min_passage_length > 100) {
        mp_free(&form);
        free(body);
        send_error_json(conn, 400, "Bad Request", "Invalid DSA parameters (k: 2..12, w: 1..12, min_passage_length: 3..100).");
        return 400;
    }

    StOnlineAnalysisOptions opts;
    memset(&opts, 0, sizeof(opts));
    opts.consent_external_search = true;
    opts.max_queries = mp_field_int(&form, "max_queries", 0);
    opts.max_candidates_per_query = mp_field_int(&form, "max_candidates_per_query", 0);
    opts.max_downloads = mp_field_int(&form, "max_downloads", 0);
    opts.timeout_sec = mp_field_int(&form, "timeout_sec", 0);
    char *prov = mp_field_strdup(&form, "provider");
    opts.provider_filter = prov;

    const MultipartPart *file_part = mp_find(&form, "file");
    const MultipartPart *text_part = mp_find(&form, "text");
    char *title = mp_field_strdup(&form, "title");

    char err[512] = {0};
    StParsedDoc parsed;
    char resolved_title[256];
    int prc = -1;

    if (file_part && file_part->filename[0]) {
        prc = st_parse_uploaded_bytes(file_part->filename, file_part->data, file_part->data_len, &parsed, err, sizeof(err));
        if (title && *title) {
            snprintf(resolved_title, sizeof(resolved_title), "%s", title);
        } else {
            st_sanitize_filename(file_part->filename, resolved_title, sizeof(resolved_title));
            char *dot = strrchr(resolved_title, '.');
            if (dot) *dot = '\0';
        }
    } else if (text_part && text_part->data_len > 0) {
        prc = st_parse_plain_text((const char *)text_part->data, text_part->data_len, &parsed, err, sizeof(err));
        snprintf(resolved_title, sizeof(resolved_title), "%s", (title && *title) ? title : "Pasted Academic Submission");
    } else {
        snprintf(err, sizeof(err), "Provide either an uploaded file (PDF, DOCX, TXT) or pasted academic text.");
    }

    free(title);
    mp_free(&form);
    free(body);

    if (prc != 0) {
        free(prov);
        send_error_json(conn, 400, "Bad Request", err);
        return 400;
    }

    char job_id[64] = {0};
    int jrc = st_online_job_start(ctx->repo, &parsed, resolved_title, &cfg, &opts, job_id, sizeof(job_id), err, sizeof(err));
    free(prov);
    if (jrc != 0) {
        st_parsed_doc_free(&parsed);
        send_error_json(conn, 400, "Bad Request", err);
        return 400;
    }

    cJSON *status = st_online_job_status_json(job_id);
    char *s = status ? cJSON_PrintUnformatted(status) : NULL;
    cJSON_Delete(status);
    send_json_response(conn, 202, "Accepted", s ? s : "{}");
    free(s);
    return 202;
}

static int handle_analyze_unified_start(struct mg_connection *conn, void *cbdata) {
    ServerCtx *ctx = (ServerCtx *)cbdata;
    const struct mg_request_info *ri = mg_get_request_info(conn);
    if (strcmp(ri->request_method, "POST") != 0) {
        send_error_json(conn, 405, "Method Not Allowed", "Use POST for /api/analyze/unified");
        return 405;
    }

    const char *ct = mg_get_header(conn, "Content-Type");
    size_t body_len = 0;
    unsigned char *body = read_request_body(conn, ST_MAX_FILE_SIZE_BYTES + 262144, &body_len);
    if (!body) {
        send_error_json(conn, 413, "Payload Too Large", "Submission exceeded maximum size limit (25 MB).");
        return 413;
    }

    MultipartForm form;
    if (parse_multipart(ct, body, body_len, &form) != 0) {
        free(body);
        send_error_json(conn, 400, "Bad Request", "Expected multipart/form-data submission.");
        return 400;
    }

    StAnalysisConfig cfg = st_default_config();
    cfg.k = mp_field_int(&form, "k", ST_DEFAULT_K);
    cfg.w = mp_field_int(&form, "w", ST_DEFAULT_W);
    cfg.min_passage_length = mp_field_int(&form, "min_passage_length", ST_DEFAULT_MIN_PASSAGE_LEN);
    cfg.enable_lcs = mp_field_bool(&form, "enable_lcs", true);
    cfg.exclude_bibliography = mp_field_bool(&form, "exclude_bibliography", true);
    cfg.exclude_quotes = mp_field_bool(&form, "exclude_quotes", false);
    cfg.exclude_insignificant_matches = mp_field_bool(&form, "exclude_insignificant_matches", true);

    if (cfg.k < 2 || cfg.k > 12 || cfg.w < 1 || cfg.w > 12 ||
        cfg.min_passage_length < 3 || cfg.min_passage_length > 100) {
        mp_free(&form);
        free(body);
        send_error_json(conn, 400, "Bad Request", "Invalid analysis parameters (k: 2..12, w: 1..12, min_passage_length: 3..100).");
        return 400;
    }

    StOnlineAnalysisOptions opts;
    memset(&opts, 0, sizeof(opts));
    opts.unified_mode = true;
    opts.consent_external_search = true;
    opts.enable_online_discovery = mp_field_bool(&form, "enable_online_discovery", true);
    opts.enable_reference_check = mp_field_bool(&form, "enable_reference_check", true);
    opts.enable_semantic = mp_field_bool(&form, "enable_semantic", true);
    opts.max_queries = mp_field_int(&form, "max_queries", 4);
    opts.max_candidates_per_query = mp_field_int(&form, "max_candidates_per_query", 6);
    opts.max_downloads = mp_field_int(&form, "max_downloads", 5);
    opts.max_ref_downloads = mp_field_int(&form, "max_ref_downloads", 25);
    opts.timeout_sec = mp_field_int(&form, "timeout_sec", 150);
    char *prov = mp_field_strdup(&form, "provider");
    opts.provider_filter = prov;

    const MultipartPart *file_part = mp_find(&form, "file");
    const MultipartPart *text_part = mp_find(&form, "text");
    char *title = mp_field_strdup(&form, "title");

    char err[512] = {0};
    StParsedDoc parsed;
    char resolved_title[256];
    int prc = -1;

    if (file_part && file_part->filename[0]) {
        prc = st_parse_uploaded_bytes(file_part->filename, file_part->data, file_part->data_len, &parsed, err, sizeof(err));
        if (title && *title) {
            snprintf(resolved_title, sizeof(resolved_title), "%s", title);
        } else {
            st_sanitize_filename(file_part->filename, resolved_title, sizeof(resolved_title));
            char *dot = strrchr(resolved_title, '.');
            if (dot) *dot = '\0';
        }
    } else if (text_part && text_part->data_len > 0) {
        prc = st_parse_plain_text((const char *)text_part->data, text_part->data_len, &parsed, err, sizeof(err));
        snprintf(resolved_title, sizeof(resolved_title), "%s", (title && *title) ? title : "Pasted Academic Submission");
    } else {
        snprintf(err, sizeof(err), "Provide either an uploaded file (PDF, DOCX, TXT) or pasted academic text.");
    }

    free(title);
    mp_free(&form);
    free(body);

    if (prc != 0) {
        free(prov);
        send_error_json(conn, 400, "Bad Request", err);
        return 400;
    }

    char job_id[64] = {0};
    int jrc = st_online_job_start(ctx->repo, &parsed, resolved_title, &cfg, &opts, job_id, sizeof(job_id), err, sizeof(err));
    free(prov);
    if (jrc != 0) {
        st_parsed_doc_free(&parsed);
        send_error_json(conn, 400, "Bad Request", err);
        return 400;
    }

    cJSON *status = st_online_job_status_json(job_id);
    char *s = status ? cJSON_PrintUnformatted(status) : NULL;
    cJSON_Delete(status);
    send_json_response(conn, 202, "Accepted", s ? s : "{}");
    free(s);
    return 202;
}

static int handle_analyze_dispatch(struct mg_connection *conn, void *cbdata) {
    const struct mg_request_info *ri = mg_get_request_info(conn);
    const char *uri = ri->local_uri;

    if (strcmp(uri, "/api/analyze") == 0 || strcmp(uri, "/api/analyze/") == 0) {
        return handle_analyze(conn, cbdata);
    }
    if (strcmp(uri, "/api/analyze/unified") == 0 || strcmp(uri, "/api/analyze/unified/") == 0) {
        return handle_analyze_unified_start(conn, cbdata);
    }
    if (strcmp(uri, "/api/analyze/online") == 0 || strcmp(uri, "/api/analyze/online/") == 0) {
        return handle_analyze_online_start(conn, cbdata);
    }
    if (strncmp(uri, "/api/analyze/jobs/", 18) == 0) {
        const char *rest = uri + 18;
        char job_id[64];
        bool is_cancel = false;
        const char *slash = strchr(rest, '/');
        if (slash) {
            if (strcmp(slash, "/cancel") != 0) {
                send_error_json(conn, 404, "Not Found", "Unknown job sub-route.");
                return 404;
            }
            size_t ilen = (size_t)(slash - rest);
            if (ilen == 0 || ilen >= sizeof(job_id)) {
                send_error_json(conn, 400, "Bad Request", "Invalid job ID.");
                return 400;
            }
            memcpy(job_id, rest, ilen);
            job_id[ilen] = '\0';
            is_cancel = true;
        } else {
            snprintf(job_id, sizeof(job_id), "%s", rest);
        }

        if (is_cancel) {
            if (strcmp(ri->request_method, "POST") != 0) {
                send_error_json(conn, 405, "Method Not Allowed", "Use POST to cancel a job.");
                return 405;
            }
            if (!st_online_job_cancel(job_id)) {
                send_error_json(conn, 404, "Not Found", "Analysis job not found.");
                return 404;
            }
            cJSON *o = cJSON_CreateObject();
            cJSON_AddStringToObject(o, "job_id", job_id);
            cJSON_AddBoolToObject(o, "cancellation_requested", true);
            char *s = cJSON_PrintUnformatted(o);
            cJSON_Delete(o);
            send_json_response(conn, 200, "OK", s);
            free(s);
            return 200;
        }

        cJSON *st = st_online_job_status_json(job_id);
        if (!st) {
            send_error_json(conn, 404, "Not Found", "Analysis job not found.");
            return 404;
        }
        char *s = cJSON_PrintUnformatted(st);
        cJSON_Delete(st);
        send_json_response(conn, 200, "OK", s);
        free(s);
        return 200;
    }

    send_error_json(conn, 404, "Not Found", "Analysis endpoint not found.");
    return 404;
}

static int handle_reports_dispatch(struct mg_connection *conn, void *cbdata) {
    ServerCtx *ctx = (ServerCtx *)cbdata;
    const struct mg_request_info *ri = mg_get_request_info(conn);
    const char *uri = ri->local_uri;

    if (strcmp(uri, "/api/reports") == 0 || strcmp(uri, "/api/reports/") == 0) {
        int limit = 15;
        if (ri->query_string) {
            char lbuf[16] = {0};
            if (mg_get_var(ri->query_string, strlen(ri->query_string), "limit", lbuf, sizeof(lbuf)) > 0) {
                limit = atoi(lbuf);
                if (limit < 1) limit = 1;
                if (limit > 50) limit = 50;
            }
        }
        cJSON *arr = st_repo_list_recent_reports_json(ctx->repo, limit);
        char *s = cJSON_PrintUnformatted(arr);
        cJSON_Delete(arr);
        send_json_response(conn, 200, "OK", s);
        free(s);
        return 200;
    }

    if (strcmp(uri, "/api/reports/analytics") == 0 || strcmp(uri, "/api/reports/analytics/") == 0) {
        cJSON *ha = st_repo_get_history_analytics_json(ctx->repo);
        char *s = cJSON_PrintUnformatted(ha);
        cJSON_Delete(ha);
        send_json_response(conn, 200, "OK", s);
        free(s);
        return 200;
    }

    if (strncmp(uri, "/api/reports/", 13) == 0) {
        const char *rest = uri + 13;
        char rep_id[96];
        bool is_export = false;
        const char *slash = strchr(rest, '/');
        if (slash) {
            if (strcmp(slash, "/export") != 0) {
                send_error_json(conn, 404, "Not Found", "Unknown report sub-route.");
                return 404;
            }
            size_t ilen = (size_t)(slash - rest);
            if (ilen == 0 || ilen >= sizeof(rep_id)) {
                send_error_json(conn, 400, "Bad Request", "Invalid report ID.");
                return 400;
            }
            memcpy(rep_id, rest, ilen);
            rep_id[ilen] = '\0';
            is_export = true;
        } else {
            snprintf(rep_id, sizeof(rep_id), "%s", rest);
        }

        char *json = st_repo_get_report_json(ctx->repo, rep_id);
        if (!json) {
            send_error_json(conn, 404, "Not Found", "Report not found.");
            return 404;
        }

        /* Hydrate analytics on the fly for older saved reports that predate V2 */
        cJSON *parsed = cJSON_Parse(json);
        if (parsed) {
            if (!cJSON_GetObjectItemCaseSensitive(parsed, "analytics")) {
                cJSON *hydrated = st_build_analytics_from_saved_report(parsed);
                if (hydrated) {
                    cJSON_AddItemToObject(parsed, "analytics", hydrated);
                }
            }
            if (!cJSON_GetObjectItemCaseSensitive(parsed, "analysis_mode")) {
                cJSON_AddStringToObject(parsed, "analysis_mode", "local");
            }
        }

        if (is_export) {
            free(json);
            char *pretty = parsed ? cJSON_Print(parsed) : NULL;
            cJSON_Delete(parsed);
            size_t plen = pretty ? strlen(pretty) : 2;
            mg_printf(
                conn,
                "HTTP/1.1 200 OK\r\n"
                "Content-Type: application/json; charset=utf-8\r\n"
                "Content-Disposition: attachment; filename=\"scholartrace_report_%s.json\"\r\n"
                "Content-Length: %zu\r\n"
                "Connection: close\r\n\r\n",
                rep_id, plen
            );
            mg_write(conn, pretty ? pretty : "{}", plen);
            free(pretty);
            return 200;
        } else {
            if (parsed) {
                free(json);
                json = cJSON_PrintUnformatted(parsed);
                cJSON_Delete(parsed);
            }
            send_json_response(conn, 200, "OK", json);
            free(json);
            return 200;
        }
    }

    send_error_json(conn, 404, "Not Found", "Report endpoint not found.");
    return 404;
}

static int handle_trace(struct mg_connection *conn, void *cbdata) {
    ServerCtx *ctx = (ServerCtx *)cbdata;
    const struct mg_request_info *ri = mg_get_request_info(conn);
    if (strcmp(ri->request_method, "POST") != 0) {
        send_error_json(conn, 405, "Method Not Allowed", "Use POST for /api/algorithms/trace");
        return 405;
    }
    size_t body_len = 0;
    unsigned char *body = read_request_body(conn, 65536, &body_len);
    if (!body) {
        send_error_json(conn, 400, "Bad Request", "Empty trace request.");
        return 400;
    }
    cJSON *req = cJSON_Parse((const char *)body);
    free(body);
    if (!req) {
        send_error_json(conn, 400, "Bad Request", "Malformed JSON body.");
        return 400;
    }

    cJSON *txt = cJSON_GetObjectItemCaseSensitive(req, "text");
    if (!cJSON_IsString(txt) || !txt->valuestring || !txt->valuestring[0]) {
        cJSON_Delete(req);
        send_error_json(conn, 400, "Bad Request", "Missing 'text' field for algorithm trace.");
        return 400;
    }

    StAnalysisConfig cfg = st_default_config();
    cJSON *jk = cJSON_GetObjectItemCaseSensitive(req, "k");
    cJSON *jw = cJSON_GetObjectItemCaseSensitive(req, "w");
    cJSON *jm = cJSON_GetObjectItemCaseSensitive(req, "min_passage_length");
    cJSON *jl = cJSON_GetObjectItemCaseSensitive(req, "enable_lcs");
    cJSON *jb = cJSON_GetObjectItemCaseSensitive(req, "exclude_bibliography");
    cJSON *jq = cJSON_GetObjectItemCaseSensitive(req, "exclude_quotes");
    cJSON *ji = cJSON_GetObjectItemCaseSensitive(req, "exclude_insignificant_matches");

    if (cJSON_IsNumber(jk)) cfg.k = jk->valueint;
    if (cJSON_IsNumber(jw)) cfg.w = jw->valueint;
    if (cJSON_IsNumber(jm)) cfg.min_passage_length = jm->valueint;
    if (cJSON_IsBool(jl)) cfg.enable_lcs = cJSON_IsTrue(jl);
    if (cJSON_IsBool(jb)) cfg.exclude_bibliography = cJSON_IsTrue(jb);
    if (cJSON_IsBool(jq)) cfg.exclude_quotes = cJSON_IsTrue(jq);
    if (cJSON_IsBool(ji)) cfg.exclude_insignificant_matches = cJSON_IsTrue(ji);

    if (cfg.k < 2 || cfg.k > 12 || cfg.w < 1 || cfg.w > 12 ||
        cfg.min_passage_length < 3 || cfg.min_passage_length > 100) {
        cJSON_Delete(req);
        send_error_json(conn, 400, "Bad Request", "Invalid trace parameters.");
        return 400;
    }

    StTokenizedDoc qdoc;
    if (st_tokenize_text(txt->valuestring, "trace_input", cfg.exclude_bibliography, cfg.exclude_quotes, &qdoc) != 0 ||
        qdoc.eligible_token_count == 0) {
        cJSON_Delete(req);
        st_tokenized_doc_free(&qdoc);
        send_error_json(conn, 400, "Bad Request", "Input text contains no eligible tokens to trace.");
        return 400;
    }
    cJSON_Delete(req);

    st_repo_lock(ctx->repo);
    StInvertedIndex *transient = NULL;
    const StInvertedIndex *active_idx = st_repo_get_index(ctx->repo);
    if (cfg.k != st_repo_get_k(ctx->repo) || cfg.w != st_repo_get_w(ctx->repo)) {
        transient = st_repo_build_transient_index(ctx->repo, cfg.k, cfg.w);
        active_idx = transient;
    }
    cJSON *trace = st_trace_algorithm_pipeline(
        &qdoc, active_idx, st_repo_doc_lookup_cb, st_repo_title_lookup_cb, ctx->repo, &cfg
    );
    if (transient) st_index_destroy(transient);
    st_repo_unlock(ctx->repo);
    st_tokenized_doc_free(&qdoc);

    if (!trace) {
        send_error_json(conn, 500, "Internal Server Error", "Algorithm trace failed.");
        return 500;
    }
    char *s = cJSON_PrintUnformatted(trace);
    cJSON_Delete(trace);
    send_json_response(conn, 200, "OK", s);
    free(s);
    return 200;
}

static int handle_discover_dispatch(struct mg_connection *conn, void *cbdata) {
    ServerCtx *ctx = (ServerCtx *)cbdata;
    const struct mg_request_info *ri = mg_get_request_info(conn);
    const char *uri = ri->local_uri;

    if (strcmp(uri, "/api/discover/providers") == 0) {
        cJSON *o = st_academic_providers_status_json();
        char *s = cJSON_PrintUnformatted(o);
        cJSON_Delete(o);
        send_json_response(conn, 200, "OK", s);
        free(s);
        return 200;
    }

    if (strcmp(uri, "/api/discover/search") == 0) {
        char q[512] = {0};
        char field[32] = "all";
        char provider[32] = "all";
        char sort[32] = "relevance";
        char yf[16] = {0};
        char yt[16] = {0};
        char oa[16] = {0};
        char pg[16] = {0};
        char pp[16] = {0};

        if (ri->query_string) {
            size_t qslen = strlen(ri->query_string);
            mg_get_var(ri->query_string, qslen, "q", q, sizeof(q));
            mg_get_var(ri->query_string, qslen, "field", field, sizeof(field));
            mg_get_var(ri->query_string, qslen, "provider", provider, sizeof(provider));
            mg_get_var(ri->query_string, qslen, "sort", sort, sizeof(sort));
            mg_get_var(ri->query_string, qslen, "year_from", yf, sizeof(yf));
            mg_get_var(ri->query_string, qslen, "year_to", yt, sizeof(yt));
            mg_get_var(ri->query_string, qslen, "open_access", oa, sizeof(oa));
            mg_get_var(ri->query_string, qslen, "page", pg, sizeof(pg));
            mg_get_var(ri->query_string, qslen, "per_page", pp, sizeof(pp));
        }

        if (!q[0]) {
            send_error_json(conn, 400, "Bad Request", "Provide a search query ('q').");
            return 400;
        }

        StSearchRequest req;
        memset(&req, 0, sizeof(req));
        req.query = q;
        req.field = field[0] ? field : "all";
        req.provider = provider[0] ? provider : "all";
        req.sort = sort[0] ? sort : "relevance";
        req.year_from = yf[0] ? atoi(yf) : 0;
        req.year_to = yt[0] ? atoi(yt) : 0;
        req.open_access_only = (strcasecmp(oa, "true") == 0 || strcmp(oa, "1") == 0);
        req.page = pg[0] ? atoi(pg) : 1;
        req.per_page = pp[0] ? atoi(pp) : 10;
        if (req.page < 1) req.page = 1;
        if (req.page > 50) req.page = 50;
        if (req.per_page < 1) req.per_page = 1;
        if (req.per_page > 20) req.per_page = 20;

        StSearchResponse sr;
        if (st_academic_search(ctx->repo, &req, NULL, &sr) != 0) {
            send_error_json(conn, 502, "Bad Gateway", "Academic search failed across external providers.");
            return 502;
        }

        cJSON *resp = st_search_response_to_json(&sr);
        st_search_response_free(&sr);
        char *s = cJSON_PrintUnformatted(resp);
        cJSON_Delete(resp);
        send_json_response(conn, 200, "OK", s);
        free(s);
        return 200;
    }

    if (strcmp(uri, "/api/discover/import") == 0) {
        if (strcmp(ri->request_method, "POST") != 0) {
            send_error_json(conn, 405, "Method Not Allowed", "Use POST for /api/discover/import");
            return 405;
        }
        size_t body_len = 0;
        unsigned char *body = read_request_body(conn, 262144, &body_len);
        if (!body) {
            send_error_json(conn, 400, "Bad Request", "Empty import request body.");
            return 400;
        }
        cJSON *req_json = cJSON_Parse((const char *)body);
        free(body);
        if (!req_json || !cJSON_IsObject(req_json)) {
            cJSON_Delete(req_json);
            send_error_json(conn, 400, "Bad Request", "Malformed JSON body.");
            return 400;
        }

        StDiscoveredPaper cand;
        if (st_discovered_paper_from_json(req_json, &cand) != 0) {
            cJSON_Delete(req_json);
            send_error_json(conn, 400, "Bad Request", "Invalid paper metadata payload.");
            return 400;
        }
        cJSON_Delete(req_json);

        StRetrieveOutcome outcome;
        int rc = st_retrieve_and_index_paper(ctx->repo, &cand, 25, NULL, &outcome);
        st_discovered_paper_free(&cand);

        cJSON *resp = cJSON_CreateObject();
        cJSON_AddBoolToObject(resp, "success", outcome.success);
        cJSON_AddBoolToObject(resp, "was_already_indexed", outcome.was_already_indexed);
        cJSON_AddStringToObject(resp, "indexing_status", outcome.indexing_status);
        cJSON_AddStringToObject(resp, "message", outcome.message);
        if (outcome.resolved_pdf_url[0]) cJSON_AddStringToObject(resp, "resolved_pdf_url", outcome.resolved_pdf_url);
        else cJSON_AddNullToObject(resp, "resolved_pdf_url");

        if (rc == 0 && outcome.paper_id[0]) {
            st_repo_lock(ctx->repo);
            const StPaperRecord *rec = st_repo_find_paper(ctx->repo, outcome.paper_id);
            if (rec) cJSON_AddItemToObject(resp, "paper", st_repo_paper_to_json(rec));
            st_repo_unlock(ctx->repo);
            char *s = cJSON_PrintUnformatted(resp);
            cJSON_Delete(resp);
            send_json_response(conn, outcome.was_already_indexed ? 200 : 201,
                               outcome.was_already_indexed ? "OK" : "Created", s);
            free(s);
            return outcome.was_already_indexed ? 200 : 201;
        }

        cJSON_AddStringToObject(resp, "detail", outcome.message);
        char *s = cJSON_PrintUnformatted(resp);
        cJSON_Delete(resp);
        int status = outcome.full_text_unavailable ? 422 : 400;
        send_json_response(conn, status, outcome.full_text_unavailable ? "Unprocessable Entity" : "Bad Request", s);
        free(s);
        return status;
    }

    send_error_json(conn, 404, "Not Found", "Discovery endpoint not found.");
    return 404;
}

static int handle_bulk_import_dispatch(struct mg_connection *conn, void *cbdata) {
    ServerCtx *ctx = (ServerCtx *)cbdata;
    const struct mg_request_info *ri = mg_get_request_info(conn);
    const char *uri = ri->local_uri;

    if (strcmp(uri, "/api/bulk-import/meta") == 0) {
        cJSON *o = st_bulk_import_meta_json(ctx->repo);
        char *s = cJSON_PrintUnformatted(o);
        cJSON_Delete(o);
        send_json_response(conn, 200, "OK", s);
        free(s);
        return 200;
    }

    if (strcmp(uri, "/api/bulk-import/jobs") == 0) {
        cJSON *arr = st_repo_bulk_jobs_list_json(ctx->repo, 15);
        cJSON *wrap = cJSON_CreateObject();
        cJSON_AddItemToObject(wrap, "jobs", arr ? arr : cJSON_CreateArray());
        char *s = cJSON_PrintUnformatted(wrap);
        cJSON_Delete(wrap);
        send_json_response(conn, 200, "OK", s);
        free(s);
        return 200;
    }

    if (strcmp(uri, "/api/bulk-import/status") == 0 || strcmp(uri, "/api/bulk-import") == 0 ||
        strcmp(uri, "/api/bulk-import/") == 0) {
        char job_id[64] = {0};
        if (ri->query_string) {
            mg_get_var(ri->query_string, strlen(ri->query_string), "job_id", job_id, sizeof(job_id));
        }
        cJSON *o = st_bulk_import_status_json(ctx->repo, job_id[0] ? job_id : NULL);
        char *s = cJSON_PrintUnformatted(o);
        cJSON_Delete(o);
        send_json_response(conn, 200, "OK", s);
        free(s);
        return 200;
    }

    if (strcmp(uri, "/api/bulk-import/start") == 0) {
        if (strcmp(ri->request_method, "POST") != 0) {
            send_error_json(conn, 405, "Method Not Allowed", "Use POST for /api/bulk-import/start");
            return 405;
        }
        size_t body_len = 0;
        unsigned char *body = read_request_body(conn, 65536, &body_len);
        cJSON *req = (body && body_len > 0) ? cJSON_Parse((const char *)body) : cJSON_CreateObject();
        free(body);
        if (!req || !cJSON_IsObject(req)) {
            cJSON_Delete(req);
            send_error_json(conn, 400, "Bad Request", "Malformed JSON body.");
            return 400;
        }

        StBulkImportOptions opts;
        memset(&opts, 0, sizeof(opts));
        cJSON *jt = cJSON_GetObjectItemCaseSensitive(req, "target_count");
        opts.target_count = cJSON_IsNumber(jt) ? jt->valueint : 100;
        cJSON *jd = cJSON_GetObjectItemCaseSensitive(req, "max_disk_mb");
        opts.max_disk_mb = cJSON_IsNumber(jd) ? jd->valueint : 0;
        cJSON *jw = cJSON_GetObjectItemCaseSensitive(req, "worker_threads");
        opts.worker_threads = cJSON_IsNumber(jw) ? jw->valueint : 0;

        const char *subj_ptrs[16];
        size_t subj_n = 0;
        cJSON *js = cJSON_GetObjectItemCaseSensitive(req, "subjects");
        if (cJSON_IsArray(js)) {
            cJSON *it = NULL;
            cJSON_ArrayForEach(it, js) {
                if (cJSON_IsString(it) && it->valuestring && it->valuestring[0] && subj_n < 16) {
                    subj_ptrs[subj_n++] = it->valuestring;
                }
            }
        }
        if (subj_n > 0) {
            opts.subjects = subj_ptrs;
            opts.subject_count = subj_n;
        }

        const char *prov_ptrs[12];
        size_t prov_n = 0;
        cJSON *jp = cJSON_GetObjectItemCaseSensitive(req, "providers");
        if (cJSON_IsArray(jp)) {
            cJSON *it = NULL;
            cJSON_ArrayForEach(it, jp) {
                if (cJSON_IsString(it) && it->valuestring && it->valuestring[0] && prov_n < 12) {
                    prov_ptrs[prov_n++] = it->valuestring;
                }
            }
        }
        if (prov_n > 0) {
            opts.providers = prov_ptrs;
            opts.provider_count = prov_n;
        }

        char job_id[64] = {0};
        char err[512] = {0};
        int rc = st_bulk_import_start(ctx->repo, &opts, job_id, sizeof(job_id), err, sizeof(err));
        cJSON_Delete(req);
        if (rc != 0) {
            send_error_json(conn, 409, "Conflict", err);
            return 409;
        }
        cJSON *st = st_bulk_import_status_json(ctx->repo, job_id);
        char *s = cJSON_PrintUnformatted(st);
        cJSON_Delete(st);
        send_json_response(conn, 202, "Accepted", s);
        free(s);
        return 202;
    }

    if (strcmp(uri, "/api/bulk-import/pause") == 0 ||
        strcmp(uri, "/api/bulk-import/resume") == 0 ||
        strcmp(uri, "/api/bulk-import/cancel") == 0) {
        if (strcmp(ri->request_method, "POST") != 0) {
            send_error_json(conn, 405, "Method Not Allowed", "Use POST for bulk import control actions.");
            return 405;
        }
        size_t body_len = 0;
        unsigned char *body = read_request_body(conn, 16384, &body_len);
        cJSON *req = (body && body_len > 0) ? cJSON_Parse((const char *)body) : NULL;
        free(body);
        const char *job_id = NULL;
        if (req && cJSON_IsObject(req)) {
            cJSON *ji = cJSON_GetObjectItemCaseSensitive(req, "job_id");
            if (cJSON_IsString(ji) && ji->valuestring && ji->valuestring[0]) job_id = ji->valuestring;
        }

        char err[512] = {0};
        int rc = -1;
        if (strcmp(uri, "/api/bulk-import/pause") == 0) {
            rc = st_bulk_import_pause(ctx->repo, job_id, err, sizeof(err));
        } else if (strcmp(uri, "/api/bulk-import/resume") == 0) {
            rc = st_bulk_import_resume(ctx->repo, job_id, err, sizeof(err));
        } else {
            rc = st_bulk_import_cancel(ctx->repo, job_id, err, sizeof(err));
        }
        char saved_jid[64] = {0};
        if (job_id) snprintf(saved_jid, sizeof(saved_jid), "%s", job_id);
        cJSON_Delete(req);

        if (rc != 0) {
            send_error_json(conn, 400, "Bad Request", err);
            return 400;
        }
        cJSON *st = st_bulk_import_status_json(ctx->repo, saved_jid[0] ? saved_jid : NULL);
        char *s = cJSON_PrintUnformatted(st);
        cJSON_Delete(st);
        send_json_response(conn, 200, "OK", s);
        free(s);
        return 200;
    }

    send_error_json(conn, 404, "Not Found", "Bulk import endpoint not found.");
    return 404;
}

int st_http_server_run(StRepository *repo, const char *web_dir, int port) {
    if (!repo) return 1;

    ServerCtx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.repo = repo;
    snprintf(ctx.web_dir, sizeof(ctx.web_dir), "%s", (web_dir && *web_dir) ? web_dir : "web");

    char port_str[32];
    snprintf(port_str, sizeof(port_str), "127.0.0.1:%d", port);

    const char *options[] = {
        "document_root", ctx.web_dir,
        "listening_ports", port_str,
        "num_threads", "8",
        "enable_directory_listing", "no",
        "index_files", "index.html",
        "static_file_max_age", "0",
        "additional_header", "Cache-Control: no-cache, must-revalidate",
        NULL
    };

    mg_init_library(0);
    struct mg_callbacks callbacks;
    memset(&callbacks, 0, sizeof(callbacks));

    struct mg_context *mg = mg_start(&callbacks, NULL, options);
    if (!mg) {
        fprintf(stderr, "Failed to start CivetWeb HTTP server on %s (web_dir=%s)\n", port_str, ctx.web_dir);
        mg_exit_library();
        return 1;
    }

    mg_set_request_handler(mg, "/api/health", handle_health, &ctx);
    mg_set_request_handler(mg, "/api/stats", handle_stats, &ctx);
    mg_set_request_handler(mg, "/api/references", handle_references_dispatch, &ctx);
    mg_set_request_handler(mg, "/api/discover", handle_discover_dispatch, &ctx);
    mg_set_request_handler(mg, "/api/bulk-import", handle_bulk_import_dispatch, &ctx);
    mg_set_request_handler(mg, "/api/analyze", handle_analyze_dispatch, &ctx);
    mg_set_request_handler(mg, "/api/reports", handle_reports_dispatch, &ctx);
    mg_set_request_handler(mg, "/api/algorithms/trace", handle_trace, &ctx);

    signal(SIGINT, handle_signal);
    signal(SIGTERM, handle_signal);

    StRepoStats stats;
    st_repo_get_stats(repo, &stats);
    printf("========================================================================\n");
    printf("  ScholarTrace C17 Server running at http://127.0.0.1:%d\n", port);
    printf("  Static UI Directory : %s\n", ctx.web_dir);
    printf("  Indexed Papers      : %zu (%zu unique fingerprints)\n",
           stats.total_papers, stats.unique_fingerprints);
    printf("  Press Ctrl+C to stop.\n");
    printf("========================================================================\n");
    fflush(stdout);

    while (!g_stop_server) {
        st_sleep_ms(100);
    }

    printf("\nShutting down ScholarTrace C17 server...\n");
    st_bulk_importer_shutdown();
    st_online_jobs_shutdown();
    mg_stop(mg);
    mg_exit_library();
    return 0;
}
