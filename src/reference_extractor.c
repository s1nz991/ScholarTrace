#define _POSIX_C_SOURCE 200809L

#include "st_reference_extractor.h"
#include "st_analytics.h"
#include "st_platform.h"
#include "st_repository.h"
#include "st_tokenizer.h"
#include "st_types.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void st_extracted_refs_free(StExtractedRef *refs, size_t count) {
    if (!refs) return;
    for (size_t i = 0; i < count; i++) {
        free(refs[i].raw_text);
        free(refs[i].title);
        free(refs[i].authors);
        free(refs[i].first_author_surname);
        free(refs[i].doi);
        free(refs[i].arxiv_id);
        free(refs[i].url);
    }
    free(refs);
}

static char *trim_collapse_ws(const char *src, size_t len) {
    if (!src || len == 0) return st_strdup("");
    char *out = (char *)malloc(len + 1);
    if (!out) return NULL;
    size_t w = 0;
    bool prev_ws = true;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)src[i];
        /* Rejoin hyphenated line breaks inside PDF references */
        if (c == '-' && i + 1 < len && (src[i + 1] == '\n' || src[i + 1] == '\r')) {
            i++;
            while (i + 1 < len && (src[i + 1] == '\n' || src[i + 1] == '\r' || src[i + 1] == ' ' || src[i + 1] == '\t')) {
                i++;
            }
            continue;
        }
        if (isspace(c)) {
            if (!prev_ws) {
                out[w++] = ' ';
                prev_ws = true;
            }
        } else {
            out[w++] = (char)c;
            prev_ws = false;
        }
    }
    while (w > 0 && out[w - 1] == ' ') w--;
    out[w] = '\0';
    return out;
}

static bool match_bracket_ref_start(const char *line, size_t len, int *out_num, size_t *out_after) {
    size_t i = 0;
    while (i < len && (line[i] == ' ' || line[i] == '\t')) i++;
    if (i >= len || line[i] != '[') return false;
    i++;
    size_t dstart = i;
    while (i < len && isdigit((unsigned char)line[i])) i++;
    size_t dlen = i - dstart;
    if (dlen == 0 || dlen > 3 || i >= len || line[i] != ']') return false;
    int num = atoi(line + dstart);
    if (num <= 0 || num > 500) return false;
    i++;
    while (i < len && (line[i] == ' ' || line[i] == '\t')) i++;
    if (out_num) *out_num = num;
    if (out_after) *out_after = i;
    return true;
}

static bool match_numbered_ref_start(const char *line, size_t len, int *out_num, size_t *out_after) {
    size_t i = 0;
    while (i < len && (line[i] == ' ' || line[i] == '\t')) i++;
    size_t dstart = i;
    while (i < len && isdigit((unsigned char)line[i])) i++;
    size_t dlen = i - dstart;
    if (dlen == 0 || dlen > 3 || i >= len || line[i] != '.') return false;
    int num = atoi(line + dstart);
    if (num <= 0 || num > 500) return false;
    i++;
    if (i >= len || (line[i] != ' ' && line[i] != '\t')) return false;
    while (i < len && (line[i] == ' ' || line[i] == '\t')) i++;
    if (out_num) *out_num = num;
    if (out_after) *out_after = i;
    return true;
}

static bool is_pdf_page_header_noise(const char *line, size_t len) {
    /* Skip isolated page numbers or running headers inside PDFs */
    size_t i = 0;
    while (i < len && isspace((unsigned char)line[i])) i++;
    size_t e = len;
    while (e > i && isspace((unsigned char)line[e - 1])) e--;
    if (e <= i) return true;
    bool all_digits = true;
    for (size_t k = i; k < e; k++) {
        if (!isdigit((unsigned char)line[k])) { all_digits = false; break; }
    }
    return all_digits && (e - i) <= 4;
}

