#define _POSIX_C_SOURCE 200809L

#include "st_analytics.h"
#include "st_merge_sort.h"
#include "st_tokenizer.h"

#include <ctype.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Alphabetically sorted English + academic boilerplate stop-word list for O(log S) binary search */
static const char *const ST_STOP_WORDS[] = {
    "a", "about", "above", "across", "after", "again", "against", "al", "all", "almost", "alone",
    "along", "already", "also", "although", "always", "am", "among", "an", "and", "another",
    "any", "anybody", "anyone", "anything", "anywhere", "are", "aren", "arent", "around", "as", "at",
    "back", "be", "became", "because", "become", "becomes", "been", "before", "being", "below",
    "between", "both", "but", "by", "can", "cannot", "cant", "could", "couldn", "couldnt", "did", "didn", "didnt", "do",
    "does", "doesn", "doesnt", "doing", "don", "done", "dont", "down", "during", "each", "eg", "either", "else", "enough",
    "et", "etc", "even", "ever", "every", "few", "fig", "figure", "first", "for", "found",
    "from", "further", "get", "give", "given", "go", "had", "hadnt", "has", "hasn", "hasnt", "have", "haven", "havent",
    "having", "he", "her", "here", "hers", "herself", "him", "himself", "his", "how", "however",
    "i", "ie", "if", "in", "indeed", "into", "is", "isn", "isnt", "it", "its", "itself", "just", "keep",
    "known", "last", "least", "less", "let", "like", "likely", "ll", "made", "make", "makes",
    "many", "may", "me", "might", "more", "moreover", "most", "mostly", "much", "must", "my",
    "myself", "namely", "near", "neither", "never", "new", "next", "no", "nobody", "non", "none",
    "nor", "not", "nothing", "now", "nowhere", "of", "off", "often", "on", "once", "one", "only",
    "onto", "or", "other", "others", "otherwise", "our", "ours", "ourselves", "out", "over",
    "own", "paper", "part", "per", "perhaps", "put", "quite", "rather", "re", "really", "regarding",
    "same", "say", "section", "see", "seem", "seemed", "seeming", "seems", "several", "shall",
    "she", "should", "shouldnt", "show", "shown", "shows", "since", "so", "some", "somehow", "someone",
    "something", "sometimes", "somewhere", "still", "study", "such", "table", "take", "taken",
    "than", "that", "thats", "the", "their", "theirs", "them", "themselves", "then", "thence", "there",
    "thereafter", "thereby", "therefore", "therein", "theres", "thereupon", "these", "they", "theyre", "this",
    "those", "though", "three", "through", "throughout", "thru", "thus", "to", "together", "too",
    "toward", "towards", "two", "under", "until", "up", "upon", "us", "use", "used", "using",
    "ve", "very", "via", "was", "wasn", "wasnt", "we", "well", "were", "weren", "werent", "what", "whatever",
    "when", "whence", "whenever", "where", "whereafter", "whereas", "whereby", "wherein",
    "whereupon", "wherever", "whether", "which", "while", "whither", "who", "whoever", "whole",
    "whom", "whose", "why", "will", "with", "within", "without", "won", "wont", "work", "would",
    "wouldn", "wouldnt", "yet", "you", "your", "yours", "yourself", "yourselves"
};

static const size_t ST_STOP_WORDS_COUNT = sizeof(ST_STOP_WORDS) / sizeof(ST_STOP_WORDS[0]);

static int ascii_strcasecmp(const char *a, const char *b) {
    while (*a && *b) {
        int ca = tolower((unsigned char)*a);
        int cb = tolower((unsigned char)*b);
        if (ca != cb) return ca - cb;
        a++;
        b++;
    }
    return tolower((unsigned char)*a) - tolower((unsigned char)*b);
}

bool st_is_stop_word(const char *normalized_word) {
    if (!normalized_word || !*normalized_word) return true;
    size_t lo = 0;
    size_t hi = ST_STOP_WORDS_COUNT;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        int cmp = ascii_strcasecmp(normalized_word, ST_STOP_WORDS[mid]);
        if (cmp == 0) return true;
        if (cmp < 0) hi = mid;
        else lo = mid + 1;
    }
    return false;
}

static bool is_purely_numeric(const char *s) {
    if (!s || !*s) return true;
    for (const char *p = s; *p; p++) {
        if (!isdigit((unsigned char)*p)) return false;
    }
    return true;
}

bool st_is_meaningful_word(const char *word) {
    if (!word || !*word) return false;
    size_t len = 0;
    bool has_alpha = false;
    for (const unsigned char *p = (const unsigned char *)word; *p; p++) {
        if (isalpha(*p)) has_alpha = true;
        len++;
    }
    if (len < 2 || !has_alpha) return false;
    if (is_purely_numeric(word)) return false;
    if (st_is_stop_word(word)) return false;
    return true;
}

size_t st_count_distinct_meaningful_indices(
    const StToken *tokens,
    size_t token_count,
    const size_t *indices,
    size_t index_count,
    size_t *out_total_meaningful
) {
    if (out_total_meaningful) *out_total_meaningful = 0;
    if (!tokens || !indices || index_count == 0) return 0;

    const char *stack_seen[64];
    const char **seen = stack_seen;
    size_t seen_cap = 64;
    bool heap_alloc = false;

    if (index_count > seen_cap) {
        seen = (const char **)malloc(index_count * sizeof(const char *));
        if (!seen) return 0;
        seen_cap = index_count;
        heap_alloc = true;
    }

    size_t total = 0;
    size_t distinct = 0;
    for (size_t i = 0; i < index_count; i++) {
        size_t idx = indices[i];
        if (idx >= token_count) continue;
        const char *w = tokens[idx].normalized;
        if (!st_is_meaningful_word(w)) continue;
        total++;
        bool dup = false;
        for (size_t j = 0; j < distinct; j++) {
            if (ascii_strcasecmp(seen[j], w) == 0) {
                dup = true;
                break;
            }
        }
        if (!dup && distinct < seen_cap) {
            seen[distinct++] = w;
        }
    }

    if (heap_alloc) free(seen);
    if (out_total_meaningful) *out_total_meaningful = total;
    return distinct;
}

size_t st_count_distinct_meaningful_range(
    const StToken *tokens,
    size_t start,
    size_t end,
    size_t *out_total_meaningful
) {
    if (out_total_meaningful) *out_total_meaningful = 0;
    if (!tokens || end <= start) return 0;

    size_t count = end - start;
    const char *stack_seen[64];
    const char **seen = stack_seen;
    size_t seen_cap = 64;
    bool heap_alloc = false;

    if (count > seen_cap) {
        seen = (const char **)malloc(count * sizeof(const char *));
        if (!seen) return 0;
        seen_cap = count;
        heap_alloc = true;
    }

    size_t total = 0;
    size_t distinct = 0;
    for (size_t idx = start; idx < end; idx++) {
        const char *w = tokens[idx].normalized;
        if (!st_is_meaningful_word(w)) continue;
        total++;
        bool dup = false;
        for (size_t j = 0; j < distinct; j++) {
            if (ascii_strcasecmp(seen[j], w) == 0) {
                dup = true;
                break;
            }
        }
        if (!dup && distinct < seen_cap) {
            seen[distinct++] = w;
        }
    }

    if (heap_alloc) free(seen);
    if (out_total_meaningful) *out_total_meaningful = total;
    return distinct;
}

/* Common academic transition / boilerplate phrases excluded when a short match carries no other substance */
static const char *const ST_ACADEMIC_BOILERPLATE_PHRASES[] = {
    "in this paper we propose",
    "in this paper we present",
    "in this study we investigate",
    "in this work we propose",
    "in this work we present",
    "the remainder of this paper is organized as follows",
    "the rest of this paper is organized as follows",
    "this paper is organized as follows",
    "to the best of our knowledge",
    "as shown in figure",
    "as shown in table",
    "as can be seen from",
    "it can be seen that",
    "the experimental results show that",
    "the experimental results demonstrate that",
    "experimental results show that the",
    "in order to evaluate the performance of",
    "to evaluate the performance of the",
    "compared with the state of the art",
    "state of the art methods",
    "on the other hand",
    "without loss of generality",
    "is defined as follows",
    "can be expressed as",
    "can be written as",
    "the results are summarized in table",
    "the results are shown in table",
    "in the next section we",
    "for more details please refer to",
    "plays an important role in",
    "has attracted much attention in",
    "has attracted considerable attention",
    "in recent years",
    "all rights reserved",
    "creative commons attribution license",
    "preprint submitted to"
};

