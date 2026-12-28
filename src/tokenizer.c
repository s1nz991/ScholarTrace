#include "st_tokenizer.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

char *st_strdup(const char *s) {
    if (!s) return NULL;
    size_t len = strlen(s);
    char *copy = (char *)malloc(len + 1);
    if (!copy) return NULL;
    memcpy(copy, s, len + 1);
    return copy;
}

char *st_strndup(const char *s, size_t n) {
    if (!s) return NULL;
    char *copy = (char *)malloc(n + 1);
    if (!copy) return NULL;
    memcpy(copy, s, n);
    copy[n] = '\0';
    return copy;
}

typedef struct {
    size_t start;
    size_t end;
} StCharSpan;

/* Match UTF-8 ligatures (U+FB00..U+FB06) and write ASCII expansion. Returns bytes consumed or 0. */
static size_t match_utf8_ligature(const unsigned char *p, size_t rem, const char **out_ascii) {
    if (rem >= 3 && p[0] == 0xEF && p[1] == 0xAC) {
        switch (p[2]) {
            case 0x80: *out_ascii = "ff";  return 3; /* ﬀ */
            case 0x81: *out_ascii = "fi";  return 3; /* ﬁ */
            case 0x82: *out_ascii = "fl";  return 3; /* ﬂ */
            case 0x83: *out_ascii = "ffi"; return 3; /* ﬃ */
            case 0x84: *out_ascii = "ffl"; return 3; /* ﬄ */
            case 0x85: *out_ascii = "st";  return 3; /* ﬅ */
            case 0x86: *out_ascii = "st";  return 3; /* ﬆ */
            default: break;
        }
    }
    return 0;
}

/* Match UTF-8 Latin-1 Supplement / Latin Extended letters (2-byte UTF-8) as word chars. */
static size_t match_utf8_word_char(const unsigned char *p, size_t rem, char *out_buf, size_t *out_len) {
    const char *lig = NULL;
    size_t consumed = match_utf8_ligature(p, rem, &lig);
    if (consumed > 0) {
        size_t l = strlen(lig);
        memcpy(out_buf, lig, l);
        *out_len = l;
        return consumed;
    }
    if (rem >= 1 && isalnum((unsigned char)p[0])) {
        out_buf[0] = (char)tolower((unsigned char)p[0]);
        *out_len = 1;
        return 1;
    }
    /* Soft hyphen U+00AD (C2 AD): skip inside words */
    if (rem >= 2 && p[0] == 0xC2 && p[1] == 0xAD) {
        *out_len = 0;
        return 2;
    }
    return 0;
}

static size_t match_apostrophe(const unsigned char *p, size_t rem) {
    if (rem >= 1 && p[0] == '\'') return 1;
    /* Right single quotation mark U+2019 (E2 80 99) */
    if (rem >= 3 && p[0] == 0xE2 && p[1] == 0x80 && p[2] == 0x99) return 3;
    return 0;
}

/* Match hyphenated line break: '-' [spaces/tabs] '\n' [spaces/tabs] followed by a word char. */
static size_t match_line_break_hyphen(const unsigned char *p, size_t rem) {
    if (rem < 3 || p[0] != '-') return 0;
    size_t i = 1;
    while (i < rem && (p[i] == ' ' || p[i] == '\t')) i++;
    if (i < rem && p[i] == '\r') i++;
    if (i >= rem || p[i] != '\n') return 0;
    i++;
    while (i < rem && (p[i] == ' ' || p[i] == '\t')) i++;
    if (i >= rem) return 0;
    char tmp[8];
    size_t tmp_len = 0;
    if (match_utf8_word_char(p + i, rem - i, tmp, &tmp_len) > 0) {
        return i;
    }
    return 0;
}

static int find_page_for_offset(size_t offset, const StPageSpan *spans, size_t count) {
    if (!spans || count == 0) return 1;
    size_t lo = 0;
    size_t hi = count - 1;
    while (lo <= hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (offset < spans[mid].char_start) {
            if (mid == 0) break;
            hi = mid - 1;
        } else if (offset >= spans[mid].char_end) {
            lo = mid + 1;
        } else {
            return spans[mid].page_number;
        }
    }
    if (offset < spans[0].char_start) return spans[0].page_number;
    return spans[count - 1].page_number;
}