static void extract_doi_from_ref(const char *s, char *out_doi, size_t out_sz) {
    out_doi[0] = '\0';
    if (!s) return;
    /* Search for "10." followed by 4+ digits and '/' */
    for (const char *p = s; *p; p++) {
        if (p[0] == '1' && p[1] == '0' && p[2] == '.' && isdigit((unsigned char)p[3])) {
            /* Ensure boundary before "10." */
            if (p > s && isalnum((unsigned char)p[-1])) continue;
            const char *q = p + 3;
            int dcnt = 0;
            while (*q && isdigit((unsigned char)*q)) { q++; dcnt++; }
            if (dcnt >= 4 && *q == '/' && q[1] && !isspace((unsigned char)q[1])) {
                const char *end = q + 1;
                while (*end && !isspace((unsigned char)*end) && *end != '"' && *end != '\'' &&
                       *end != ')' && *end != ']' && *end != '>') {
                    end++;
                }
                while (end > q + 1 && (end[-1] == '.' || end[-1] == ',' || end[-1] == ';' || end[-1] == ':')) {
                    end--;
                }
                size_t len = (size_t)(end - p);
                if (len >= 8 && len < out_sz) {
                    char tmp[256];
                    if (len >= sizeof(tmp)) len = sizeof(tmp) - 1;
                    memcpy(tmp, p, len);
                    tmp[len] = '\0';
                    st_normalize_doi(tmp, out_doi, out_sz);
                    return;
                }
            }
        }
    }
}

static void extract_arxiv_from_ref(const char *s, char *out_aid, size_t out_sz) {
    out_aid[0] = '\0';
    if (!s) return;
    for (const char *p = s; *p; p++) {
        if (strncasecmp(p, "arxiv:", 6) == 0 || strncasecmp(p, "arxiv.org/abs/", 14) == 0 ||
            strncasecmp(p, "arxiv.org/pdf/", 14) == 0) {
            const char *q = strchr(p, ':');
            if (strncasecmp(p, "arxiv.org/", 10) == 0) q = p + 13;
            if (!q) continue;
            q++;
            while (*q == ' ') q++;
            char tmp[64];
            size_t w = 0;
            while (*q && !isspace((unsigned char)*q) && *q != ',' && *q != ';' && *q != ')' && *q != ']' && w + 1 < sizeof(tmp)) {
                tmp[w++] = *q++;
            }
            while (w > 0 && tmp[w - 1] == '.') w--;
            tmp[w] = '\0';
            if (w > 4 && strcmp(tmp + w - 4, ".pdf") == 0) tmp[w - 4] = '\0';
            char err[64];
            if (st_validate_arxiv_input(tmp, out_aid, out_sz, err, sizeof(err)) == 0) {
                return;
            }
            out_aid[0] = '\0';
        }
    }
}

static void extract_url_from_ref(const char *s, char *out_url, size_t out_sz) {
    out_url[0] = '\0';
    if (!s) return;
    const char *p = strstr(s, "https://");
    if (!p) p = strstr(s, "http://");
    if (!p) return;
    size_t w = 0;
    while (p[w] && !isspace((unsigned char)p[w]) && p[w] != ')' && p[w] != ']' && p[w] != '>' && w + 1 < out_sz) {
        out_url[w] = p[w];
        w++;
    }
    while (w > 0 && (out_url[w - 1] == '.' || out_url[w - 1] == ',' || out_url[w - 1] == ';')) w--;
    out_url[w] = '\0';
}

