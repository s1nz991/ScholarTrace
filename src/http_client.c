#define _POSIX_C_SOURCE 200809L

#include "st_http_client.h"
#include "st_platform.h"
#include "st_types.h"

#include <ctype.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifndef _WIN32
#include <arpa/inet.h>
#include <dirent.h>
#include <netdb.h>
#include <netinet/in.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

/* ============================================================================
 * 1. Pure ISO C17 SHA-256 (FIPS 180-4) for Content Checksums & Cache Keys
 * ============================================================================ */

static const uint32_t SHA256_K[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u
};

static inline uint32_t rotr32(uint32_t x, unsigned int n) {
    return (x >> n) | (x << (32u - n));
}

typedef struct {
    uint32_t state[8];
    uint64_t bitlen;
    unsigned char data[64];
    size_t datalen;
} StSha256Ctx;

static void sha256_transform(StSha256Ctx *ctx, const unsigned char block[64]) {
    uint32_t w[64];
    for (int i = 0; i < 16; i++) {
        w[i] = ((uint32_t)block[i * 4] << 24) |
               ((uint32_t)block[i * 4 + 1] << 16) |
               ((uint32_t)block[i * 4 + 2] << 8) |
               ((uint32_t)block[i * 4 + 3]);
    }
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = rotr32(w[i - 15], 7) ^ rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = rotr32(w[i - 2], 17) ^ rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }

    uint32_t a = ctx->state[0], b = ctx->state[1], c = ctx->state[2], d = ctx->state[3];
    uint32_t e = ctx->state[4], f = ctx->state[5], g = ctx->state[6], h = ctx->state[7];

    for (int i = 0; i < 64; i++) {
        uint32_t S1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t t1 = h + S1 + ch + SHA256_K[i] + w[i];
        uint32_t S0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t2 = S0 + maj;

        h = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }

    ctx->state[0] += a; ctx->state[1] += b; ctx->state[2] += c; ctx->state[3] += d;
    ctx->state[4] += e; ctx->state[5] += f; ctx->state[6] += g; ctx->state[7] += h;
}

void st_sha256_hex(const void *data, size_t len, char *out_hex) {
    StSha256Ctx ctx;
    ctx.state[0] = 0x6a09e667u; ctx.state[1] = 0xbb67ae85u;
    ctx.state[2] = 0x3c6ef372u; ctx.state[3] = 0xa54ff53au;
    ctx.state[4] = 0x510e527fu; ctx.state[5] = 0x9b05688cu;
    ctx.state[6] = 0x1f83d9abu; ctx.state[7] = 0x5be0cd19u;
    ctx.bitlen = 0;
    ctx.datalen = 0;

    const unsigned char *bytes = (const unsigned char *)data;
    for (size_t i = 0; i < len; i++) {
        ctx.data[ctx.datalen++] = bytes[i];
        if (ctx.datalen == 64) {
            sha256_transform(&ctx, ctx.data);
            ctx.bitlen += 512;
            ctx.datalen = 0;
        }
    }

    size_t i = ctx.datalen;
    ctx.data[i++] = 0x80;
    if (ctx.datalen < 56) {
        while (i < 56) ctx.data[i++] = 0x00;
    } else {
        while (i < 64) ctx.data[i++] = 0x00;
        sha256_transform(&ctx, ctx.data);
        memset(ctx.data, 0, 56);
    }

    ctx.bitlen += (uint64_t)ctx.datalen * 8u;
    for (int k = 0; k < 8; k++) {
        ctx.data[63 - k] = (unsigned char)((ctx.bitlen >> (k * 8)) & 0xffu);
    }
    sha256_transform(&ctx, ctx.data);

    static const char HEX[] = "0123456789abcdef";
    for (int j = 0; j < 8; j++) {
        uint32_t v = ctx.state[j];
        out_hex[j * 8 + 0] = HEX[(v >> 28) & 0xf];
        out_hex[j * 8 + 1] = HEX[(v >> 24) & 0xf];
        out_hex[j * 8 + 2] = HEX[(v >> 20) & 0xf];
        out_hex[j * 8 + 3] = HEX[(v >> 16) & 0xf];
        out_hex[j * 8 + 4] = HEX[(v >> 12) & 0xf];
        out_hex[j * 8 + 5] = HEX[(v >> 8) & 0xf];
        out_hex[j * 8 + 6] = HEX[(v >> 4) & 0xf];
        out_hex[j * 8 + 7] = HEX[v & 0xf];
    }
    out_hex[64] = '\0';
}