static const char *const ST_GENERIC_ACADEMIC_WORDS[] = {
    "accuracy", "algorithm", "algorithms", "analysis", "approach", "approaches", "art", "average",
    "based", "benchmark", "comparison", "conclude", "concludes", "conclusion", "data", "dataset",
    "datasets", "demonstrate", "demonstrates", "detail", "details", "different", "direction",
    "directions", "discuss", "discusses", "discussion", "effective", "error", "evaluate",
    "evaluated", "evaluating", "evaluation", "example", "experiment", "experimental", "experiments",
    "feature", "features", "finally", "follow", "follows", "framework", "future", "high", "higher",
    "important", "improve", "improved", "improvement", "input", "introduction", "large", "level",
    "low", "lower", "method", "methodology", "methods", "metric", "metrics", "model", "models",
    "novel", "number", "obtained", "optimal", "order", "organized", "outperform", "outperforms",
    "output", "overall", "paper", "parameter", "parameters", "performance", "present", "presented",
    "presents", "previous", "problem", "process", "propose", "proposed", "rate", "real", "recent",
    "related", "remainder", "rest", "result", "results", "review", "reviews", "sample", "samples",
    "section", "sections", "set", "show", "shows", "significant", "similar", "small", "standard",
    "state", "study", "system", "systems", "task", "tasks", "technique", "techniques", "term",
    "terms", "test", "testing", "time", "total", "training", "type", "value", "values", "various",
    "validation", "work", "works"
};

static bool is_generic_academic_word(const char *w) {
    if (!w || !*w) return true;
    size_t n = sizeof(ST_GENERIC_ACADEMIC_WORDS) / sizeof(ST_GENERIC_ACADEMIC_WORDS[0]);
    for (size_t i = 0; i < n; i++) {
        if (ascii_strcasecmp(w, ST_GENERIC_ACADEMIC_WORDS[i]) == 0) return true;
    }
    return false;
}

static bool phrase_string_is_boilerplate(const char *joined, size_t token_len, size_t specific_distinct) {
    if (!joined || !*joined) return true;
    /* A span containing ZERO domain-specific terms (only stop words, numbers & generic academic words) is boilerplate */
    if (specific_distinct == 0) return true;
    size_t pn = sizeof(ST_ACADEMIC_BOILERPLATE_PHRASES) / sizeof(ST_ACADEMIC_BOILERPLATE_PHRASES[0]);
    size_t hits = 0;
    for (size_t i = 0; i < pn; i++) {
        if (strstr(joined, ST_ACADEMIC_BOILERPLATE_PHRASES[i]) != NULL) {
            hits++;
        }
    }
    if (token_len < 18 && hits >= 1 && specific_distinct <= 2) {
        return true;
    }
    if (hits >= 2 && specific_distinct <= 2) {
        return true;
    }
    return false;
}

bool st_is_common_academic_phrase_range(const StToken *tokens, size_t start, size_t end) {
    if (!tokens || end <= start) return true;
    size_t len = end - start;
    char buf[1024];
    size_t w = 0;
    const char *spec_seen[32];
    size_t spec_cnt = 0;
    for (size_t i = start; i < end; i++) {
        const char *nw = tokens[i].normalized;
        if (!nw || !*nw) continue;
        size_t nl = strlen(nw);
        if (w + nl + 2 < sizeof(buf)) {
            if (w > 0) buf[w++] = ' ';
            memcpy(buf + w, nw, nl);
            w += nl;
        }
        if (st_is_meaningful_word(nw) && !is_generic_academic_word(nw)) {
            bool dup = false;
            for (size_t j = 0; j < spec_cnt; j++) {
                if (ascii_strcasecmp(spec_seen[j], nw) == 0) { dup = true; break; }
            }
            if (!dup && spec_cnt < 32) spec_seen[spec_cnt++] = nw;
        }
    }
    buf[w] = '\0';
    return phrase_string_is_boilerplate(buf, len, spec_cnt);
}

bool st_is_common_academic_phrase_indices(const StToken *tokens, size_t token_count, const size_t *indices, size_t index_count) {
    if (!tokens || !indices || index_count == 0) return true;
    char buf[1024];
    size_t w = 0;
    const char *spec_seen[32];
    size_t spec_cnt = 0;
    for (size_t i = 0; i < index_count; i++) {
        size_t idx = indices[i];
        if (idx >= token_count) continue;
        const char *nw = tokens[idx].normalized;
        if (!nw || !*nw) continue;
        size_t nl = strlen(nw);
        if (w + nl + 2 < sizeof(buf)) {
            if (w > 0) buf[w++] = ' ';
            memcpy(buf + w, nw, nl);
            w += nl;
        }
        if (st_is_meaningful_word(nw) && !is_generic_academic_word(nw)) {
            bool dup = false;
            for (size_t j = 0; j < spec_cnt; j++) {
                if (ascii_strcasecmp(spec_seen[j], nw) == 0) { dup = true; break; }
            }
            if (!dup && spec_cnt < 32) spec_seen[spec_cnt++] = nw;
        }
    }
    buf[w] = '\0';
    return phrase_string_is_boilerplate(buf, index_count, spec_cnt);
}

static double round2(double v) {
    return floor(v * 100.0 + 0.5) / 100.0;
}

static double round4(double v) {
    return floor(v * 10000.0 + 0.5) / 10000.0;
}

/* --- Custom Separate-Chaining Hash Table for Word Frequency Counting --- */

typedef struct StFreqNode {
    char *word;
    size_t count;
    struct StFreqNode *next;
} StFreqNode;

typedef struct {
    StFreqNode **buckets;
    size_t bucket_count;
    size_t unique_count;
} StWordFreqTable;

static uint64_t hash_string_fnv1a(const char *s) {
    uint64_t h = UINT64_C(14695981039346656037);
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        h ^= (uint64_t)(*p);
        h *= UINT64_C(1099511628211);
    }
    /* SplitMix64 finalizer for uniform bucket distribution */
    h ^= h >> 30;
    h *= UINT64_C(0xbf58476d1ce4e5b9);
    h ^= h >> 27;
    h *= UINT64_C(0x94d049bb133111eb);
    h ^= h >> 31;
    return h;
}

static int freq_table_init(StWordFreqTable *tbl, size_t initial_buckets) {
    size_t cap = 64;
    while (cap < initial_buckets) cap <<= 1;
    tbl->buckets = (StFreqNode **)calloc(cap, sizeof(StFreqNode *));
    if (!tbl->buckets) return -1;
    tbl->bucket_count = cap;
    tbl->unique_count = 0;
    return 0;
}

static void freq_table_free(StWordFreqTable *tbl) {
    if (!tbl || !tbl->buckets) return;
    for (size_t i = 0; i < tbl->bucket_count; i++) {
        StFreqNode *cur = tbl->buckets[i];
        while (cur) {
            StFreqNode *nxt = cur->next;
            free(cur->word);
            free(cur);
            cur = nxt;
        }
    }
    free(tbl->buckets);
    tbl->buckets = NULL;
    tbl->bucket_count = 0;
    tbl->unique_count = 0;
}

static int freq_table_rehash(StWordFreqTable *tbl) {
    size_t new_cap = tbl->bucket_count * 2;
    StFreqNode **new_buckets = (StFreqNode **)calloc(new_cap, sizeof(StFreqNode *));
    if (!new_buckets) return -1;

    for (size_t i = 0; i < tbl->bucket_count; i++) {
        StFreqNode *cur = tbl->buckets[i];
        while (cur) {
            StFreqNode *nxt = cur->next;
            size_t idx = (size_t)(hash_string_fnv1a(cur->word) & (new_cap - 1));
            cur->next = new_buckets[idx];
            new_buckets[idx] = cur;
            cur = nxt;
        }
    }
    free(tbl->buckets);
    tbl->buckets = new_buckets;
    tbl->bucket_count = new_cap;
    return 0;
}

