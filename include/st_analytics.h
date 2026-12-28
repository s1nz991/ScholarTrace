#ifndef ST_ANALYTICS_H
#define ST_ANALYTICS_H

#include "st_similarity.h"
#include "st_types.h"
#include "cJSON.h"

#include <stdbool.h>
#include <stddef.h>

typedef struct {
    char *word;
    size_t count;
    double percent;
} StWordFreqEntry;

/* Case-insensitive stop-word lookup using sorted static table + binary search (O(log S)). */
bool st_is_stop_word(const char *normalized_word);

/* Returns true iff word has >= 2 chars, at least one letter, is not purely numeric, and is not a stop word. */
bool st_is_meaningful_word(const char *word);

/* Returns true iff a short matched span is purely common academic boilerplate / generic phrasing
 * (e.g. "in this paper we propose", "the remainder of this paper is organized as follows"). */
bool st_is_common_academic_phrase_range(const StToken *tokens, size_t start, size_t end);
bool st_is_common_academic_phrase_indices(const StToken *tokens, size_t token_count, const size_t *indices, size_t index_count);

/* Count distinct meaningful non-stop words in tokens[start..end). Optionally outputs total meaningful count. */
size_t st_count_distinct_meaningful_range(
    const StToken *tokens,
    size_t start,
    size_t end,
    size_t *out_total_meaningful
);

/* Count distinct meaningful non-stop words across arbitrary token indices. Optionally outputs total meaningful count. */
size_t st_count_distinct_meaningful_indices(
    const StToken *tokens,
    size_t token_count,
    const size_t *indices,
    size_t index_count,
    size_t *out_total_meaningful
);

/* Count normalized word frequencies using a custom separate-chaining hash table,
 * then sort descending by count (tie-breaking lexicographically) via st_merge_sort.
 * If exclude_stop_words is true, omits stop words, tokens shorter than min_len,
 * and purely numeric tokens.
 * Caller owns *out_entries and must free via st_word_freq_free.
 */
int st_count_word_frequencies(
    const StToken *tokens,
    size_t token_count,
    bool exclude_stop_words,
    size_t min_len,
    size_t top_n,
    StWordFreqEntry **out_entries,
    size_t *out_count,
    size_t *out_unique_total
);

void st_word_freq_free(StWordFreqEntry *entries, size_t count);

/* Build complete report analytics JSON object from live tokenized doc + analysis result.
 * Includes:
 *   - similarity_distribution (exact / modified / unmatched summing to 100%)
 *   - source_contributions (ranked sources + overlap accounting)
 *   - heatmap_segments (positional segments with passage navigation targets)
 *   - paragraphs (actual text offsets + verified matching intervals)
 *   - document_analytics (word/char/sentence/paragraph/unique/diversity/keywords/longest passage)
 * Caller owns returned cJSON* and must free with cJSON_Delete.
 */
cJSON *st_build_report_analytics_json(
    const StTokenizedDoc *query_doc,
    const StSimilarityResult *analysis,
    const cJSON *ranked_sources_json,
    const cJSON *passages_json
);

/* Hydrate/compute analytics JSON for an existing saved report JSON (backward compatibility
 * for reports persisted before ScholarTrace V2). Returns newly allocated cJSON* or NULL.
 */
cJSON *st_build_analytics_from_saved_report(const cJSON *report_json);

#endif /* ST_ANALYTICS_H */