/* ============================================================================
 * 2. Environment Configuration & URL Encoding
 * ============================================================================ */

static void copy_env_str(const char *name, char *dst, size_t sz) {
    const char *v = getenv(name);
    if (v && *v) snprintf(dst, sz, "%s", v);
}

static int read_env_int(const char *name, int def_val, int min_val, int max_val) {
    const char *v = getenv(name);
    if (!v || !*v) return def_val;
    int parsed = atoi(v);
    if (parsed < min_val) return min_val;
    if (parsed > max_val) return max_val;
    return parsed;
}

void st_load_online_config(StOnlineConfig *cfg) {
    if (!cfg) return;
    memset(cfg, 0, sizeof(*cfg));
    copy_env_str("OPENALEX_API_KEY", cfg->openalex_api_key, sizeof(cfg->openalex_api_key));
    copy_env_str("CORE_API_KEY", cfg->core_api_key, sizeof(cfg->core_api_key));
    copy_env_str("SCHOLARTRACE_CONTACT_EMAIL", cfg->contact_email, sizeof(cfg->contact_email));
    copy_env_str("UNPAYWALL_EMAIL", cfg->unpaywall_email, sizeof(cfg->unpaywall_email));
    copy_env_str("CROSSREF_MAILTO", cfg->crossref_mailto, sizeof(cfg->crossref_mailto));
    copy_env_str("SEMANTIC_SCHOLAR_API_KEY", cfg->semantic_scholar_api_key, sizeof(cfg->semantic_scholar_api_key));

    cfg->europe_pmc_enabled = true;
    const char *epmc = getenv("EUROPE_PMC_ENABLED");
    if (epmc && (strcasecmp(epmc, "false") == 0 || strcmp(epmc, "0") == 0)) {
        cfg->europe_pmc_enabled = false;
    }

    if (!cfg->unpaywall_email[0] && cfg->contact_email[0]) {
        snprintf(cfg->unpaywall_email, sizeof(cfg->unpaywall_email), "%s", cfg->contact_email);
    }
    if (!cfg->crossref_mailto[0] && cfg->contact_email[0]) {
        snprintf(cfg->crossref_mailto, sizeof(cfg->crossref_mailto), "%s", cfg->contact_email);
    }

    /* Conservative student-laptop defaults */
    cfg->max_queries = read_env_int("SCHOLARTRACE_MAX_QUERIES", 4, 1, 8);
    cfg->max_candidates_per_query = read_env_int("SCHOLARTRACE_MAX_CANDIDATES_PER_QUERY", 6, 1, 15);
    cfg->max_downloads = read_env_int("SCHOLARTRACE_MAX_DOWNLOADS", 5, 1, 12);
    cfg->max_disk_mb = read_env_int("SCHOLARTRACE_MAX_DISK_MB", 2048, 20, 20480);
    cfg->bulk_max_disk_mb = read_env_int("SCHOLARTRACE_BULK_MAX_DISK_MB", 2048, 50, 20480);
    cfg->bulk_workers = read_env_int("SCHOLARTRACE_BULK_WORKERS", 4, 1, 6);
    cfg->online_timeout_sec = read_env_int("SCHOLARTRACE_ONLINE_TIMEOUT_SEC", 120, 10, 180);
    cfg->per_request_timeout_sec = read_env_int("SCHOLARTRACE_REQUEST_TIMEOUT_SEC", 18, 5, 45);
    int max_pdf_mb = read_env_int("SCHOLARTRACE_MAX_PDF_MB", 15, 2, 25);
    cfg->max_download_bytes = (size_t)max_pdf_mb * 1024U * 1024U;
}

char *st_url_encode(const char *raw) {
    if (!raw) return st_strdup("");
    size_t len = strlen(raw);
    char *out = (char *)malloc(len * 3 + 1);
    if (!out) return NULL;
    static const char HEX[] = "0123456789ABCDEF";
    size_t w = 0;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)raw[i];
        if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            out[w++] = (char)c;
        } else if (c == ' ') {
            out[w++] = '+';
        } else {
            out[w++] = '%';
            out[w++] = HEX[(c >> 4) & 0xf];
            out[w++] = HEX[c & 0xf];
        }
    }
    out[w] = '\0';
    return out;
}

/* ============================================================================
 * 3. SSRF-Hardened URL & DNS Validator
 * ============================================================================ */