static int freq_table_increment(StWordFreqTable *tbl, const char *word) {
    if (!word || !*word) return 0;
    if (tbl->unique_count * 4 >= tbl->bucket_count * 3) {
        if (freq_table_rehash(tbl) != 0) return -1;
    }
    size_t idx = (size_t)(hash_string_fnv1a(word) & (tbl->bucket_count - 1));
    for (StFreqNode *cur = tbl->buckets[idx]; cur; cur = cur->next) {
        if (strcmp(cur->word, word) == 0) {
            cur->count++;
            return 0;
        }
    }
    StFreqNode *node = (StFreqNode *)malloc(sizeof(StFreqNode));
    if (!node) return -1;
    node->word = st_strdup(word);
    if (!node->word) {
        free(node);
        return -1;
    }
    node->count = 1;
    node->next = tbl->buckets[idx];
    tbl->buckets[idx] = node;
    tbl->unique_count++;
    return 0;
}

static int compare_word_freq(const void *a, const void *b, void *ctx) {
    (void)ctx;
    const StWordFreqEntry *ea = (const StWordFreqEntry *)a;
    const StWordFreqEntry *eb = (const StWordFreqEntry *)b;
    if (ea->count > eb->count) return -1;
    if (ea->count < eb->count) return 1;
    return strcmp(ea->word, eb->word);
}

int st_count_word_frequencies(
    const StToken *tokens,
    size_t token_count,
    bool exclude_stop_words,
    size_t min_len,
    size_t top_n,
    StWordFreqEntry **out_entries,
    size_t *out_count,
    size_t *out_unique_total
) {
    if (out_entries) *out_entries = NULL;
    if (out_count) *out_count = 0;
    if (out_unique_total) *out_unique_total = 0;
    if (!tokens || token_count == 0) return 0;

    StWordFreqTable tbl;
    if (freq_table_init(&tbl, token_count > 128 ? 256 : 64) != 0) return -1;

    size_t counted_total = 0;
    for (size_t i = 0; i < token_count; i++) {
        const char *w = tokens[i].normalized;
        if (!w || !*w) continue;
        size_t wlen = strlen(w);
        if (wlen < min_len) continue;
        if (exclude_stop_words) {
            if (is_purely_numeric(w) || st_is_stop_word(w)) continue;
        }
        if (freq_table_increment(&tbl, w) != 0) {
            freq_table_free(&tbl);
            return -1;
        }
        counted_total++;
    }

    if (out_unique_total) *out_unique_total = tbl.unique_count;
    if (!out_entries || !out_count || tbl.unique_count == 0) {
        freq_table_free(&tbl);
        return 0;
    }

    StWordFreqEntry *all = (StWordFreqEntry *)calloc(tbl.unique_count, sizeof(StWordFreqEntry));
    if (!all) {
        freq_table_free(&tbl);
        return -1;
    }

    size_t idx = 0;
    for (size_t b = 0; b < tbl.bucket_count; b++) {
        for (StFreqNode *cur = tbl.buckets[b]; cur; cur = cur->next) {
            all[idx].word = st_strdup(cur->word);
            all[idx].count = cur->count;
            all[idx].percent = (counted_total > 0)
                                   ? round2(((double)cur->count / (double)counted_total) * 100.0)
                                   : 0.0;
            idx++;
        }
    }
    freq_table_free(&tbl);

    if (idx > 1) {
        st_merge_sort(all, idx, sizeof(StWordFreqEntry), compare_word_freq, NULL);
    }

    size_t keep = (top_n > 0 && top_n < idx) ? top_n : idx;
    for (size_t i = keep; i < idx; i++) {
        free(all[i].word);
    }

    *out_entries = all;
    *out_count = keep;
    return 0;
}

void st_word_freq_free(StWordFreqEntry *entries, size_t count) {
    if (!entries) return;
    for (size_t i = 0; i < count; i++) {
        free(entries[i].word);
    }
    free(entries);
}

/* --- Character, Sentence, and Paragraph Analysis Helpers --- */

static void count_utf8_characters(const char *text, size_t len, size_t *out_chars, size_t *out_no_spaces) {
    size_t total = 0;
    size_t non_ws = 0;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)text[i];
        /* Skip UTF-8 continuation bytes (10xxxxxx) */
        if ((c & 0xC0U) == 0x80U) continue;
        total++;
        if (c > 0x7FU || !isspace(c)) {
            non_ws++;
        }
    }
    *out_chars = total;
    *out_no_spaces = non_ws;
}

static bool is_common_abbrev(const char *text, size_t dot_pos) {
    if (dot_pos == 0) return false;
    size_t start = dot_pos;
    while (start > 0 && isalpha((unsigned char)text[start - 1])) start--;
    size_t wlen = dot_pos - start;
    if (wlen == 0 || wlen > 6) return false;

    char lower[12];
    for (size_t i = 0; i < wlen; i++) lower[i] = (char)tolower((unsigned char)text[start + i]);
    lower[wlen] = '\0';

    /* Single letter initial (e.g. "A. Smith", "e.g.", "i.e.") */
    if (wlen == 1) return true;
    static const char *const ABBREVS[] = {
        "al", "dr", "ed", "eds", "eq", "etc", "fig", "figs", "mr", "mrs", "ms",
        "no", "nos", "pp", "prof", "ref", "sec", "tab", "vol", "vs"
    };
    for (size_t i = 0; i < sizeof(ABBREVS) / sizeof(ABBREVS[0]); i++) {
        if (strcmp(lower, ABBREVS[i]) == 0) return true;
    }
    return false;
}

static size_t count_sentences(const char *text, size_t len, size_t token_count) {
    if (!text || len == 0 || token_count == 0) return 0;
    size_t count = 0;
    bool has_word_since_boundary = false;

    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)text[i];
        if (isalnum(c) || c >= 0x80U) {
            has_word_since_boundary = true;
            continue;
        }
        if ((c == '.' || c == '!' || c == '?') && has_word_since_boundary) {
            /* Ignore decimals like 3.14 */
            if (c == '.' && i > 0 && i + 1 < len &&
                isdigit((unsigned char)text[i - 1]) && isdigit((unsigned char)text[i + 1])) {
                continue;
            }
            /* Ignore common abbreviations followed by space */
            if (c == '.' && is_common_abbrev(text, i)) {
                continue;
            }
            /* Require end-of-text, whitespace, or closing quote/paren after terminal punctuation */
            size_t j = i + 1;
            while (j < len && (text[j] == '.' || text[j] == '!' || text[j] == '?' ||
                               text[j] == '"' || text[j] == '\'' || text[j] == ')' || text[j] == ']')) {
                j++;
            }
            if (j >= len || isspace((unsigned char)text[j])) {
                count++;
                has_word_since_boundary = false;
                i = j > 0 ? j - 1 : i;
            }
        }
    }
    if (has_word_since_boundary) count++;
    return count;
}

typedef struct {
    size_t char_start;
    size_t char_end;
} StParaSpan;

static bool span_has_token(const StTokenizedDoc *doc, size_t cs, size_t ce) {
    /* Binary search for first token with char_end > cs */
    size_t lo = 0, hi = doc->token_count;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (doc->tokens[mid].char_end <= cs) lo = mid + 1;
        else hi = mid;
    }
    return (lo < doc->token_count && doc->tokens[lo].char_start < ce);
}