static bool extract_year_from_ref(const char *s, int *out_year) {
    if (!s || !out_year) return false;
    int best = 0;
    size_t len = strlen(s);
    for (size_t i = 0; i + 4 <= len; i++) {
        if (isdigit((unsigned char)s[i]) && isdigit((unsigned char)s[i + 1]) &&
            isdigit((unsigned char)s[i + 2]) && isdigit((unsigned char)s[i + 3])) {
            bool left_ok = (i == 0 || !isdigit((unsigned char)s[i - 1]));
            bool right_ok = (i + 4 == len || !isdigit((unsigned char)s[i + 4]));
            if (!left_ok || !right_ok) continue;
            /* Skip years inside DOIs or page ranges like 2001-2015 or accessed dates */
            if (i > 0 && (s[i - 1] == '/' || s[i - 1] == '-' || s[i - 1] == ':')) continue;
            if (i >= 10 && strncasecmp(s + i - 10, "accessed", 8) == 0) continue;
            int y = (s[i] - '0') * 1000 + (s[i + 1] - '0') * 100 + (s[i + 2] - '0') * 10 + (s[i + 3] - '0');
            if (y >= 1940 && y <= 2030) {
                /* Prefer the first realistic year in parentheses or the last publication year before doi/accessed */
                if (i > 0 && s[i - 1] == '(' && i + 4 < len && s[i + 4] == ')') {
                    *out_year = y;
                    return true;
                }
                best = y;
            }
        }
    }
    if (best > 0) {
        *out_year = best;
        return true;
    }
    return false;
}

static void extract_first_author_surname(const char *authors_seg, char *out_surname, size_t out_sz) {
    out_surname[0] = '\0';
    if (!authors_seg || !*authors_seg) return;

    /* Find the end of the first author: stop at ",", " and ", " & ", " et al" */
    const char *end = authors_seg + strlen(authors_seg);
    const char *p_and = strstr(authors_seg, " and ");
    const char *p_amp = strstr(authors_seg, " & ");
    const char *p_etal = strstr(authors_seg, " et al");
    const char *p_comma = strchr(authors_seg, ',');
    if (p_and && p_and < end) end = p_and;
    if (p_amp && p_amp < end) end = p_amp;
    if (p_etal && p_etal < end) end = p_etal;
    if (p_comma && p_comma < end) end = p_comma;

    /* If format is "A. Vergara" or "J. H. Holland", the surname is the LAST alpha token before end */
    const char *best_start = NULL;
    size_t best_len = 0;
    const char *cur = authors_seg;
    while (cur < end) {
        while (cur < end && !isalpha((unsigned char)*cur)) cur++;
        if (cur >= end) break;
        const char *ws = cur;
        while (cur < end && (isalpha((unsigned char)*cur) || *cur == '-' || (unsigned char)*cur >= 0x80)) cur++;
        size_t wl = (size_t)(cur - ws);
        if (wl >= 2) {
            best_start = ws;
            best_len = wl;
        }
    }
    if (best_start && best_len >= 2) {
        if (best_len >= out_sz) best_len = out_sz - 1;
        memcpy(out_surname, best_start, best_len);
        out_surname[best_len] = '\0';
    }
}