static bool is_roman_numeral_prefix(const char *s, size_t len) {
    if (len == 0 || len > 6) return false;
    for (size_t i = 0; i < len; i++) {
        char c = (char)toupper((unsigned char)s[i]);
        if (c != 'I' && c != 'V' && c != 'X' && c != 'L') return false;
    }
    return true;
}

static size_t skip_section_prefix(const char *line, size_t len) {
    size_t i = 0;
    while (i < len && (line[i] == ' ' || line[i] == '\t')) i++;
    size_t num_start = i;
    while (i < len && isdigit((unsigned char)line[i])) i++;
    if (i == num_start) {
        while (i < len && strchr("IVXLCDMivxlcdm", line[i]) && line[i] != '\0') i++;
    }
    if (i > num_start && i < len && line[i] == '.') i++;
    if (i > num_start && i < len && (line[i] == ' ' || line[i] == '\t')) {
        while (i < len && (line[i] == ' ' || line[i] == '\t')) i++;
        return i;
    }
    /* Also allow Roman numerals like "VI. REFERENCES" or "VII REFERENCES" */
    i = num_start;
    while (i < len && isalpha((unsigned char)line[i])) i++;
    size_t rlen = i - num_start;
    if (rlen > 0 && is_roman_numeral_prefix(line + num_start, rlen)) {
        if (i < len && line[i] == '.') i++;
        if (i < len && (line[i] == ' ' || line[i] == '\t')) {
            while (i < len && (line[i] == ' ' || line[i] == '\t')) i++;
            return i;
        }
    }
    return num_start;
}

static bool is_bib_heading_line(const char *line, size_t len) {
    size_t i = skip_section_prefix(line, len);
    size_t end = len;
    while (end > i && (line[end - 1] == ' ' || line[end - 1] == '\t' ||
                       line[end - 1] == ':' || line[end - 1] == '\r')) {
        end--;
    }

    size_t word_len = end - i;
    if (word_len < 10 || word_len > 28) return false;

    char lower[36];
    size_t out = 0;
    bool prev_space = false;
    for (size_t k = i; k < end && out < sizeof(lower) - 1; k++) {
        unsigned char c = (unsigned char)line[k];
        if (c == ' ' || c == '\t') {
            if (!prev_space) {
                lower[out++] = ' ';
                prev_space = true;
            }
        } else {
            lower[out++] = (char)tolower(c);
            prev_space = false;
        }
    }
    lower[out] = '\0';

    return strcmp(lower, "references") == 0 ||
           strcmp(lower, "bibliography") == 0 ||
           strcmp(lower, "works cited") == 0 ||
           strcmp(lower, "literature cited") == 0 ||
           strcmp(lower, "references and notes") == 0;
}

static bool is_appendix_heading_line(const char *line, size_t len) {
    size_t i = skip_section_prefix(line, len);
    size_t end = len;
    while (end > i && (line[end - 1] == ' ' || line[end - 1] == '\t' ||
                       line[end - 1] == ':' || line[end - 1] == '\r')) {
        end--;
    }
    size_t word_len = end - i;
    if (word_len < 5 || word_len > 64) return false;

    char lower[72];
    size_t out = 0;
    bool prev_space = false;
    for (size_t k = i; k < end && out < sizeof(lower) - 1; k++) {
        unsigned char c = (unsigned char)line[k];
        if (c == ' ' || c == '\t') {
            if (!prev_space) {
                lower[out++] = ' ';
                prev_space = true;
            }
        } else {
            lower[out++] = (char)tolower(c);
            prev_space = false;
        }
    }
    lower[out] = '\0';

    return strcmp(lower, "appendix") == 0 ||
           strncmp(lower, "appendix ", 9) == 0 ||
           strncmp(lower, "appendix:", 9) == 0 ||
           strcmp(lower, "appendices") == 0 ||
           strcmp(lower, "supplementary material") == 0 ||
           strcmp(lower, "supplementary materials") == 0 ||
           strcmp(lower, "supplementary information") == 0 ||
           strncmp(lower, "annex ", 6) == 0 ||
           strcmp(lower, "annex") == 0;
}