static int detect_paragraphs(const StTokenizedDoc *doc, StParaSpan **out_spans, size_t *out_count) {
    *out_spans = NULL;
    *out_count = 0;
    if (!doc || !doc->full_text || doc->full_text_len == 0 || doc->token_count == 0) return 0;

    const char *text = doc->full_text;
    size_t len = doc->full_text_len;

    /* Pass 1: split on blank lines (\n[ \t\r]*\n) or form feeds (\f) */
    size_t cap = 16;
    size_t cnt = 0;
    StParaSpan *spans = (StParaSpan *)malloc(cap * sizeof(StParaSpan));
    if (!spans) return -1;

    size_t para_start = 0;
    size_t i = 0;
    while (i < len) {
        bool is_break = false;
        size_t break_end = i;

        if (text[i] == '\f') {
            is_break = true;
            break_end = i + 1;
        } else if (text[i] == '\n') {
            size_t j = i + 1;
            while (j < len && (text[j] == ' ' || text[j] == '\t' || text[j] == '\r')) j++;
            if (j < len && (text[j] == '\n' || text[j] == '\f')) {
                is_break = true;
                while (j < len && (text[j] == '\n' || text[j] == '\r' || text[j] == ' ' || text[j] == '\t' || text[j] == '\f')) {
                    j++;
                }
                break_end = j;
            }
        }

        if (is_break) {
            size_t s = para_start;
            size_t e = i;
            while (s < e && isspace((unsigned char)text[s])) s++;
            while (e > s && isspace((unsigned char)text[e - 1])) e--;
            if (e > s && span_has_token(doc, s, e)) {
                if (cnt == cap) {
                    cap *= 2;
                    StParaSpan *g = (StParaSpan *)realloc(spans, cap * sizeof(StParaSpan));
                    if (!g) { free(spans); return -1; }
                    spans = g;
                }
                spans[cnt].char_start = s;
                spans[cnt].char_end = e;
                cnt++;
            }
            para_start = break_end;
            i = break_end;
        } else {
            i++;
        }
    }

    if (para_start < len) {
        size_t s = para_start;
        size_t e = len;
        while (s < e && isspace((unsigned char)text[s])) s++;
        while (e > s && isspace((unsigned char)text[e - 1])) e--;
        if (e > s && span_has_token(doc, s, e)) {
            if (cnt == cap) {
                cap *= 2;
                StParaSpan *g = (StParaSpan *)realloc(spans, cap * sizeof(StParaSpan));
                if (!g) { free(spans); return -1; }
                spans = g;
            }
            spans[cnt].char_start = s;
            spans[cnt].char_end = e;
            cnt++;
        }
    }

    /* Fallback: if single paragraph has multiple single-newline blocks with >= 15 words each,
     * split on single newlines (handles documents formatted without blank lines). */
    if (cnt == 1) {
        size_t nl_count = 0;
        for (size_t k = spans[0].char_start; k < spans[0].char_end; k++) {
            if (text[k] == '\n') nl_count++;
        }
        /* Only split on single newlines if average line length >= 120 chars (paragraph lines, not wrapped PDF columns) */
        if (nl_count > 0 && (spans[0].char_end - spans[0].char_start) / (nl_count + 1) >= 120) {
            size_t ncap = nl_count + 2;
            StParaSpan *nspans = (StParaSpan *)malloc(ncap * sizeof(StParaSpan));
            if (nspans) {
                size_t ncnt = 0;
                size_t cur_s = spans[0].char_start;
                for (size_t k = spans[0].char_start; k <= spans[0].char_end; k++) {
                    if (k == spans[0].char_end || text[k] == '\n') {
                        size_t s = cur_s;
                        size_t e = k;
                        while (s < e && isspace((unsigned char)text[s])) s++;
                        while (e > s && isspace((unsigned char)text[e - 1])) e--;
                        if (e > s && span_has_token(doc, s, e)) {
                            nspans[ncnt].char_start = s;
                            nspans[ncnt].char_end = e;
                            ncnt++;
                        }
                        cur_s = k + 1;
                    }
                }
                if (ncnt > 1) {
                    free(spans);
                    spans = nspans;
                    cnt = ncnt;
                } else {
                    free(nspans);
                }
            }
        }
    }

    *out_spans = spans;
    *out_count = cnt;
    return 0;
}

static void make_preview(const char *text, size_t cs, size_t ce, char *out, size_t out_sz) {
    if (!out || out_sz == 0) return;
    out[0] = '\0';
    if (!text || ce <= cs) return;

    size_t w = 0;
    bool prev_ws = true;
    size_t max_chars = out_sz > 8 ? out_sz - 5 : out_sz - 1;
    bool truncated = false;

    for (size_t i = cs; i < ce; i++) {
        unsigned char c = (unsigned char)text[i];
        if (isspace(c)) {
            if (!prev_ws && w < max_chars) {
                out[w++] = ' ';
                prev_ws = true;
            }
        } else {
            if (w >= max_chars) {
                truncated = true;
                break;
            }
            out[w++] = (char)c;
            prev_ws = false;
        }
    }
    /* Trim any incomplete trailing UTF-8 multi-byte sequence so JSON output is always valid UTF-8 */
    if (w > 0) {
        size_t cont = 0;
        while (cont < w && cont < 4 && (((unsigned char)out[w - 1 - cont] & 0xC0u) == 0x80u)) {
            cont++;
        }
        if (cont < w) {
            unsigned char lead = (unsigned char)out[w - 1 - cont];
            size_t expected = 1;
            if ((lead & 0xE0u) == 0xC0u) expected = 2;
            else if ((lead & 0xF0u) == 0xE0u) expected = 3;
            else if ((lead & 0xF8u) == 0xF0u) expected = 4;
            else if ((lead & 0x80u) != 0) expected = 99; /* stray invalid lead */
            if (cont + 1 < expected) {
                w -= (cont + 1);
            }
        } else {
            w = 0;
        }
    }
    while (w > 0 && out[w - 1] == ' ') w--;
    if (truncated && w + 3 < out_sz) {
        out[w++] = '.';
        out[w++] = '.';
        out[w++] = '.';
    }
    out[w] = '\0';
}

/* Compute mutually exclusive percentages summing to EXACTLY 100.00 when denom > 0 */
static void compute_distribution_percents(
    size_t exact_cnt,
    size_t mod_cnt,
    size_t unm_cnt,
    double *out_exact_pct,
    double *out_mod_pct,
    double *out_unm_pct
) {
    size_t total = exact_cnt + mod_cnt + unm_cnt;
    if (total == 0) {
        *out_exact_pct = 0.0;
        *out_mod_pct = 0.0;
        *out_unm_pct = 0.0;
        return;
    }

    /* Largest-remainder method in basis points (10000 = 100.00%) so sum is guaranteed 100.00 */
    double raw[3];
    raw[0] = ((double)exact_cnt * 10000.0) / (double)total;
    raw[1] = ((double)mod_cnt * 10000.0) / (double)total;
    raw[2] = ((double)unm_cnt * 10000.0) / (double)total;

    long bp[3];
    double rem[3];
    long sum_bp = 0;
    for (int i = 0; i < 3; i++) {
        bp[i] = (long)floor(raw[i]);
        rem[i] = raw[i] - (double)bp[i];
        sum_bp += bp[i];
    }

    long diff = 10000L - sum_bp;
    while (diff > 0) {
        int best = 0;
        for (int i = 1; i < 3; i++) {
            if (rem[i] > rem[best]) best = i;
        }
        bp[best]++;
        rem[best] = -1.0;
        diff--;
    }

    *out_exact_pct = (double)bp[0] / 100.0;
    *out_mod_pct = (double)bp[1] / 100.0;
    *out_unm_pct = (double)bp[2] / 100.0;
}

typedef struct {
    const char *passage_id;
    const char *doc_id;
    const char *paper_title;
    bool is_exact;
    size_t query_start_token;
    size_t query_end_token;
    size_t query_char_start;
    size_t query_char_end;
    int query_page_start;
    size_t matched_token_count;
    const size_t *aligned_query_positions;
    size_t aligned_count;
    const char *query_excerpt;
} StPassageView;

static const char *json_str(const cJSON *obj, const char *key, const char *def_val) {
    const cJSON *it = cJSON_GetObjectItemCaseSensitive(obj, key);
    return (cJSON_IsString(it) && it->valuestring) ? it->valuestring : def_val;
}

static double json_num(const cJSON *obj, const char *key) {
    const cJSON *it = cJSON_GetObjectItemCaseSensitive(obj, key);
    return cJSON_IsNumber(it) ? it->valuedouble : 0.0;
}