static void parse_single_ref(int ref_num, const char *raw_entry, StExtractedRef *out) {
    memset(out, 0, sizeof(*out));
    out->ref_number = ref_num;
    out->raw_text = st_strdup(raw_entry);

    char doi[256] = {0};
    extract_doi_from_ref(raw_entry, doi, sizeof(doi));
    if (doi[0]) out->doi = st_strdup(doi);

    char aid[64] = {0};
    extract_arxiv_from_ref(raw_entry, aid, sizeof(aid));
    if (aid[0]) out->arxiv_id = st_strdup(aid);

    char url[512] = {0};
    extract_url_from_ref(raw_entry, url, sizeof(url));
    if (url[0]) out->url = st_strdup(url);

    int yr = 0;
    if (extract_year_from_ref(raw_entry, &yr)) {
        out->has_year = 1;
        out->year = yr;
    }

    /* 1. Try IEEE / quoted title: “Title,” or "Title," */
    const char *q_open = NULL;
    size_t q_open_len = 0;
    const char *q_close = NULL;

    /* UTF-8 left double quotation mark U+201C = E2 80 9C, right U+201D = E2 80 9D */
    const char *curly = strstr(raw_entry, "\xE2\x80\x9C");
    if (curly) {
        const char *cend = strstr(curly + 3, "\xE2\x80\x9D");
        if (cend && (size_t)(cend - (curly + 3)) >= 4) {
            q_open = curly;
            q_open_len = 3;
            q_close = cend;
        }
    }
    if (!q_open) {
        const char *dq = strchr(raw_entry, '"');
        if (dq) {
            const char *dend = strchr(dq + 1, '"');
            if (dend && (size_t)(dend - (dq + 1)) >= 4) {
                q_open = dq;
                q_open_len = 1;
                q_close = dend;
            }
        }
    }

    if (q_open && q_close) {
        size_t alen = (size_t)(q_open - raw_entry);
        while (alen > 0 && (raw_entry[alen - 1] == ' ' || raw_entry[alen - 1] == ',' || raw_entry[alen - 1] == '.')) {
            alen--;
        }
        if (alen > 0) out->authors = st_strndup(raw_entry, alen);

        const char *ts = q_open + q_open_len;
        size_t tlen = (size_t)(q_close - ts);
        while (tlen > 0 && (ts[tlen - 1] == ',' || ts[tlen - 1] == '.' || ts[tlen - 1] == ' ')) tlen--;
        while (tlen > 0 && ts[0] == ' ') { ts++; tlen--; }
        if (tlen > 0) out->title = st_strndup(ts, tlen);
    } else {
        /* Unquoted citation (book or APA/Springer):
         * Try "(YYYY). Title." first, otherwise "Authors, Title. Publisher, YYYY." */
        const char *yr_close = NULL;
        const char *lp = strchr(raw_entry, '(');
        if (lp && isdigit((unsigned char)lp[1]) && isdigit((unsigned char)lp[2]) &&
            isdigit((unsigned char)lp[3]) && isdigit((unsigned char)lp[4]) && lp[5] == ')') {
            yr_close = lp + 6;
            size_t alen = (size_t)(lp - raw_entry);
            while (alen > 0 && (raw_entry[alen - 1] == ' ' || raw_entry[alen - 1] == ',')) alen--;
            if (alen > 0) out->authors = st_strndup(raw_entry, alen);
            while (*yr_close == '.' || *yr_close == ',' || *yr_close == ' ') yr_close++;
            const char *dot = strchr(yr_close, '.');
            size_t tlen = dot ? (size_t)(dot - yr_close) : strlen(yr_close);
            if (tlen > 220) tlen = 220;
            if (tlen >= 4) out->title = st_strndup(yr_close, tlen);
        } else {
            /* IEEE book format: "J. H. Holland, Adaptation in Natural and Artificial Systems. Ann Arbor..." */
            const char *comma = strchr(raw_entry, ',');
            if (comma && (size_t)(comma - raw_entry) < 90) {
                /* Skip additional co-authors if comma is followed by initials like " D. E. " */
                const char *title_start = comma + 1;
                while (*title_start == ' ') title_start++;
                out->authors = st_strndup(raw_entry, (size_t)(comma - raw_entry));
                const char *dot = strchr(title_start, '.');
                size_t tlen = dot ? (size_t)(dot - title_start) : strlen(title_start);
                if (tlen > 220) tlen = 220;
                if (tlen >= 4) out->title = st_strndup(title_start, tlen);
            } else {
                size_t tlen = strlen(raw_entry);
                if (tlen > 160) tlen = 160;
                out->title = st_strndup(raw_entry, tlen);
            }
        }
    }

    if (out->authors) {
        char sname[96] = {0};
        extract_first_author_surname(out->authors, sname, sizeof(sname));
        if (sname[0]) out->first_author_surname = st_strdup(sname);
    }
}