static void set_err(char *buf, size_t sz, const char *msg) {
    if (buf && sz > 0) snprintf(buf, sz, "%s", msg ? msg : "Request error");
}

static bool is_private_ipv4(uint32_t host_order_ip) {
    unsigned int a = (host_order_ip >> 24) & 0xffu;
    unsigned int b = (host_order_ip >> 16) & 0xffu;
    if (a == 0) return true;                          /* 0.0.0.0/8 */
    if (a == 10) return true;                         /* 10.0.0.0/8 */
    if (a == 100 && (b >= 64 && b <= 127)) return true; /* 100.64.0.0/10 CGNAT */
    if (a == 127) return true;                        /* 127.0.0.0/8 loopback */
    if (a == 169 && b == 254) return true;            /* 169.254.0.0/16 link-local / cloud metadata */
    if (a == 172 && (b >= 16 && b <= 31)) return true;/* 172.16.0.0/12 */
    if (a == 192 && b == 168) return true;            /* 192.168.0.0/16 */
    if (a == 198 && (b == 18 || b == 19)) return true;/* 198.18.0.0/15 */
    if (a >= 224) return true;                        /* multicast & reserved */
    return false;
}

static bool is_private_ipv6(const struct in6_addr *addr) {
    const unsigned char *b = addr->s6_addr;
    bool all_zero = true;
    for (int i = 0; i < 15; i++) {
        if (b[i] != 0) { all_zero = false; break; }
    }
    if (all_zero && (b[15] == 0 || b[15] == 1)) return true; /* :: and ::1 */
    if ((b[0] & 0xfe) == 0xfc) return true;                  /* fc00::/7 unique local */
    if (b[0] == 0xfe && (b[1] & 0xc0) == 0x80) return true;  /* fe80::/10 link-local */
    if (b[0] == 0xff) return true;                           /* multicast */
    /* IPv4-mapped IPv6 ::ffff:a.b.c.d */
    bool v4_mapped = true;
    for (int i = 0; i < 10; i++) if (b[i] != 0) v4_mapped = false;
    if (v4_mapped && b[10] == 0xff && b[11] == 0xff) {
        uint32_t ip4 = ((uint32_t)b[12] << 24) | ((uint32_t)b[13] << 16) |
                       ((uint32_t)b[14] << 8) | (uint32_t)b[15];
        return is_private_ipv4(ip4);
    }
    return false;
}

static bool ends_with_icase(const char *str, const char *suffix) {
    size_t slen = strlen(str);
    size_t suflen = strlen(suffix);
    if (slen < suflen) return false;
    return strcasecmp(str + (slen - suflen), suffix) == 0;
}