static cJSON *build_analytics_core(
    const StTokenizedDoc *query_doc,
    const unsigned char *exact_mask,
    const unsigned char *approx_mask,
    size_t unique_exact_tokens,
    size_t unique_approx_tokens,
    const cJSON *ranked_sources_json,
    const StPassageView *pviews,
    size_t pview_count
) {
    cJSON *analytics = cJSON_CreateObject();
    size_t tok_cnt = query_doc ? query_doc->token_count : 0;
    size_t elig_cnt = query_doc ? query_doc->eligible_token_count : 0;

    /* Clamp unique matched counts safely */
    if (unique_exact_tokens > elig_cnt) unique_exact_tokens = elig_cnt;
    if (unique_exact_tokens + unique_approx_tokens > elig_cnt) {
        unique_approx_tokens = elig_cnt - unique_exact_tokens;
    }
    size_t unmatched_tokens = elig_cnt - unique_exact_tokens - unique_approx_tokens;

    /* A. Similarity Distribution */
    double exact_pct = 0.0, mod_pct = 0.0, unm_pct = 0.0;
    compute_distribution_percents(unique_exact_tokens, unique_approx_tokens, unmatched_tokens,
                                  &exact_pct, &mod_pct, &unm_pct);

    cJSON *dist = cJSON_AddObjectToObject(analytics, "similarity_distribution");
    cJSON_AddNumberToObject(dist, "exact_tokens", (double)unique_exact_tokens);
    cJSON_AddNumberToObject(dist, "modified_tokens", (double)unique_approx_tokens);
    cJSON_AddNumberToObject(dist, "unmatched_tokens", (double)unmatched_tokens);
    cJSON_AddNumberToObject(dist, "eligible_tokens", (double)elig_cnt);
    cJSON_AddNumberToObject(dist, "exact_percent", exact_pct);
    cJSON_AddNumberToObject(dist, "modified_percent", mod_pct);
    cJSON_AddNumberToObject(dist, "unmatched_percent", unm_pct);
    cJSON_AddNumberToObject(dist, "total_percent", round2(exact_pct + mod_pct + unm_pct));
    cJSON_AddStringToObject(
        dist, "unmatched_note",
        "Unmatched content showed no qualifying lexical match against the compared papers; "
        "it does not prove originality."
    );

    /* B. Source Contribution with explicit Overlap Accounting */
    int src_count = cJSON_IsArray(ranked_sources_json) ? cJSON_GetArraySize(ranked_sources_json) : 0;

    /* Track how many distinct sources cover each eligible token */
    unsigned short *src_cover_count = (tok_cnt > 0) ? (unsigned short *)calloc(tok_cnt, sizeof(unsigned short)) : NULL;
    unsigned char **per_src_masks = NULL;
    if (src_count > 0 && tok_cnt > 0) {
        per_src_masks = (unsigned char **)calloc((size_t)src_count, sizeof(unsigned char *));
        for (int s = 0; s < src_count; s++) {
            per_src_masks[s] = (unsigned char *)calloc(tok_cnt, 1);
            const cJSON *so = cJSON_GetArrayItem(ranked_sources_json, s);
            const char *doc_id = json_str(so, "doc_id", "");
            for (size_t p = 0; p < pview_count; p++) {
                if (strcmp(pviews[p].doc_id, doc_id) != 0) continue;
                if (!pviews[p].is_exact && pviews[p].aligned_query_positions && pviews[p].aligned_count > 0) {
                    for (size_t ai = 0; ai < pviews[p].aligned_count; ai++) {
                        size_t t = pviews[p].aligned_query_positions[ai];
                        if (t < tok_cnt && query_doc->tokens[t].eligible && (exact_mask[t] || approx_mask[t])) {
                            per_src_masks[s][t] = 1;
                        }
                    }
                } else {
                    size_t ts = pviews[p].query_start_token;
                    size_t te = pviews[p].query_end_token;
                    if (te > tok_cnt) te = tok_cnt;
                    for (size_t t = ts; t < te; t++) {
                        if (query_doc->tokens[t].eligible && (exact_mask[t] || approx_mask[t])) {
                            per_src_masks[s][t] = 1;
                        }
                    }
                }
            }
            for (size_t t = 0; t < tok_cnt; t++) {
                if (per_src_masks[s][t]) src_cover_count[t]++;
            }
        }
    }

    size_t overlapping_tokens = 0;
    if (src_cover_count) {
        for (size_t t = 0; t < tok_cnt; t++) {
            if (src_cover_count[t] > 1) overlapping_tokens++;
        }
    }

    cJSON *sc_obj = cJSON_AddObjectToObject(analytics, "source_contributions");
    cJSON *sc_arr = cJSON_AddArrayToObject(sc_obj, "sources");
    double sum_source_pcts = 0.0;
    size_t sum_source_tokens = 0;

    for (int s = 0; s < src_count; s++) {
        const cJSON *so = cJSON_GetArrayItem(ranked_sources_json, s);
        double pct = json_num(so, "total_similarity_percent");
        size_t mtoks = (size_t)json_num(so, "total_matched_tokens");
        sum_source_pcts += pct;
        sum_source_tokens += mtoks;

        size_t unique_to_src = 0;
        size_t shared_with_others = 0;
        if (per_src_masks && per_src_masks[s] && src_cover_count) {
            for (size_t t = 0; t < tok_cnt; t++) {
                if (per_src_masks[s][t]) {
                    if (src_cover_count[t] == 1) unique_to_src++;
                    else shared_with_others++;
                }
            }
        }

        cJSON *entry = cJSON_CreateObject();
        cJSON_AddNumberToObject(entry, "rank", json_num(so, "rank"));
        cJSON_AddNumberToObject(entry, "color_index", json_num(so, "color_index"));
        cJSON_AddStringToObject(entry, "doc_id", json_str(so, "doc_id", ""));
        cJSON_AddStringToObject(entry, "title", json_str(so, "title", ""));
        cJSON_AddNumberToObject(entry, "matched_words", (double)mtoks);
        cJSON_AddNumberToObject(entry, "exact_matched_words", json_num(so, "exact_matched_tokens"));
        cJSON_AddNumberToObject(entry, "modified_matched_words", json_num(so, "additional_approx_tokens"));
        cJSON_AddNumberToObject(entry, "similarity_percent", pct);
        cJSON_AddNumberToObject(entry, "unique_to_source_words", (double)unique_to_src);
        cJSON_AddNumberToObject(entry, "shared_with_other_sources_words", (double)shared_with_others);
        cJSON_AddNumberToObject(entry, "exact_passage_count", json_num(so, "exact_passage_count"));
        cJSON_AddNumberToObject(entry, "modified_passage_count", json_num(so, "modified_passage_count"));
        const cJSON *url_it = cJSON_GetObjectItemCaseSensitive(so, "source_url");
        if (cJSON_IsString(url_it) && url_it->valuestring) {
            cJSON_AddStringToObject(entry, "source_url", url_it->valuestring);
        } else {
            cJSON_AddNullToObject(entry, "source_url");
        }
        cJSON_AddItemToArray(sc_arr, entry);
    }

    size_t unique_total = unique_exact_tokens + unique_approx_tokens;
    bool has_overlap = (overlapping_tokens > 0) || (sum_source_tokens > unique_total);
    double overall_dedup = (elig_cnt > 0) ? round2(((double)unique_total / (double)elig_cnt) * 100.0) : 0.0;

    cJSON_AddNumberToObject(sc_obj, "sum_of_source_percentages", round2(sum_source_pcts));
    cJSON_AddNumberToObject(sc_obj, "overall_deduplicated_percent", overall_dedup);
    cJSON_AddNumberToObject(sc_obj, "overlapping_words", (double)overlapping_tokens);
    cJSON_AddBoolToObject(sc_obj, "has_overlap", has_overlap);
    cJSON_AddStringToObject(
        sc_obj, "overlap_note",
        has_overlap
            ? "Multiple sources match overlapping passages in this document. Individual source percentages "
              "measure each paper independently and are NOT additive; overall similarity deduplicates shared words."
            : "No overlapping passages were detected across different matching sources in this report."
    );

    if (per_src_masks) {
        for (int s = 0; s < src_count; s++) free(per_src_masks[s]);
        free(per_src_masks);
    }
    free(src_cover_count);

    /* C. Document Similarity Heatmap (positional segments) */
    cJSON *heatmap = cJSON_AddArrayToObject(analytics, "heatmap_segments");
    if (elig_cnt > 0 && tok_cnt > 0) {
        /* Build array of indices of eligible tokens for clean positional bucketing */
        size_t *elig_idx = (size_t *)malloc(elig_cnt * sizeof(size_t));
        size_t epos = 0;
        for (size_t t = 0; t < tok_cnt && epos < elig_cnt; t++) {
            if (query_doc->tokens[t].eligible) elig_idx[epos++] = t;
        }

        size_t seg_count = 24;
        if (epos < 24) seg_count = epos;
        else if (epos <= 80) seg_count = 10;
        else if (epos <= 240) seg_count = 16;
        else if (epos <= 500) seg_count = 20;

        for (size_t s = 0; s < seg_count; s++) {
            size_t e_start = (s * epos) / seg_count;
            size_t e_end = ((s + 1) * epos) / seg_count;
            if (e_end <= e_start) continue;

            size_t first_tok = elig_idx[e_start];
            size_t last_tok = elig_idx[e_end - 1];
            size_t seg_elig = e_end - e_start;
            size_t seg_exact = 0;
            size_t seg_mod = 0;

            for (size_t k = e_start; k < e_end; k++) {
                size_t ti = elig_idx[k];
                if (exact_mask[ti]) seg_exact++;
                else if (approx_mask[ti]) seg_mod++;
            }
            size_t seg_matched = seg_exact + seg_mod;
            double seg_pct = round2(((double)seg_matched / (double)seg_elig) * 100.0);

            size_t cs = query_doc->tokens[first_tok].char_start;
            size_t ce = query_doc->tokens[last_tok].char_end;
            int pg_s = query_doc->tokens[first_tok].page;
            int pg_e = query_doc->tokens[last_tok].page;

            const char *primary_pid = NULL;
            cJSON *pids_arr = cJSON_CreateArray();
            if (seg_matched > 0) {
                for (size_t p = 0; p < pview_count; p++) {
                    if (pviews[p].query_end_token > first_tok && pviews[p].query_start_token <= last_tok) {
                        if (!primary_pid) primary_pid = pviews[p].passage_id;
                        cJSON_AddItemToArray(pids_arr, cJSON_CreateString(pviews[p].passage_id));
                    }
                }
            }

            char label[32];
            int pct_from = (int)((s * 100) / seg_count);
            int pct_to = (int)(((s + 1) * 100) / seg_count);
            snprintf(label, sizeof(label), "%d%%–%d%%", pct_from, pct_to);

            char preview[128];
            make_preview(query_doc->full_text, cs, ce, preview, sizeof(preview));

            cJSON *so = cJSON_CreateObject();
            cJSON_AddNumberToObject(so, "segment_index", (double)(s + 1));
            cJSON_AddStringToObject(so, "label", label);
            cJSON_AddNumberToObject(so, "start_token", (double)first_tok);
            cJSON_AddNumberToObject(so, "end_token", (double)(last_tok + 1));
            cJSON_AddNumberToObject(so, "char_start", (double)cs);
            cJSON_AddNumberToObject(so, "char_end", (double)ce);
            cJSON_AddNumberToObject(so, "page_start", pg_s);
            cJSON_AddNumberToObject(so, "page_end", pg_e);
            cJSON_AddNumberToObject(so, "eligible_words", (double)seg_elig);
            cJSON_AddNumberToObject(so, "exact_matched_words", (double)seg_exact);
            cJSON_AddNumberToObject(so, "modified_matched_words", (double)seg_mod);
            cJSON_AddNumberToObject(so, "matched_words", (double)seg_matched);
            cJSON_AddNumberToObject(so, "similarity_percent", seg_pct);
            if (primary_pid) cJSON_AddStringToObject(so, "primary_passage_id", primary_pid);
            else cJSON_AddNullToObject(so, "primary_passage_id");
            cJSON_AddItemToObject(so, "passage_ids", pids_arr);
            cJSON_AddStringToObject(so, "preview", preview);
            cJSON_AddItemToArray(heatmap, so);
        }
        free(elig_idx);
    }

    /* C2. Page-wise Similarity Heatmap (1 entry per page in document) */
    cJSON *page_heatmap = cJSON_AddArrayToObject(analytics, "page_heatmap");
    if (query_doc && query_doc->page_count > 0) {
        for (size_t pi = 0; pi < query_doc->page_count; pi++) {
            int pnum = query_doc->page_spans[pi].page_number;
            size_t p_cs = query_doc->page_spans[pi].char_start;
            size_t p_ce = query_doc->page_spans[pi].char_end;
            size_t p_elig = 0, p_exact = 0, p_mod = 0;
            size_t first_tok = tok_cnt, last_tok = 0;
            for (size_t t = 0; t < tok_cnt; t++) {
                if (query_doc->tokens[t].page != pnum) continue;
                if (first_tok == tok_cnt) first_tok = t;
                last_tok = t;
                if (query_doc->tokens[t].eligible) {
                    p_elig++;
                    if (exact_mask && exact_mask[t]) p_exact++;
                    else if (approx_mask && approx_mask[t]) p_mod++;
                }
            }
            size_t p_matched = p_exact + p_mod;
            double p_pct = (p_elig > 0) ? round2(((double)p_matched / (double)p_elig) * 100.0) : 0.0;
            const char *primary_pid = NULL;
            if (p_matched > 0 && first_tok < tok_cnt) {
                for (size_t pv = 0; pv < pview_count; pv++) {
                    if (pviews[pv].query_end_token > first_tok && pviews[pv].query_start_token <= last_tok) {
                        primary_pid = pviews[pv].passage_id;
                        break;
                    }
                }
            }
            char preview[128];
            make_preview(query_doc->full_text, p_cs, p_ce, preview, sizeof(preview));
            cJSON *pgo = cJSON_CreateObject();
            cJSON_AddNumberToObject(pgo, "page", pnum);
            cJSON_AddNumberToObject(pgo, "char_start", (double)p_cs);
            cJSON_AddNumberToObject(pgo, "char_end", (double)p_ce);
            cJSON_AddNumberToObject(pgo, "eligible_words", (double)p_elig);
            cJSON_AddNumberToObject(pgo, "exact_matched_words", (double)p_exact);
            cJSON_AddNumberToObject(pgo, "modified_matched_words", (double)p_mod);
            cJSON_AddNumberToObject(pgo, "matched_words", (double)p_matched);
            cJSON_AddNumberToObject(pgo, "similarity_percent", p_pct);
            if (primary_pid) cJSON_AddStringToObject(pgo, "primary_passage_id", primary_pid);
            else cJSON_AddNullToObject(pgo, "primary_passage_id");
            cJSON_AddStringToObject(pgo, "preview", preview);
            cJSON_AddItemToArray(page_heatmap, pgo);
        }
    }

    /* D. Paragraph-Level Analysis */
    StParaSpan *paras = NULL;
    size_t para_cnt = 0;
    if (query_doc) {
        detect_paragraphs(query_doc, &paras, &para_cnt);
    }

    cJSON *para_arr = cJSON_AddArrayToObject(analytics, "paragraphs");
    size_t tok_cursor = 0;
    for (size_t i = 0; i < para_cnt; i++) {
        size_t cs = paras[i].char_start;
        size_t ce = paras[i].char_end;
        while (tok_cursor < tok_cnt && query_doc->tokens[tok_cursor].char_end <= cs) {
            tok_cursor++;
        }

        size_t p_total_words = 0;
        size_t p_elig_words = 0;
        size_t p_exact = 0;
        size_t p_mod = 0;
        int pg_s = 0, pg_e = 0;
        size_t first_tok = tok_cnt, last_tok = 0;

        size_t t = tok_cursor;
        while (t < tok_cnt && query_doc->tokens[t].char_start < ce) {
            if (first_tok == tok_cnt) first_tok = t;
            last_tok = t;
            p_total_words++;
            if (pg_s == 0) pg_s = query_doc->tokens[t].page;
            pg_e = query_doc->tokens[t].page;
            if (query_doc->tokens[t].eligible) {
                p_elig_words++;
                if (exact_mask[t]) p_exact++;
                else if (approx_mask[t]) p_mod++;
            }
            t++;
        }
        tok_cursor = t;

        size_t p_matched = p_exact + p_mod;
        double p_pct = (p_elig_words > 0) ? round2(((double)p_matched / (double)p_elig_words) * 100.0) : 0.0;

        const char *primary_pid = NULL;
        if (p_matched > 0 && first_tok < tok_cnt) {
            for (size_t p = 0; p < pview_count; p++) {
                if (pviews[p].query_end_token > first_tok && pviews[p].query_start_token <= last_tok) {
                    primary_pid = pviews[p].passage_id;
                    break;
                }
            }
        }

        char preview[160];
        make_preview(query_doc->full_text, cs, ce, preview, sizeof(preview));

        cJSON *po = cJSON_CreateObject();
        cJSON_AddNumberToObject(po, "paragraph_number", (double)(i + 1));
        cJSON_AddNumberToObject(po, "char_start", (double)cs);
        cJSON_AddNumberToObject(po, "char_end", (double)ce);
        cJSON_AddNumberToObject(po, "page_start", pg_s > 0 ? pg_s : 1);
        cJSON_AddNumberToObject(po, "page_end", pg_e > 0 ? pg_e : 1);
        cJSON_AddNumberToObject(po, "total_words", (double)p_total_words);
        cJSON_AddNumberToObject(po, "eligible_words", (double)p_elig_words);
        cJSON_AddNumberToObject(po, "exact_matched_words", (double)p_exact);
        cJSON_AddNumberToObject(po, "modified_matched_words", (double)p_mod);
        cJSON_AddNumberToObject(po, "matched_words", (double)p_matched);
        cJSON_AddNumberToObject(po, "similarity_percent", p_pct);
        if (primary_pid) cJSON_AddStringToObject(po, "primary_passage_id", primary_pid);
        else cJSON_AddNullToObject(po, "primary_passage_id");
        cJSON_AddStringToObject(po, "preview", preview);
        cJSON_AddItemToArray(para_arr, po);
    }
    free(paras);

    /* E. Document Content Analytics (using C hash table + explicit Merge Sort) */
    size_t char_cnt = 0, char_no_ws = 0;
    if (query_doc && query_doc->full_text) {
        count_utf8_characters(query_doc->full_text, query_doc->full_text_len, &char_cnt, &char_no_ws);
    }
    size_t sentence_cnt = (query_doc && query_doc->full_text)
                              ? count_sentences(query_doc->full_text, query_doc->full_text_len, tok_cnt)
                              : 0;

    StWordFreqEntry *all_freq = NULL;
    size_t all_freq_cnt = 0;
    size_t unique_words = 0;
    st_count_word_frequencies(
        query_doc ? query_doc->tokens : NULL,
        tok_cnt,
        false,
        1,
        15,
        &all_freq,
        &all_freq_cnt,
        &unique_words
    );

    StWordFreqEntry *kw_freq = NULL;
    size_t kw_freq_cnt = 0;
    st_count_word_frequencies(
        query_doc ? query_doc->tokens : NULL,
        tok_cnt,
        true,
        3,
        15,
        &kw_freq,
        &kw_freq_cnt,
        NULL
    );

    double avg_sent_len = (sentence_cnt > 0) ? round2((double)tok_cnt / (double)sentence_cnt) : 0.0;
    double vocab_div = (tok_cnt > 0) ? round4((double)unique_words / (double)tok_cnt) : 0.0;

    /* Longest verified matching passage */
    const StPassageView *longest = NULL;
    for (size_t p = 0; p < pview_count; p++) {
        if (!longest || pviews[p].matched_token_count > longest->matched_token_count) {
            longest = &pviews[p];
        }
    }

    cJSON *doc_stats = cJSON_AddObjectToObject(analytics, "document_analytics");
    cJSON_AddNumberToObject(doc_stats, "total_word_count", (double)tok_cnt);
    cJSON_AddNumberToObject(doc_stats, "eligible_word_count", (double)elig_cnt);
    cJSON_AddNumberToObject(doc_stats, "character_count", (double)char_cnt);
    cJSON_AddNumberToObject(doc_stats, "character_count_no_spaces", (double)char_no_ws);
    cJSON_AddNumberToObject(doc_stats, "sentence_count", (double)sentence_cnt);
    cJSON_AddNumberToObject(doc_stats, "paragraph_count", (double)para_cnt);
    cJSON_AddNumberToObject(doc_stats, "unique_word_count", (double)unique_words);
    cJSON_AddNumberToObject(doc_stats, "average_sentence_length", avg_sent_len);
    cJSON_AddNumberToObject(doc_stats, "vocabulary_diversity", vocab_div);
    cJSON_AddNumberToObject(doc_stats, "vocabulary_diversity_percent", round2(vocab_div * 100.0));
    cJSON_AddNumberToObject(doc_stats, "distinct_matching_sources", (double)src_count);

    cJSON *mf_arr = cJSON_AddArrayToObject(doc_stats, "most_frequent_words");
    for (size_t i = 0; i < all_freq_cnt; i++) {
        cJSON *o = cJSON_CreateObject();
        cJSON_AddStringToObject(o, "word", all_freq[i].word);
        cJSON_AddNumberToObject(o, "count", (double)all_freq[i].count);
        cJSON_AddNumberToObject(o, "percent", all_freq[i].percent);
        cJSON_AddItemToArray(mf_arr, o);
    }
    st_word_freq_free(all_freq, all_freq_cnt);

    cJSON *kw_arr = cJSON_AddArrayToObject(doc_stats, "top_keywords");
    for (size_t i = 0; i < kw_freq_cnt; i++) {
        cJSON *o = cJSON_CreateObject();
        cJSON_AddStringToObject(o, "word", kw_freq[i].word);
        cJSON_AddNumberToObject(o, "count", (double)kw_freq[i].count);
        cJSON_AddNumberToObject(o, "percent", kw_freq[i].percent);
        cJSON_AddItemToArray(kw_arr, o);
    }
    st_word_freq_free(kw_freq, kw_freq_cnt);

    if (longest) {
        cJSON *lp = cJSON_AddObjectToObject(doc_stats, "longest_verified_passage");
        cJSON_AddStringToObject(lp, "passage_id", longest->passage_id);
        cJSON_AddStringToObject(lp, "match_type", longest->is_exact ? "exact" : "potential_modified");
        cJSON_AddNumberToObject(lp, "matched_words", (double)longest->matched_token_count);
        cJSON_AddStringToObject(lp, "doc_id", longest->doc_id);
        cJSON_AddStringToObject(lp, "paper_title", longest->paper_title);
        cJSON_AddNumberToObject(lp, "query_page_start", longest->query_page_start);
        cJSON_AddStringToObject(lp, "query_excerpt", longest->query_excerpt ? longest->query_excerpt : "");
    } else {
        cJSON_AddNullToObject(doc_stats, "longest_verified_passage");
    }

    return analytics;
}