int st_extract_references(
    const char *full_text,
    size_t text_len,
    StExtractedRef **out_refs,
    size_t *out_count
) {
    if (!out_refs || !out_count) return -1;
    *out_refs = NULL;
    *out_count = 0;
    if (!full_text || text_len == 0) return 0;

    size_t bib_start = 0, bib_end = 0;
    if (!st_detect_bibliography_span(full_text, text_len, &bib_start, &bib_end)) {
        return 0;
    }

    /* Advance past the "References" heading line */
    size_t cur = bib_start;
    while (cur < bib_end && full_text[cur] != '\n') cur++;
    if (cur < bib_end) cur++;

    /* Pass 1: Check whether bibliography uses IEEE [1] markers or numeric 1. markers */
    size_t bracket_hits = 0, numbered_hits = 0;
    {
        size_t p = cur;
        while (p < bib_end) {
            size_t le = p;
            while (le < bib_end && full_text[le] != '\n') le++;
            if (match_bracket_ref_start(full_text + p, le - p, NULL, NULL)) bracket_hits++;
            else if (match_numbered_ref_start(full_text + p, le - p, NULL, NULL)) numbered_hits++;
            p = (le < bib_end) ? (le + 1) : bib_end;
        }
    }

    bool use_bracket = (bracket_hits >= 2 || (bracket_hits >= 1 && numbered_hits == 0));
    bool use_numbered = (!use_bracket && numbered_hits >= 2);

    size_t cap = 32, cnt = 0;
    StExtractedRef *refs = (StExtractedRef *)calloc(cap, sizeof(StExtractedRef));
    if (!refs) return -1;

    char *acc = NULL;
    size_t acc_len = 0, acc_cap = 0;
    int cur_num = 0;
    bool have_entry = false;

    #define FLUSH_ENTRY() do { \
        if (have_entry && acc && acc_len > 0) { \
            char *clean = trim_collapse_ws(acc, acc_len); \
            if (clean && strlen(clean) >= 12) { \
                if (cnt == cap) { \
                    cap *= 2; \
                    StExtractedRef *g = (StExtractedRef *)realloc(refs, cap * sizeof(StExtractedRef)); \
                    if (g) refs = g; \
                } \
                if (cnt < cap) { \
                    parse_single_ref(cur_num > 0 ? cur_num : (int)(cnt + 1), clean, &refs[cnt]); \
                    cnt++; \
                } \
            } \
            free(clean); \
        } \
        acc_len = 0; \
        have_entry = false; \
    } while (0)

    #define APPEND_ACC(ptr, slen) do { \
        if ((slen) > 0) { \
            if (acc_len + (slen) + 2 >= acc_cap) { \
                size_t ncap = acc_cap == 0 ? 512 : acc_cap * 2; \
                while (ncap <= acc_len + (slen) + 2) ncap *= 2; \
                char *g = (char *)realloc(acc, ncap); \
                if (g) { acc = g; acc_cap = ncap; } \
            } \
            if (acc && acc_len + (slen) + 2 < acc_cap) { \
                if (acc_len > 0) acc[acc_len++] = '\n'; \
                memcpy(acc + acc_len, (ptr), (slen)); \
                acc_len += (slen); \
                acc[acc_len] = '\0'; \
            } \
        } \
    } while (0)

    size_t p = cur;
    while (p < bib_end) {
        size_t le = p;
        while (le < bib_end && full_text[le] != '\n') le++;
        const char *line = full_text + p;
        size_t llen = le - p;
        if (llen > 0 && line[llen - 1] == '\r') llen--;

        int num = 0;
        size_t after = 0;
        bool is_new = false;
        if (use_bracket) {
            is_new = match_bracket_ref_start(line, llen, &num, &after);
        } else if (use_numbered) {
            is_new = match_numbered_ref_start(line, llen, &num, &after);
        } else {
            /* Unnumbered author-year: split on blank lines or lines starting a new entry with year */
            bool is_blank = true;
            for (size_t k = 0; k < llen; k++) {
                if (!isspace((unsigned char)line[k])) { is_blank = false; break; }
            }
            if (is_blank) {
                FLUSH_ENTRY();
                p = (le < bib_end) ? (le + 1) : bib_end;
                continue;
            }
            if (!have_entry) {
                is_new = true;
                num = (int)(cnt + 1);
                after = 0;
            }
        }

        if (is_new) {
            FLUSH_ENTRY();
            cur_num = num;
            have_entry = true;
            APPEND_ACC(line + after, llen - after);
        } else if (have_entry && !is_pdf_page_header_noise(line, llen)) {
            /* Skip lines that look like running headers in all caps with "/" or page breaks */
            if (!(llen < 40 && strstr(line, " / ") != NULL)) {
                APPEND_ACC(line, llen);
            }
        }

        p = (le < bib_end) ? (le + 1) : bib_end;
    }
    FLUSH_ENTRY();

    #undef FLUSH_ENTRY
    #undef APPEND_ACC

    free(acc);
    if (cnt == 0) {
        free(refs);
        refs = NULL;
    }
    *out_refs = refs;
    *out_count = cnt;
    return 0;
}