int st_validate_external_url(const char *url, bool check_dns, char *err_buf, size_t err_sz) {
    if (!url || !*url) {
        set_err(err_buf, err_sz, "Empty URL.");
        return -1;
    }
    size_t ulen = strlen(url);
    if (ulen > 2048) {
        set_err(err_buf, err_sz, "URL exceeds maximum allowed length.");
        return -1;
    }
    for (size_t i = 0; i < ulen; i++) {
        unsigned char c = (unsigned char)url[i];
        if (c <= 0x20 || c == 0x7f || c == '\\') {
            set_err(err_buf, err_sz, "URL contains illegal whitespace or control characters.");
            return -1;
        }
    }
    if (strncmp(url, "https://", 8) != 0) {
        set_err(err_buf, err_sz, "Only HTTPS URLs are permitted for external academic requests.");
        return -1;
    }

    const char *authority = url + 8;
    const char *path_start = strpbrk(authority, "/?#");
    size_t auth_len = path_start ? (size_t)(path_start - authority) : strlen(authority);
    if (auth_len == 0 || auth_len >= 256) {
        set_err(err_buf, err_sz, "Invalid URL host.");
        return -1;
    }

    char auth[260];
    memcpy(auth, authority, auth_len);
    auth[auth_len] = '\0';

    /* Reject userinfo@host */
    if (strchr(auth, '@') != NULL) {
        set_err(err_buf, err_sz, "Embedded credentials in URLs are not permitted.");
        return -1;
    }

    /* Extract host (stripping optional :port) */
    char host[256];
    if (auth[0] == '[') {
        /* IPv6 literal */
        const char *close = strchr(auth, ']');
        if (!close) {
            set_err(err_buf, err_sz, "Malformed IPv6 host literal.");
            return -1;
        }
        size_t hlen = (size_t)(close - (auth + 1));
        if (hlen == 0 || hlen >= sizeof(host)) return -1;
        memcpy(host, auth + 1, hlen);
        host[hlen] = '\0';
        if (close[1] == ':') {
            int port = atoi(close + 2);
            if (port != 443) {
                set_err(err_buf, err_sz, "Non-standard port blocked for SSRF protection.");
                return -1;
            }
        }
    } else {
        const char *colon = strchr(auth, ':');
        size_t hlen = colon ? (size_t)(colon - auth) : auth_len;
        if (hlen == 0 || hlen >= sizeof(host)) return -1;
        memcpy(host, auth, hlen);
        host[hlen] = '\0';
        if (colon) {
            int port = atoi(colon + 1);
            if (port != 443) {
                set_err(err_buf, err_sz, "Non-standard port blocked for SSRF protection.");
                return -1;
            }
        }
    }

    /* Block obvious local/internal hostnames */
    if (strcasecmp(host, "localhost") == 0 ||
        ends_with_icase(host, ".localhost") ||
        ends_with_icase(host, ".local") ||
        ends_with_icase(host, ".internal") ||
        ends_with_icase(host, ".localdomain") ||
        strchr(host, '.') == NULL) {
        set_err(err_buf, err_sz, "Local or internal hostnames are blocked for SSRF protection.");
        return -1;
    }

    /* Reject raw IP literals pointing to private/loopback networks */
    st_net_init_once();
    struct in_addr ip4;
    if (inet_pton(AF_INET, host, &ip4) == 1) {
        if (is_private_ipv4(ntohl(ip4.s_addr))) {
            set_err(err_buf, err_sz, "Private or loopback IPv4 address blocked for SSRF protection.");
            return -1;
        }
    }
    struct in6_addr ip6;
    if (inet_pton(AF_INET6, host, &ip6) == 1) {
        if (is_private_ipv6(&ip6)) {
            set_err(err_buf, err_sz, "Private or loopback IPv6 address blocked for SSRF protection.");
            return -1;
        }
    }

    if (check_dns) {
        struct addrinfo hints;
        memset(&hints, 0, sizeof(hints));
        hints.ai_socktype = SOCK_STREAM;
        hints.ai_family = AF_UNSPEC;
        struct addrinfo *res = NULL;
        int gai = getaddrinfo(host, "443", &hints, &res);
        if (gai != 0 || !res) {
            set_err(err_buf, err_sz, "DNS resolution failed or network is unreachable.");
            return -1;
        }
        bool blocked = false;
        for (struct addrinfo *p = res; p; p = p->ai_next) {
            if (p->ai_family == AF_INET) {
                const struct sockaddr_in *sin = (const struct sockaddr_in *)p->ai_addr;
                if (is_private_ipv4(ntohl(sin->sin_addr.s_addr))) {
                    blocked = true;
                    break;
                }
            } else if (p->ai_family == AF_INET6) {
                const struct sockaddr_in6 *sin6 = (const struct sockaddr_in6 *)p->ai_addr;
                if (is_private_ipv6(&sin6->sin6_addr)) {
                    blocked = true;
                    break;
                }
            }
        }
        freeaddrinfo(res);
        if (blocked) {
            set_err(err_buf, err_sz, "Host resolved to a private or loopback IP address (SSRF blocked).");
            return -1;
        }
    }

    return 0;
}

/* ============================================================================
 * 4. Per-Provider Throttling & Secure curl Subprocess Execution
 * ============================================================================ */

typedef struct {
    const char *key;
    long min_gap_ms;
    long long last_req_ms;
} StRateSlot;

static st_mutex_t g_rate_mutex = ST_MUTEX_INITIALIZER;
static StRateSlot g_rate_slots[] = {
    { "openalex",         150,  0 },
    { "crossref",         200,  0 },
    { "arxiv",            900,  0 },
    { "core",             1200, 0 },
    { "europe_pmc",       200,  0 },
    { "semantic_scholar", 1100, 0 },
    { "unpaywall",        200,  0 },
    { "download",         120,  0 },
};

static long long mono_ms(void) {
    return st_monotonic_ms();
}

static bool sleep_cancellable_ms(long ms, const volatile int *cancel_flag) {
    long elapsed = 0;
    while (elapsed < ms) {
        if (cancel_flag && *cancel_flag) return false;
        st_sleep_ms(25);
        elapsed += 25;
    }
    return !(cancel_flag && *cancel_flag);
}