cJSON *st_build_report_analytics_json(
    const StTokenizedDoc *query_doc,
    const StSimilarityResult *analysis,
    const cJSON *ranked_sources_json,
    const cJSON *passages_json
) {
    if (!query_doc || !analysis) return NULL;
    size_t tok_cnt = query_doc->token_count;

    unsigned char *exact_mask = (tok_cnt > 0) ? (unsigned char *)calloc(tok_cnt, 1) : NULL;
    unsigned char *approx_mask = (tok_cnt > 0) ? (unsigned char *)calloc(tok_cnt, 1) : NULL;

    for (size_t i = 0; i < analysis->merged_exact_count; i++) {
        size_t s = analysis->merged_exact_intervals[i].start;
        size_t e = analysis->merged_exact_intervals[i].end;
        if (e > tok_cnt) e = tok_cnt;
        for (size_t t = s; t < e; t++) {
            if (query_doc->tokens[t].eligible) exact_mask[t] = 1;
        }
    }
    for (size_t i = 0; i < analysis->additional_approx_count; i++) {
        size_t s = analysis->additional_approx_intervals[i].start;
        size_t e = analysis->additional_approx_intervals[i].end;
        if (e > tok_cnt) e = tok_cnt;
        for (size_t t = s; t < e; t++) {
            if (query_doc->tokens[t].eligible && !exact_mask[t]) approx_mask[t] = 1;
        }
    }

    int pcount = cJSON_IsArray(passages_json) ? cJSON_GetArraySize(passages_json) : 0;
    StPassageView *pviews = (pcount > 0) ? (StPassageView *)calloc((size_t)pcount, sizeof(StPassageView)) : NULL;
    for (int i = 0; i < pcount; i++) {
        const cJSON *po = cJSON_GetArrayItem(passages_json, i);
        pviews[i].passage_id = json_str(po, "passage_id", "");
        pviews[i].doc_id = json_str(po, "doc_id", "");
        pviews[i].paper_title = json_str(po, "paper_title", "");
        pviews[i].is_exact = strcmp(json_str(po, "match_type", "exact"), "exact") == 0;
        pviews[i].query_start_token = (size_t)json_num(po, "query_start_token");
        pviews[i].query_end_token = (size_t)json_num(po, "query_end_token");
        pviews[i].query_char_start = (size_t)json_num(po, "query_char_start");
        pviews[i].query_char_end = (size_t)json_num(po, "query_char_end");
        pviews[i].query_page_start = (int)json_num(po, "query_page_start");
        pviews[i].matched_token_count = (size_t)json_num(po, "matched_token_count");
        if ((size_t)i < analysis->all_passage_count) {
            pviews[i].aligned_query_positions = analysis->all_passages[i].aligned_query_positions;
            pviews[i].aligned_count = analysis->all_passages[i].aligned_count;
        }
        pviews[i].query_excerpt = json_str(po, "query_excerpt", "");
    }

    cJSON *res = build_analytics_core(
        query_doc,
        exact_mask,
        approx_mask,
        analysis->unique_exact_matched_tokens,
        analysis->unique_additional_approx_tokens,
        ranked_sources_json,
        pviews,
        (size_t)pcount
    );

    free(pviews);
    free(exact_mask);
    free(approx_mask);
    return res;
}

