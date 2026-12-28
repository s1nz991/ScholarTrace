#ifndef ST_REFERENCE_EXTRACTOR_H
#define ST_REFERENCE_EXTRACTOR_H

#include <stdbool.h>
#include <stddef.h>

typedef struct {
    int ref_number;
    char *raw_text;
    char *title;
    char *authors;
    char *first_author_surname;
    int has_year;
    int year;
    char *doi;
    char *arxiv_id;
    char *url;
} StExtractedRef;

/* Extract structured bibliography entries from a document's References / Bibliography section.
 * Supports IEEE numbered [1], numeric 1., and author-year styles, including wrapped PDF lines.
 * Caller frees via st_extracted_refs_free().
 */
int st_extract_references(
    const char *full_text,
    size_t text_len,
    StExtractedRef **out_refs,
    size_t *out_count
);

void st_extracted_refs_free(StExtractedRef *refs, size_t count);

/* Compute confidence score in [0.0, 1.0] that a catalog candidate matches an extracted reference.
 * Requires strong title token overlap and accounts for author surname and publication year.
 */
double st_reference_match_confidence(
    const StExtractedRef *ref,
    const char *cand_title,
    const char *cand_authors,
    int cand_has_year,
    int cand_year
);

/* Detect whether a matched passage in full_text[char_start..char_end) has an explicit in-text
 * citation pointing to the matched source (by reference number, author surname, or nearby bracket).
 * Returns true if properly cited, and writes the matched citation marker into out_marker.
 */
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
);

#endif /* ST_REFERENCE_EXTRACTOR_H */