static bool throttle_provider(const char *provider_key, const volatile int *cancel_flag) {
    if (!provider_key || !*provider_key) return true;
    long wait_ms = 0;

    st_mutex_lock(&g_rate_mutex);
    long long now = mono_ms();
    size_t n = sizeof(g_rate_slots) / sizeof(g_rate_slots[0]);
    for (size_t i = 0; i < n; i++) {
        if (strcmp(g_rate_slots[i].key, provider_key) == 0) {
            if (g_rate_slots[i].last_req_ms > 0) {
                long long diff = now - g_rate_slots[i].last_req_ms;
                if (diff < g_rate_slots[i].min_gap_ms) {
                    wait_ms = (long)(g_rate_slots[i].min_gap_ms - diff);
                }
            }
            g_rate_slots[i].last_req_ms = now + wait_ms;
            break;
        }
    }
    st_mutex_unlock(&g_rate_mutex);

    if (wait_ms > 0) {
        return sleep_cancellable_ms(wait_ms, cancel_flag);
    }
    return true;
}

static void parse_headers_file(
    const char *hdr_path,
    int *out_status,
    char *out_ct,
    size_t ct_sz,
    char *out_location,
    size_t loc_sz,
    int *out_retry_after
) {
    *out_status = 0;
    out_ct[0] = '\0';
    out_location[0] = '\0';
    *out_retry_after = 0;

    FILE *fp = fopen(hdr_path, "rb");
    if (!fp) return;
    char line[2048];
    while (fgets(line, sizeof(line), fp)) {
        size_t len = strlen(line);
        while (len > 0 && (line[len - 1] == '\r' || line[len - 1] == '\n')) line[--len] = '\0';

        if (strncasecmp(line, "HTTP/", 5) == 0) {
            const char *sp = strchr(line, ' ');
            if (sp) *out_status = atoi(sp + 1);
            out_ct[0] = '\0';
            out_location[0] = '\0';
        } else if (strncasecmp(line, "Content-Type:", 13) == 0) {
            const char *v = line + 13;
            while (*v == ' ' || *v == '\t') v++;
            snprintf(out_ct, ct_sz, "%s", v);
            char *semi = strchr(out_ct, ';');
            if (semi) *semi = '\0';
        } else if (strncasecmp(line, "Location:", 9) == 0) {
            const char *v = line + 9;
            while (*v == ' ' || *v == '\t') v++;
            snprintf(out_location, loc_sz, "%s", v);
        } else if (strncasecmp(line, "Retry-After:", 12) == 0) {
            const char *v = line + 12;
            while (*v == ' ' || *v == '\t') v++;
            int sec = atoi(v);
            if (sec > 0 && sec <= 10) *out_retry_after = sec;
        }
    }
    fclose(fp);
}

static void resolve_redirect_url(const char *base_url, const char *location, char *out_url, size_t out_sz) {
    if (strncmp(location, "https://", 8) == 0) {
        snprintf(out_url, out_sz, "%s", location);
        return;
    }
    if (strncmp(location, "http://", 7) == 0) {
        /* Safely upgrade http:// redirects from DOI/handle resolvers to https:// */
        snprintf(out_url, out_sz, "https://%s", location + 7);
        return;
    }
    /* Extract scheme + host from base_url */
    const char *after_scheme = strstr(base_url, "://");
    if (!after_scheme) {
        snprintf(out_url, out_sz, "%s", location);
        return;
    }
    const char *path = strchr(after_scheme + 3, '/');
    size_t origin_len = path ? (size_t)(path - base_url) : strlen(base_url);
    if (location[0] == '/') {
        snprintf(out_url, out_sz, "%.*s%s", (int)origin_len, base_url, location);
    } else {
        snprintf(out_url, out_sz, "%.*s/%s", (int)origin_len, base_url, location);
    }
}