bool st_detect_bibliography_span(const char *text, size_t len, size_t *out_start, size_t *out_end) {
    if (out_start) *out_start = 0;
    if (out_end) *out_end = 0;
    if (!text || len == 0) return false;
    size_t min_pos = (len * 10) / 100;
    if (min_pos < 40 && len > 80) min_pos = 40;
    bool found = false;
    size_t best_start = 0;

    size_t line_start = 0;
    while (line_start < len) {
        size_t line_end = line_start;
        while (line_end < len && text[line_end] != '\n') line_end++;
        if (line_start >= min_pos && is_bib_heading_line(text + line_start, line_end - line_start)) {
            found = true;
            best_start = line_start;
        }
        line_start = (line_end < len) ? (line_end + 1) : len;
    }
    if (!found) return false;

    /* Preserve any Appendix / Supplementary section appearing AFTER the bibliography */
    size_t bib_end = len;
    line_start = best_start;
    /* Advance past the bibliography heading line */
    while (line_start < len && text[line_start] != '\n') line_start++;
    if (line_start < len) line_start++;

    while (line_start < len) {
        size_t line_end = line_start;
        while (line_end < len && text[line_end] != '\n') line_end++;
        if (is_appendix_heading_line(text + line_start, line_end - line_start)) {
            bib_end = line_start;
            break;
        }
        line_start = (line_end < len) ? (line_end + 1) : len;
    }

    if (out_start) *out_start = best_start;
    if (out_end) *out_end = bib_end;
    return true;
}

static size_t match_open_quote(const unsigned char *p, size_t rem) {
    if (rem >= 1 && p[0] == '"') return 1;
    /* Left double quote U+201C (E2 80 9C) */
    if (rem >= 3 && p[0] == 0xE2 && p[1] == 0x80 && p[2] == 0x9C) return 3;
    return 0;
}

static size_t match_close_quote(const unsigned char *p, size_t rem) {
    if (rem >= 1 && p[0] == '"') return 1;
    /* Right double quote U+201D (E2 80 9D) */
    if (rem >= 3 && p[0] == 0xE2 && p[1] == 0x80 && p[2] == 0x9D) return 3;
    return 0;
}

static int detect_quote_spans(const char *text, size_t len, StCharSpan **out_spans, size_t *out_count) {
    *out_spans = NULL;
    *out_count = 0;
    size_t cap = 0;
    size_t count = 0;
    StCharSpan *spans = NULL;

    const unsigned char *u = (const unsigned char *)text;
    size_t i = 0;
    while (i < len) {
        size_t qlen = match_open_quote(u + i, len - i);
        if (qlen > 0) {
            size_t start = i;
            size_t j = i + qlen;
            size_t limit = (start + 1200 < len) ? (start + 1200) : len;
            bool closed = false;
            while (j < limit) {
                size_t clen = match_close_quote(u + j, len - j);
                if (clen > 0) {
                    if (j - (start + qlen) >= 5) {
                        if (count == cap) {
                            size_t next_cap = cap == 0 ? 16 : cap * 2;
                            StCharSpan *grown = (StCharSpan *)realloc(spans, next_cap * sizeof(StCharSpan));
                            if (!grown) {
                                free(spans);
                                return -1;
                            }
                            spans = grown;
                            cap = next_cap;
                        }
                        spans[count].start = start;
                        spans[count].end = j + clen;
                        count++;
                    }
                    i = j + clen;
                    closed = true;
                    break;
                }
                j++;
            }
            if (!closed) {
                i += qlen;
            }
        } else {
            i++;
        }
    }

    *out_spans = spans;
    *out_count = count;
    return 0;
}

static bool offset_in_spans(size_t offset, const StCharSpan *spans, size_t count) {
    if (!spans || count == 0) return false;
    size_t lo = 0;
    size_t hi = count - 1;
    while (lo <= hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (offset < spans[mid].start) {
            if (mid == 0) break;
            hi = mid - 1;
        } else if (offset >= spans[mid].end) {
            lo = mid + 1;
        } else {
            return true;
        }
    }
    return false;
}

