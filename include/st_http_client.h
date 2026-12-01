#ifndef ST_HTTP_CLIENT_H
#define ST_HTTP_CLIENT_H

#include <stdbool.h>
#include <stddef.h>

typedef struct {
    char openalex_api_key[256];
    char core_api_key[256];
    char contact_email[256];
    char unpaywall_email[256];
    char crossref_mailto[256];
    char semantic_scholar_api_key[256];
    bool europe_pmc_enabled;
    int max_queries;
    int max_candidates_per_query;
    int max_downloads;
    int max_disk_mb;
    int bulk_max_disk_mb;
    int bulk_workers;
    int online_timeout_sec;
    int per_request_timeout_sec;
    size_t max_download_bytes;
} StOnlineConfig;

typedef struct {
    int status_code;
    char content_type[128];
    char final_url[1024];
    unsigned char *body;
    size_t body_len;
    bool timed_out;
    bool cancelled;
    bool rate_limited;
    char error[256];
} StHttpResponse;

/* Load configuration from environment variables with conservative student-laptop defaults. */
void st_load_online_config(StOnlineConfig *cfg);

/* Pure ISO C17 SHA-256 returning 64-char lowercase hex string (+ NUL). out_hex must be >= 65 bytes. */
void st_sha256_hex(const void *data, size_t len, char *out_hex);

/* Percent-encode a string for safe inclusion in URL query parameters. Caller frees result. */
char *st_url_encode(const char *raw);

/* Validate an external URL for SSRF & injection safety:
 *   - Strict https:// scheme only
 *   - No credentials, whitespace, or control chars
 *   - Rejects localhost, .local, .internal, loopback/private/link-local/reserved IPv4 & IPv6
 *   - Optionally resolves DNS via getaddrinfo() and rejects any private/loopback resolved IPs
 * Returns 0 if safe, -1 if blocked (reason written to err_buf).
 */
int st_validate_external_url(
    const char *url,
    bool check_dns,
    char *err_buf,
    size_t err_sz
);

/* Securely fetch an external HTTPS URL via fork() + execvp("curl") with:
 *   - SSRF validation on initial URL AND every HTTP redirect hop (max 5 hops)
 *   - Per-provider request throttling
 *   - Exponential backoff retries on HTTP 429 / 503
 *   - Explicit timeout, size cap, and cooperative cancellation via *cancel_flag
 *   - Optional extra HTTP header (e.g., "x-api-key: ...")
 * Returns 0 on HTTP 2xx success, -1 otherwise (details populated in out_resp).
 */
int st_http_get(
    const char *url,
    const char *provider_key,
    const char *extra_header,
    size_t max_bytes,
    int timeout_sec,
    int max_retries,
    const volatile int *cancel_flag,
    StHttpResponse *out_resp
);

void st_http_response_free(StHttpResponse *resp);

/* Check total disk usage (in bytes) of files inside a directory. */
size_t st_dir_disk_usage_bytes(const char *dir_path);

#endif /* ST_HTTP_CLIENT_H */