static int run_curl_single_hop(
    const char *url,
    const char *user_agent,
    const char *extra_header,
    size_t max_bytes,
    int timeout_sec,
    const volatile int *cancel_flag,
    int *out_status,
    char *out_ct,
    size_t ct_sz,
    char *out_location,
    size_t loc_sz,
    int *out_retry_after,
    unsigned char **out_body,
    size_t *out_body_len,
    bool *out_timed_out,
    bool *out_cancelled,
    char *err_buf,
    size_t err_sz
) {
    *out_status = 0;
    *out_body = NULL;
    *out_body_len = 0;
    *out_timed_out = false;
    *out_cancelled = false;

    char body_path[512];
    char hdr_path[512];
    if (st_create_temp_file("stb", body_path, sizeof(body_path)) != 0) {
        set_err(err_buf, err_sz, "Failed creating temp file for HTTP response.");
        return -1;
    }
    if (st_create_temp_file("sth", hdr_path, sizeof(hdr_path)) != 0) {
        st_unlink_file(body_path);
        set_err(err_buf, err_sz, "Failed creating temp file for HTTP headers.");
        return -1;
    }

    char max_str[32];
    char timeout_str[16];
    char conn_str[16];
    snprintf(max_str, sizeof(max_str), "%zu", max_bytes);
    int eff_timeout = timeout_sec > 0 ? timeout_sec : 18;
    int conn_timeout = eff_timeout < 10 ? eff_timeout : 10;
    snprintf(timeout_str, sizeof(timeout_str), "%d", eff_timeout);
    snprintf(conn_str, sizeof(conn_str), "%d", conn_timeout);

    const char *argv[28];
    int argc = 0;
#ifdef _WIN32
    argv[argc++] = "curl.exe";
#else
    argv[argc++] = "curl";
#endif
    argv[argc++] = "-sS";
    argv[argc++] = "--proto";
    argv[argc++] = "=https";
    argv[argc++] = "--max-redirs";
    argv[argc++] = "0";
    argv[argc++] = "--connect-timeout";
    argv[argc++] = conn_str;
    argv[argc++] = "--max-time";
    argv[argc++] = timeout_str;
    argv[argc++] = "--max-filesize";
    argv[argc++] = max_str;
    argv[argc++] = "-A";
    argv[argc++] = user_agent;
    if (extra_header && *extra_header) {
        argv[argc++] = "-H";
        argv[argc++] = extra_header;
    }
    argv[argc++] = "-D";
    argv[argc++] = hdr_path;
    argv[argc++] = "-o";
    argv[argc++] = body_path;
    argv[argc++] = "--";
    argv[argc++] = url;
    argv[argc] = NULL;

    int exit_code = -1;
#ifdef _WIN32
    int prc = st_win32_run_process(argv, NULL, NULL, eff_timeout + 3, cancel_flag,
                                   &exit_code, out_timed_out, out_cancelled);
    (void)prc;
#else
    pid_t pid = fork();
    if (pid < 0) {
        st_unlink_file(body_path);
        st_unlink_file(hdr_path);
        set_err(err_buf, err_sz, "Failed to fork curl subprocess.");
        return -1;
    }

    if (pid == 0) {
        /* Child process: invoke curl directly via execvp (zero shell interpretation) */
        execvp("curl", (char *const *)argv);
        _exit(127);
    }

    /* Cooperative wait with cancellation + hard deadline */
    long long start_ms = mono_ms();
    long long hard_limit_ms = (long long)(eff_timeout + 3) * 1000LL;
    int status = 0;
    bool exited = false;

    while (!exited) {
        pid_t r = waitpid(pid, &status, WNOHANG);
        if (r == pid) {
            exited = true;
            break;
        }
        if (r < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (cancel_flag && *cancel_flag) {
            *out_cancelled = true;
            kill(pid, SIGTERM);
            st_sleep_ms(25);
            if (waitpid(pid, &status, WNOHANG) == 0) {
                kill(pid, SIGKILL);
                waitpid(pid, &status, 0);
            }
            break;
        }
        if (mono_ms() - start_ms > hard_limit_ms) {
            *out_timed_out = true;
            kill(pid, SIGTERM);
            st_sleep_ms(25);
            if (waitpid(pid, &status, WNOHANG) == 0) {
                kill(pid, SIGKILL);
                waitpid(pid, &status, 0);
            }
            break;
        }
        st_sleep_ms(25);
    }
    exit_code = (exited && WIFEXITED(status)) ? WEXITSTATUS(status) : -1;
#endif

    if (*out_cancelled) {
        st_unlink_file(body_path);
        st_unlink_file(hdr_path);
        set_err(err_buf, err_sz, "Request cancelled.");
        return -1;
    }
    if (*out_timed_out) {
        st_unlink_file(body_path);
        st_unlink_file(hdr_path);
        set_err(err_buf, err_sz, "External request timed out.");
        return -1;
    }

    parse_headers_file(hdr_path, out_status, out_ct, ct_sz, out_location, loc_sz, out_retry_after);
    st_unlink_file(hdr_path);

    if (exit_code == 28) {
        *out_timed_out = true;
        st_unlink_file(body_path);
        set_err(err_buf, err_sz, "External request timed out.");
        return -1;
    }
    if (exit_code == 63) {
        st_unlink_file(body_path);
        set_err(err_buf, err_sz, "Remote file exceeded configured maximum download size.");
        return -1;
    }
    if (exit_code != 0 && *out_status == 0) {
        st_unlink_file(body_path);
        set_err(err_buf, err_sz, "Network request failed (provider unreachable or TLS error).");
        return -1;
    }

    FILE *fp = fopen(body_path, "rb");
    if (fp) {
        fseek(fp, 0, SEEK_END);
        long sz = ftell(fp);
        rewind(fp);
        if (sz > 0 && (size_t)sz <= max_bytes) {
            unsigned char *buf = (unsigned char *)malloc((size_t)sz + 1);
            if (buf) {
                size_t nr = fread(buf, 1, (size_t)sz, fp);
                buf[nr] = '\0';
                *out_body = buf;
                *out_body_len = nr;
            }
        } else if (sz > (long)max_bytes) {
            fclose(fp);
            st_unlink_file(body_path);
            set_err(err_buf, err_sz, "Downloaded payload exceeded maximum allowed size.");
            return -1;
        }
        fclose(fp);
    }
    st_unlink_file(body_path);
    return 0;
}

int st_http_get(
    const char *url,
    const char *provider_key,
    const char *extra_header,
    size_t max_bytes,
    int timeout_sec,
    int max_retries,
    const volatile int *cancel_flag,
    StHttpResponse *out_resp
) {
    if (!out_resp) return -1;
    memset(out_resp, 0, sizeof(*out_resp));
    if (!url || !*url) {
        set_err(out_resp->error, sizeof(out_resp->error), "Missing URL.");
        return -1;
    }

    StOnlineConfig cfg;
    st_load_online_config(&cfg);
    char user_agent[320];
    if (cfg.contact_email[0]) {
        snprintf(user_agent, sizeof(user_agent), "ScholarTrace/2.0 (mailto:%s)", cfg.contact_email);
    } else {
        snprintf(user_agent, sizeof(user_agent), "ScholarTrace/2.0 (Academic Research Similarity Engine)");
    }

    int retries = max_retries < 0 ? 0 : (max_retries > 3 ? 3 : max_retries);
    long long overall_start = mono_ms();
    long long budget_ms = (long long)(timeout_sec > 0 ? timeout_sec : 20) * 1000LL;

    for (int attempt = 0; attempt <= retries; attempt++) {
        if (cancel_flag && *cancel_flag) {
            out_resp->cancelled = true;
            set_err(out_resp->error, sizeof(out_resp->error), "Request cancelled.");
            return -1;
        }

        if (!throttle_provider(provider_key, cancel_flag)) {
            out_resp->cancelled = true;
            set_err(out_resp->error, sizeof(out_resp->error), "Request cancelled.");
            return -1;
        }

        char current_url[1024];
        snprintf(current_url, sizeof(current_url), "%s", url);

        bool retryable = false;
        int retry_after_sec = 0;

        for (int hop = 0; hop <= 5; hop++) {
            if (st_validate_external_url(current_url, true, out_resp->error, sizeof(out_resp->error)) != 0) {
                return -1;
            }

            long long elapsed = mono_ms() - overall_start;
            long long rem_ms = budget_ms - elapsed;
            if (rem_ms < 1000) {
                out_resp->timed_out = true;
                set_err(out_resp->error, sizeof(out_resp->error), "Request timeout budget exhausted.");
                return -1;
            }
            int hop_timeout = (int)((rem_ms + 999) / 1000);
            if (hop_timeout > timeout_sec && timeout_sec > 0) hop_timeout = timeout_sec;

            int status = 0;
            char ct[128] = {0};
            char location[1024] = {0};
            int ra = 0;
            unsigned char *body = NULL;
            size_t body_len = 0;
            bool timed_out = false;
            bool cancelled = false;
            char hop_err[256] = {0};

            int rc = run_curl_single_hop(
                current_url, user_agent,
                (hop == 0 && extra_header && *extra_header)
                    ? extra_header
                    : ((provider_key && strcmp(provider_key, "download") == 0)
                           ? "Accept: application/pdf, application/xml, text/html;q=0.8, */*;q=0.5"
                           : NULL),
                max_bytes > 0 ? max_bytes : (5U * 1024U * 1024U),
                hop_timeout, cancel_flag,
                &status, ct, sizeof(ct), location, sizeof(location), &ra,
                &body, &body_len, &timed_out, &cancelled, hop_err, sizeof(hop_err)
            );

            if (cancelled) {
                free(body);
                out_resp->cancelled = true;
                set_err(out_resp->error, sizeof(out_resp->error), "Request cancelled.");
                return -1;
            }
            if (timed_out) {
                free(body);
                out_resp->timed_out = true;
                set_err(out_resp->error, sizeof(out_resp->error), hop_err[0] ? hop_err : "Request timed out.");
                return -1;
            }
            if (rc != 0) {
                free(body);
                set_err(out_resp->error, sizeof(out_resp->error), hop_err);
                retryable = (attempt < retries);
                break;
            }

            /* Follow validated HTTPS redirects hop-by-hop */
            if ((status == 301 || status == 302 || status == 303 || status == 307 || status == 308) &&
                location[0] != '\0') {
                free(body);
                if (hop == 5) {
                    set_err(out_resp->error, sizeof(out_resp->error), "Too many HTTP redirects.");
                    return -1;
                }
                char next_url[1024];
                resolve_redirect_url(current_url, location, next_url, sizeof(next_url));
                snprintf(current_url, sizeof(current_url), "%s", next_url);
                continue;
            }

            if (status == 429 || status == 503 || status == 502) {
                free(body);
                out_resp->status_code = status;
                if (status == 429) out_resp->rate_limited = true;
                retry_after_sec = ra;
                retryable = (attempt < retries);
                snprintf(out_resp->error, sizeof(out_resp->error),
                         status == 429 ? "Provider rate limit exceeded (HTTP 429)."
                                       : "Provider temporarily unavailable (HTTP %d).",
                         status);
                break;
            }

            out_resp->status_code = status;
            snprintf(out_resp->content_type, sizeof(out_resp->content_type), "%s", ct);
            snprintf(out_resp->final_url, sizeof(out_resp->final_url), "%s", current_url);
            out_resp->body = body;
            out_resp->body_len = body_len;

            if (status >= 200 && status < 300) {
                return 0;
            }
            snprintf(out_resp->error, sizeof(out_resp->error), "HTTP %d returned by external provider.", status);
            return -1;
        }

        if (!retryable) break;
        long backoff_ms = retry_after_sec > 0 ? (long)retry_after_sec * 1000L : (500L << attempt);
        if (backoff_ms > 5000L) backoff_ms = 5000L;
        if (!sleep_cancellable_ms(backoff_ms, cancel_flag)) {
            out_resp->cancelled = true;
            set_err(out_resp->error, sizeof(out_resp->error), "Request cancelled.");
            return -1;
        }
    }

    return -1;
}

void st_http_response_free(StHttpResponse *resp) {
    if (!resp) return;
    free(resp->body);
    memset(resp, 0, sizeof(*resp));
}

size_t st_dir_disk_usage_bytes(const char *dir_path) {
    if (!dir_path || !*dir_path) return 0;
    size_t total = 0;
#ifdef _WIN32
    char pattern[1024];
    snprintf(pattern, sizeof(pattern), "%s\\*", dir_path);
    WIN32_FIND_DATAA ffd;
    HANDLE hFind = FindFirstFileA(pattern, &ffd);
    if (hFind == INVALID_HANDLE_VALUE) return 0;
    do {
        if (ffd.cFileName[0] == '.') continue;
        if (!(ffd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
            ULARGE_INTEGER sz;
            sz.LowPart = ffd.nFileSizeLow;
            sz.HighPart = ffd.nFileSizeHigh;
            total += (size_t)sz.QuadPart;
        }
    } while (FindNextFileA(hFind, &ffd));
    FindClose(hFind);
#else
    DIR *d = opendir(dir_path);
    if (!d) return 0;
    struct dirent *ent;
    char full[1024];
    while ((ent = readdir(d)) != NULL) {
        if (ent->d_name[0] == '.') continue;
        snprintf(full, sizeof(full), "%s/%s", dir_path, ent->d_name);
        struct stat st;
        if (stat(full, &st) == 0 && S_ISREG(st.st_mode)) {
            total += (size_t)st.st_size;
        }
    }
    closedir(d);
#endif
    return total;
}
