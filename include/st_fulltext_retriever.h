#ifndef ST_FULLTEXT_RETRIEVER_H
#define ST_FULLTEXT_RETRIEVER_H

#include "st_academic_search.h"
#include "st_repository.h"

#include <stdbool.h>
#include <stddef.h>

typedef struct {
    bool success;
    bool was_already_indexed;
    bool full_text_unavailable;
    bool cancelled;
    bool timed_out;
    char indexing_status[32]; /* indexed | full_text_unavailable | import_failed */
    char paper_id[64];
    char resolved_pdf_url[1024];
    char message[256];
} StRetrieveOutcome;

/* Validate whether downloaded bytes + Content-Type represent legal extractable full text
 * (PDF magic bytes "%PDF-" or genuine text/plain — rejects HTML paywalls/login pages).
 * Returns "pdf", "txt", or NULL if rejected.
 */
const char *st_detect_valid_fulltext_format(
    const unsigned char *bytes,
    size_t len,
    const char *content_type
);

/* Retrieve legally accessible open-access full text for a discovered paper, extract its text,
 * deduplicate by DOI / provider ID / SHA-256 content checksum, and incrementally index it
 * into the local SQLite repository + live C17 inverted index (without full index rebuild).
 */
int st_retrieve_and_index_paper(
    StRepository *repo,
    const StDiscoveredPaper *candidate,
    int timeout_sec,
    const volatile int *cancel_flag,
    StRetrieveOutcome *out_outcome
);

#endif /* ST_FULLTEXT_RETRIEVER_H */
