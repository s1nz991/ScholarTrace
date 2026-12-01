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
    size_t extracted_tokens;
    double retrieve_ms;
    double index_ms;
} StRetrieveOutcome;

/* Validate whether downloaded bytes + Content-Type represent legal extractable full text
 * (PDF magic bytes "%PDF-", Europe PMC JATS XML "<article", or genuine text/plain —
 * strictly rejects HTML paywalls/login pages).
 * Returns "pdf", "xml", "txt", or NULL if rejected.
 */
const char *st_detect_valid_fulltext_format(
    const unsigned char *bytes,
    size_t len,
    const char *content_type
);

/* Extract clean readable full text from JATS XML (Europe PMC fullTextXML) in pure C.
 * Caller frees returned string. Returns NULL if XML contains no article body text.
 */
char *st_extract_jats_xml_text(const char *xml, size_t xml_len, size_t *out_len);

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

/* Extended retriever for bulk importer supporting subject tagging, bulk disk budget override,
 * optional raw file retention, and minimum word count verification (rejecting stub PDFs).
 */
int st_retrieve_and_index_paper_ex(
    StRepository *repo,
    const StDiscoveredPaper *candidate,
    const char *subject_tag,
    int max_disk_mb_override,
    bool keep_raw_file,
    size_t min_word_count,
    int timeout_sec,
    const volatile int *cancel_flag,
    StRetrieveOutcome *out_outcome
);

#endif /* ST_FULLTEXT_RETRIEVER_H */