cJSON *st_build_analytics_from_saved_report(const cJSON *report_json) {
    if (!report_json || !cJSON_IsObject(report_json)) return NULL;

    const char *sub_text = json_str(report_json, "submitted_text", "");
    size_t sub_len = strlen(sub_text);
    const cJSON *excl = cJSON_GetObjectItemCaseSensitive(report_json, "exclusions");
    bool ex_bib = excl && cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(excl, "exclude_bibliography"));
    bool ex_quo = excl && cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(excl, "exclude_quotes"));

    const cJSON *ps_arr = cJSON_GetObjectItemCaseSensitive(report_json, "page_spans");
    int ps_cnt = cJSON_IsArray(ps_arr) ? cJSON_GetArraySize(ps_arr) : 0;
    StPageSpan *spans = NULL;
    if (ps_cnt > 0) {
        spans = (StPageSpan *)calloc((size_t)ps_cnt, sizeof(StPageSpan));
        for (int i = 0; i < ps_cnt; i++) {
            const cJSON *it = cJSON_GetArrayItem(ps_arr, i);
            spans[i].page_number = (int)json_num(it, "page");
            spans[i].char_start = (size_t)json_num(it, "char_start");
            spans[i].char_end = (size_t)json_num(it, "char_end");
        }
    }

    StTokenizedDoc qdoc;
    memset(&qdoc, 0, sizeof(qdoc));
    if (spans && ps_cnt > 0) {
        st_tokenize_canonical(sub_text, sub_len, spans, (size_t)ps_cnt, "saved_report", ex_bib, ex_quo, &qdoc);
    } else {
        st_tokenize_text(sub_text, "saved_report", ex_bib, ex_quo, &qdoc);
    }
    free(spans);

    size_t tok_cnt = qdoc.token_count;
    unsigned char *exact_mask = (tok_cnt > 0) ? (unsigned char *)calloc(tok_cnt, 1) : NULL;
    unsigned char *approx_mask = (tok_cnt > 0) ? (unsigned char *)calloc(tok_cnt, 1) : NULL;

    const cJSON *metrics = cJSON_GetObjectItemCaseSensitive(report_json, "algorithm_metrics");
    const cJSON *me_arr = metrics ? cJSON_GetObjectItemCaseSensitive(metrics, "merged_exact_intervals") : NULL;
    const cJSON *aa_arr = metrics ? cJSON_GetObjectItemCaseSensitive(metrics, "additional_approx_intervals") : NULL;

    size_t u_exact = 0, u_approx = 0;
    if (cJSON_IsArray(me_arr) && exact_mask) {
        int n = cJSON_GetArraySize(me_arr);
        for (int i = 0; i < n; i++) {
            const cJSON *iv = cJSON_GetArrayItem(me_arr, i);
            size_t s = (size_t)json_num(iv, "start");
            size_t e = (size_t)json_num(iv, "end");
            if (e > tok_cnt) e = tok_cnt;
            for (size_t t = s; t < e; t++) {
                if (qdoc.tokens[t].eligible && !exact_mask[t]) {
                    exact_mask[t] = 1;
                    u_exact++;
                }
            }
        }
    }
    if (cJSON_IsArray(aa_arr) && approx_mask && exact_mask) {
        int n = cJSON_GetArraySize(aa_arr);
        for (int i = 0; i < n; i++) {
            const cJSON *iv = cJSON_GetArrayItem(aa_arr, i);
            size_t s = (size_t)json_num(iv, "start");
            size_t e = (size_t)json_num(iv, "end");
            if (e > tok_cnt) e = tok_cnt;
            for (size_t t = s; t < e; t++) {
                if (qdoc.tokens[t].eligible && !exact_mask[t] && !approx_mask[t]) {
                    approx_mask[t] = 1;
                    u_approx++;
                }
            }
        }
    }

    const cJSON *summary = cJSON_GetObjectItemCaseSensitive(report_json, "summary");
    if (summary) {
        size_t sum_e = (size_t)json_num(summary, "unique_exact_matched_tokens");
        size_t sum_a = (size_t)json_num(summary, "unique_additional_approx_tokens");
        if (sum_e > 0 || u_exact == 0) u_exact = sum_e;
        if (sum_a > 0 || u_approx == 0) u_approx = sum_a;
    }

    const cJSON *ranked_sources = cJSON_GetObjectItemCaseSensitive(report_json, "ranked_sources");
    const cJSON *passages = cJSON_GetObjectItemCaseSensitive(report_json, "passages");
    int pcount = cJSON_IsArray(passages) ? cJSON_GetArraySize(passages) : 0;
    StPassageView *pviews = (pcount > 0) ? (StPassageView *)calloc((size_t)pcount, sizeof(StPassageView)) : NULL;
    for (int i = 0; i < pcount; i++) {
        const cJSON *po = cJSON_GetArrayItem(passages, i);
        pviews[i].passage_id = json_str(po, "passage_id", "");
        pviews[i].doc_id = json_str(po, "doc_id", "");
        pviews[i].paper_title = json_str(po, "paper_title", "");
        pviews[i].is_exact = strcmp(json_str(po, "match_type", "exact"), "exact") == 0;
        pviews[i].query_start_token = (size_t)json_num(po, "query_start_token");
        pviews[i].query_end_token = (size_t)json_num(po, "query_end_token");
        pviews[i].query_char_start = (size_t)json_num(po, "query_char_start");
        pviews[i].query_char_end = (size_t)json_num(po, "query_char_end");
        pviews[i].query_page_start = (int)json_num(po, "query_page_start");
        pviews[i].matched_token_count = (size_t)json_num(po, "matched_token_count");
        pviews[i].query_excerpt = json_str(po, "query_excerpt", "");
    }

    cJSON *res = build_analytics_core(
        &qdoc,
        exact_mask,
        approx_mask,
        u_exact,
        u_approx,
        ranked_sources,
        pviews,
        (size_t)pcount
    );

    free(pviews);
    free(exact_mask);
    free(approx_mask);
    st_tokenized_doc_free(&qdoc);
    return res;
}
