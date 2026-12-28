#ifndef ST_TOKENIZER_H
#define ST_TOKENIZER_H

#include "st_types.h"

typedef struct {
    int page_number;
    const char *text;
    size_t text_len;
} StPageInput;

/* Tokenize multi-page document while tracking exact char offsets and 1-based page numbers. */
int st_tokenize_pages(
    const StPageInput *pages,
    size_t page_count,
    const char *doc_id,
    bool exclude_bibliography,
    bool exclude_quotes,
    StTokenizedDoc *out_doc
);

/* Tokenize single-page text (pasted prose or TXT). */
int st_tokenize_text(
    const char *text,
    const char *doc_id,
    bool exclude_bibliography,
    bool exclude_quotes,
    StTokenizedDoc *out_doc
);

/* Reconstruct tokenized document from persisted canonical full_text and page_spans. */
int st_tokenize_canonical(
    const char *full_text,
    size_t full_text_len,
    const StPageSpan *page_spans,
    size_t page_count,
    const char *doc_id,
    bool exclude_bibliography,
    bool exclude_quotes,
    StTokenizedDoc *out_doc
);

/* Detect bibliography byte range [out_start, out_end) while preserving any trailing Appendix section.
 * Returns true if a bibliography heading was found. */
bool st_detect_bibliography_span(
    const char *text,
    size_t len,
    size_t *out_start,
    size_t *out_end
);

void st_tokenized_doc_free(StTokenizedDoc *doc);

#endif /* ST_TOKENIZER_H */
