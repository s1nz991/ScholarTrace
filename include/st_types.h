#ifndef ST_TYPES_H
#define ST_TYPES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define ST_DEFAULT_K 5
#define ST_DEFAULT_W 4
#define ST_DEFAULT_MIN_PASSAGE_LEN 8
#define ST_DEFAULT_MIN_DISTINCT_MEANINGFUL_WORDS 4
#define ST_DEFAULT_MAX_LCS_WINDOW 120
#define ST_DEFAULT_MIN_LCS_PASSAGE_LEN 12
#define ST_DEFAULT_MIN_LCS_RATIO 0.80
#define ST_DEFAULT_MIN_LCS_DISTINCT_MEANINGFUL_WORDS 5
#define ST_DEFAULT_MIN_LCS_MEANINGFUL_WORDS 6

/* 61-bit Mersenne prime: 2^61 - 1 = 2305843009213693951 (fits in signed 64-bit SQLite INTEGER) */
#define ST_HASH_MOD ((UINT64_C(1) << 61) - UINT64_C(1))
#define ST_WORD_BASE UINT64_C(131)
#define ST_KGRAM_BASE UINT64_C(1000003)

#define ST_MAX_POSTINGS_PER_DOC_FP 25
#define ST_MAX_TOTAL_POSTINGS_PER_FP 1000
#define ST_MAX_DOC_FREQ_RATIO 0.85
#define ST_MIN_DOCS_FOR_DF_FILTER 10

typedef enum {
    ST_EXCLUSION_NONE = 0,
    ST_EXCLUSION_BIBLIOGRAPHY = 1,
    ST_EXCLUSION_QUOTE = 2
} StExclusionReason;

typedef enum {
    ST_MATCH_EXACT = 0,
    ST_MATCH_MODIFIED = 1
} StMatchType;

typedef struct {
    int page_number;
    size_t char_start;
    size_t char_end;
} StPageSpan;

typedef struct {
    char *normalized;
    char *original;
    size_t index;
    size_t char_start;
    size_t char_end;
    int page;
    bool eligible;
    StExclusionReason exclusion_reason;
} StToken;

typedef struct {
    char *doc_id;
    char *full_text;
    size_t full_text_len;
    StPageSpan *page_spans;
    size_t page_count;
    StToken *tokens;
    size_t token_count;
    size_t eligible_token_count;
    size_t excluded_bib_count;
    size_t excluded_quote_count;
    bool exclude_bibliography;
    bool exclude_quotes;
} StTokenizedDoc;

typedef struct {
    size_t position;
    uint64_t hash_value;
} StKGramHash;

typedef struct {
    uint64_t hash_value;
    size_t position;
} StFingerprint;

typedef struct {
    size_t window_index;
    size_t start_kgram_pos;
    size_t end_kgram_pos;
    size_t selected_position;
    uint64_t selected_hash;
    bool newly_emitted;
} StWinnowStep;

typedef struct {
    size_t start; /* inclusive token index */
    size_t end;   /* exclusive token index */
} StInterval;

typedef struct {
    int k;
    int w;
    int min_passage_length;
    bool enable_lcs;
    int max_lcs_window;
    double min_lcs_ratio;
    bool exclude_bibliography;
    bool exclude_quotes;
    bool exclude_insignificant_matches;
    int min_distinct_meaningful_words;
    int min_modified_passage_length;
} StAnalysisConfig;

static inline StAnalysisConfig st_default_config(void) {
    StAnalysisConfig cfg;
    cfg.k = ST_DEFAULT_K;
    cfg.w = ST_DEFAULT_W;
    cfg.min_passage_length = ST_DEFAULT_MIN_PASSAGE_LEN;
    cfg.enable_lcs = true;
    cfg.max_lcs_window = ST_DEFAULT_MAX_LCS_WINDOW;
    cfg.min_lcs_ratio = ST_DEFAULT_MIN_LCS_RATIO;
    cfg.exclude_bibliography = false;
    cfg.exclude_quotes = false;
    cfg.exclude_insignificant_matches = true;
    cfg.min_distinct_meaningful_words = ST_DEFAULT_MIN_DISTINCT_MEANINGFUL_WORDS;
    cfg.min_modified_passage_length = ST_DEFAULT_MIN_LCS_PASSAGE_LEN;
    return cfg;
}

/* Portable strdup helper for strict ISO C17 */
char *st_strdup(const char *s);
char *st_strndup(const char *s, size_t n);

#endif /* ST_TYPES_H */