/* ============================================================================
 * Reference-to-Candidate Title / Author / Year Verification
 * ============================================================================ */

static size_t extract_norm_words(const char *s, char words[][48], size_t max_words) {
    if (!s) return 0;
    size_t n = 0;
    const unsigned char *p = (const unsigned char *)s;
    while (*p && n < max_words) {
        while (*p && !isalnum(*p)) p++;
        if (!*p) break;
        size_t w = 0;
        char buf[48];
        while (*p && isalnum(*p)) {
            if (w + 1 < sizeof(buf)) buf[w++] = (char)tolower(*p);
            p++;
        }
        buf[w] = '\0';
        if (w < 3 || st_is_stop_word(buf)) continue;
        /* Deduplicate */
        bool dup = false;
        for (size_t i = 0; i < n; i++) {
            if (strcmp(words[i], buf) == 0) { dup = true; break; }
        }
        if (!dup) {
            memcpy(words[n++], buf, w + 1);
        }
    }
    return n;
}

static bool str_contains_icase_local(const char *hay, const char *needle) {
    if (!hay || !needle || !*needle) return false;
    size_t nl = strlen(needle);
    for (const char *p = hay; *p; p++) {
        size_t i = 0;
        while (i < nl && p[i] && tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) i++;
        if (i == nl) return true;
    }
    return false;
}

double st_reference_match_confidence(
    const StExtractedRef *ref,
    const char *cand_title,
    const char *cand_authors,
    int cand_has_year,
    int cand_year
) {
    if (!ref || !cand_title || !*cand_title) return 0.0;
    const char *rt = (ref->title && ref->title[0]) ? ref->title : ref->raw_text;
    if (!rt || !*rt) return 0.0;

    char rw[48][48], cw[48][48];
    size_t rn = extract_norm_words(rt, rw, 48);
    size_t cn = extract_norm_words(cand_title, cw, 48);
    if (rn == 0 || cn == 0) return 0.0;

    size_t hits = 0;
    for (size_t i = 0; i < rn; i++) {
        for (size_t j = 0; j < cn; j++) {
            if (strcmp(rw[i], cw[j]) == 0) {
                hits++;
                break;
            }
        }
    }

    double recall = (double)hits / (double)rn;
    double prec = (double)hits / (double)cn;
    double f1 = (recall + prec > 0.0) ? (2.0 * recall * prec) / (recall + prec) : 0.0;

    /* Strong title match required */
    double score = f1;

    /* Author surname boost / penalty */
    if (ref->first_author_surname && ref->first_author_surname[0] && cand_authors && cand_authors[0]) {
        if (str_contains_icase_local(cand_authors, ref->first_author_surname)) {
            score += 0.14;
        } else if (f1 < 0.85) {
            score -= 0.18;
        }
    }

    /* Year proximity check (allow +/- 2 years for preprint vs journal) */
    if (ref->has_year && cand_has_year && ref->year > 0 && cand_year > 0) {
        int diff = ref->year - cand_year;
        if (diff < 0) diff = -diff;
        if (diff <= 1) score += 0.08;
        else if (diff <= 2) score += 0.03;
        else if (diff >= 5 && f1 < 0.90) score -= 0.25;
    }

    if (score < 0.0) score = 0.0;
    if (score > 1.0) score = 1.0;
    return score;
}