int st_tokenize_canonical(
    const char *full_text,
    size_t full_text_len,
    const StPageSpan *page_spans,
    size_t page_count,
    const char *doc_id,
    bool exclude_bibliography,
    bool exclude_quotes,
    StTokenizedDoc *out_doc
) {
    if (!out_doc || !full_text || !doc_id) return -1;
    memset(out_doc, 0, sizeof(*out_doc));

    out_doc->doc_id = st_strdup(doc_id);
    out_doc->full_text = st_strndup(full_text, full_text_len);
    out_doc->full_text_len = full_text_len;
    out_doc->exclude_bibliography = exclude_bibliography;
    out_doc->exclude_quotes = exclude_quotes;
    if (!out_doc->doc_id || !out_doc->full_text) {
        st_tokenized_doc_free(out_doc);
        return -1;
    }

    if (page_count > 0 && page_spans) {
        out_doc->page_spans = (StPageSpan *)malloc(page_count * sizeof(StPageSpan));
        if (!out_doc->page_spans) {
            st_tokenized_doc_free(out_doc);
            return -1;
        }
        memcpy(out_doc->page_spans, page_spans, page_count * sizeof(StPageSpan));
        out_doc->page_count = page_count;
    } else {
        out_doc->page_spans = (StPageSpan *)malloc(sizeof(StPageSpan));
        if (!out_doc->page_spans) {
            st_tokenized_doc_free(out_doc);
            return -1;
        }
        out_doc->page_spans[0].page_number = 1;
        out_doc->page_spans[0].char_start = 0;
        out_doc->page_spans[0].char_end = full_text_len;
        out_doc->page_count = 1;
    }

    size_t bib_start = 0, bib_end = 0;
    bool has_bib = exclude_bibliography && st_detect_bibliography_span(full_text, full_text_len, &bib_start, &bib_end);

    StCharSpan *quote_spans = NULL;
    size_t quote_count = 0;
    if (exclude_quotes) {
        if (detect_quote_spans(full_text, full_text_len, &quote_spans, &quote_count) != 0) {
            st_tokenized_doc_free(out_doc);
            return -1;
        }
    }

    size_t tok_cap = 256;
    StToken *tokens = (StToken *)malloc(tok_cap * sizeof(StToken));
    if (!tokens) {
        free(quote_spans);
        st_tokenized_doc_free(out_doc);
        return -1;
    }
    size_t tok_count = 0;

    size_t norm_cap = 128;
    char *norm_buf = (char *)malloc(norm_cap);
    if (!norm_buf) {
        free(tokens);
        free(quote_spans);
        st_tokenized_doc_free(out_doc);
        return -1;
    }

    const unsigned char *u = (const unsigned char *)full_text;
    size_t i = 0;
    while (i < full_text_len) {
        char piece[8];
        size_t piece_len = 0;
        size_t step = match_utf8_word_char(u + i, full_text_len - i, piece, &piece_len);
        if (step == 0 || (piece_len == 0 && step == 2)) {
            i += (step > 0) ? step : 1;
            continue;
        }

        size_t tok_start = i;
        size_t norm_len = 0;

        while (i < full_text_len) {
            size_t c_len = 0;
            size_t c_step = match_utf8_word_char(u + i, full_text_len - i, piece, &c_len);
            if (c_step > 0) {
                if (norm_len + c_len + 1 >= norm_cap) {
                    norm_cap *= 2;
                    char *grown = (char *)realloc(norm_buf, norm_cap);
                    if (!grown) {
                        free(norm_buf);
                        free(quote_spans);
                        out_doc->tokens = tokens;
                        out_doc->token_count = tok_count;
                        st_tokenized_doc_free(out_doc);
                        return -1;
                    }
                    norm_buf = grown;
                }
                if (c_len > 0) {
                    memcpy(norm_buf + norm_len, piece, c_len);
                    norm_len += c_len;
                }
                i += c_step;
                continue;
            }

            /* Line-break hyphenation ("algo-\nrithm") joins into a single token */
            size_t lb_step = match_line_break_hyphen(u + i, full_text_len - i);
            if (lb_step > 0) {
                i += lb_step;
                continue;
            }

            /* Internal apostrophe ("don't") stays within token; inline hyphens split tokens */
            size_t ap_step = match_apostrophe(u + i, full_text_len - i);
            if (ap_step > 0 && i + ap_step < full_text_len) {
                size_t next_len = 0;
                if (match_utf8_word_char(u + i + ap_step, full_text_len - (i + ap_step), piece, &next_len) > 0) {
                    i += ap_step;
                    continue;
                }
            }
            break;
        }

        size_t tok_end = i;
        if (norm_len == 0) continue;
        norm_buf[norm_len] = '\0';

        if (tok_count == tok_cap) {
            tok_cap *= 2;
            StToken *grown = (StToken *)realloc(tokens, tok_cap * sizeof(StToken));
            if (!grown) {
                free(norm_buf);
                free(quote_spans);
                out_doc->tokens = tokens;
                out_doc->token_count = tok_count;
                st_tokenized_doc_free(out_doc);
                return -1;
            }
            tokens = grown;
        }

        bool eligible = true;
        StExclusionReason reason = ST_EXCLUSION_NONE;
        if (has_bib && tok_start >= bib_start && tok_start < bib_end) {
            eligible = false;
            reason = ST_EXCLUSION_BIBLIOGRAPHY;
            out_doc->excluded_bib_count++;
        } else if (quote_count > 0 && offset_in_spans(tok_start, quote_spans, quote_count)) {
            eligible = false;
            reason = ST_EXCLUSION_QUOTE;
            out_doc->excluded_quote_count++;
        } else {
            out_doc->eligible_token_count++;
        }

        tokens[tok_count].normalized = st_strndup(norm_buf, norm_len);
        tokens[tok_count].original = st_strndup(full_text + tok_start, tok_end - tok_start);
        tokens[tok_count].index = tok_count;
        tokens[tok_count].char_start = tok_start;
        tokens[tok_count].char_end = tok_end;
        tokens[tok_count].page = find_page_for_offset(tok_start, out_doc->page_spans, out_doc->page_count);
        tokens[tok_count].eligible = eligible;
        tokens[tok_count].exclusion_reason = reason;
        if (!tokens[tok_count].normalized || !tokens[tok_count].original) {
            free(norm_buf);
            free(quote_spans);
            out_doc->tokens = tokens;
            out_doc->token_count = tok_count + 1;
            st_tokenized_doc_free(out_doc);
            return -1;
        }
        tok_count++;
    }

    free(norm_buf);
    free(quote_spans);
    out_doc->tokens = tokens;
    out_doc->token_count = tok_count;
    return 0;
}