/* ============================================================================
 * In-Text Citation Attribution Detector
 * ============================================================================ */

static bool bracket_contains_number(const char *s, size_t len, int target_num) {
    if (target_num <= 0) return false;
    size_t i = 0;
    while (i < len) {
        if (s[i] == '[') {
            size_t j = i + 1;
            while (j < len && s[j] != ']' && (j - i) < 40) j++;
            if (j < len && s[j] == ']') {
                /* Parse numbers and ranges inside [...] like [8], [3, 7, 8], [6-10], [6–10] */
                size_t k = i + 1;
                int prev_num = -1;
                bool in_range = false;
                while (k < j) {
                    if (isdigit((unsigned char)s[k])) {
                        int val = 0;
                        while (k < j && isdigit((unsigned char)s[k])) {
                            val = val * 10 + (s[k] - '0');
                            k++;
                        }
                        if (val == target_num) return true;
                        if (in_range && prev_num > 0 && target_num >= prev_num && target_num <= val) {
                            return true;
                        }
                        prev_num = val;
                        in_range = false;
                    } else if (s[k] == '-' ||
                               (k + 2 < j && (unsigned char)s[k] == 0xE2 && (unsigned char)s[k + 1] == 0x80 &&
                                ((unsigned char)s[k + 2] == 0x93 || (unsigned char)s[k + 2] == 0x94))) {
                        in_range = true;
                        k += (s[k] == '-') ? 1 : 3;
                    } else {
                        if (s[k] == ',') prev_num = -1;
                        k++;
                    }
                }
            }
            i = j + 1;
        } else {
            i++;
        }
    }
    return false;
}

bool st_detect_passage_citation(
    const char *full_text,
    size_t text_len,
    size_t char_start,
    size_t char_end,
    int matched_ref_number,
    const char *source_first_author_surname,
    int source_year,
    char *out_marker,
    size_t marker_sz
) {
    if (out_marker && marker_sz > 0) out_marker[0] = '\0';
    if (!full_text || text_len == 0 || char_start >= text_len) return false;
    if (char_end > text_len) char_end = text_len;

    /* Expand to sentence/clause neighborhood: 100 chars before, 140 chars after */
    size_t win_s = (char_start > 100) ? (char_start - 100) : 0;
    size_t win_e = (char_end + 140 < text_len) ? (char_end + 140) : text_len;
    const char *win = full_text + win_s;
    size_t win_len = win_e - win_s;

    /* 1. Direct numeric bracket match [N] or range [M-K] containing matched_ref_number */
    if (matched_ref_number > 0 && bracket_contains_number(win, win_len, matched_ref_number)) {
        if (out_marker && marker_sz > 0) {
            snprintf(out_marker, marker_sz, "[%d]", matched_ref_number);
        }
        return true;
    }

    /* 2. Author surname + year or Author et al. in neighborhood */
    if (source_first_author_surname && strlen(source_first_author_surname) >= 3) {
        char *wcopy = st_strndup(win, win_len);
        if (wcopy) {
            bool has_author = str_contains_icase_local(wcopy, source_first_author_surname);
            if (has_author) {
                char yr_str[16] = {0};
                if (source_year >= 1900 && source_year <= 2030) {
                    snprintf(yr_str, sizeof(yr_str), "%d", source_year);
                }
                if ((yr_str[0] && strstr(wcopy, yr_str) != NULL) ||
                    str_contains_icase_local(wcopy, "et al") ||
                    strchr(wcopy, '[') != NULL) {
                    if (out_marker && marker_sz > 0) {
                        if (yr_str[0]) snprintf(out_marker, marker_sz, "%s (%s)", source_first_author_surname, yr_str);
                        else snprintf(out_marker, marker_sz, "%s et al.", source_first_author_surname);
                    }
                    free(wcopy);
                    return true;
                }
            }
            free(wcopy);
        }
    }

    return false;
}