int st_tokenize_pages(
    const StPageInput *pages,
    size_t page_count,
    const char *doc_id,
    bool exclude_bibliography,
    bool exclude_quotes,
    StTokenizedDoc *out_doc
) {
    if (!pages || page_count == 0 || !doc_id || !out_doc) return -1;

    /* Compute upper bound on canonical text size (pages joined by "\n\n") */
    size_t total_cap = page_count * 2 + 1;
    for (size_t p = 0; p < page_count; p++) {
        total_cap += pages[p].text_len;
    }

    char *full_text = (char *)malloc(total_cap);
    StPageSpan *spans = (StPageSpan *)malloc(page_count * sizeof(StPageSpan));
    if (!full_text || !spans) {
        free(full_text);
        free(spans);
        return -1;
    }

    size_t cursor = 0;
    for (size_t p = 0; p < page_count; p++) {
        size_t start = cursor;
        const char *src = pages[p].text ? pages[p].text : "";
        size_t slen = pages[p].text_len;
        for (size_t j = 0; j < slen; j++) {
            char c = src[j];
            if (c == '\0') continue;
            if (c == '\r') {
                if (j + 1 < slen && src[j + 1] == '\n') continue;
                full_text[cursor++] = '\n';
            } else {
                full_text[cursor++] = c;
            }
        }
        spans[p].page_number = pages[p].page_number;
        spans[p].char_start = start;
        spans[p].char_end = cursor;
        if (p + 1 < page_count) {
            full_text[cursor++] = '\n';
            full_text[cursor++] = '\n';
        }
    }
    full_text[cursor] = '\0';

    int rc = st_tokenize_canonical(
        full_text,
        cursor,
        spans,
        page_count,
        doc_id,
        exclude_bibliography,
        exclude_quotes,
        out_doc
    );
    free(full_text);
    free(spans);
    return rc;
}

int st_tokenize_text(
    const char *text,
    const char *doc_id,
    bool exclude_bibliography,
    bool exclude_quotes,
    StTokenizedDoc *out_doc
) {
    if (!text) return -1;
    StPageInput page;
    page.page_number = 1;
    page.text = text;
    page.text_len = strlen(text);
    return st_tokenize_pages(&page, 1, doc_id, exclude_bibliography, exclude_quotes, out_doc);
}

void st_tokenized_doc_free(StTokenizedDoc *doc) {
    if (!doc) return;
    free(doc->doc_id);
    free(doc->full_text);
    free(doc->page_spans);
    if (doc->tokens) {
        for (size_t i = 0; i < doc->token_count; i++) {
            free(doc->tokens[i].normalized);
            free(doc->tokens[i].original);
        }
        free(doc->tokens);
    }
    memset(doc, 0, sizeof(*doc));
}
