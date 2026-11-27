#ifndef ST_DOC_PARSER_H
#define ST_DOC_PARSER_H

#include "st_tokenizer.h"

#include <stddef.h>

#define ST_MAX_FILE_SIZE_BYTES (25U * 1024U * 1024U)

typedef struct {
    char **page_texts;
    size_t *page_lens;
    int *page_numbers;
    size_t page_count;
    char file_format[16];
    char *extracted_title;
} StParsedDoc;

void st_parsed_doc_free(StParsedDoc *doc);

/* Sanitize a filename to prevent directory traversal or control-char injection. */
void st_sanitize_filename(const char *raw_name, char *out_buf, size_t out_sz);

/* Parse in-memory bytes for PDF (via secure fork+execvp pdftotext), DOCX (pure-C miniz), or TXT. */
int st_parse_uploaded_bytes(
    const char *filename,
    const unsigned char *bytes,
    size_t len,
    StParsedDoc *out_doc,
    char *err_buf,
    size_t err_sz
);

/* Parse a local file on disk (.pdf, .docx, .txt). */
int st_parse_file(
    const char *filepath,
    StParsedDoc *out_doc,
    char *err_buf,
    size_t err_sz
);

/* Wrap pasted plain text as a 1-page StParsedDoc. */
int st_parse_plain_text(
    const char *text,
    size_t len,
    StParsedDoc *out_doc,
    char *err_buf,
    size_t err_sz
);

/* Convert StParsedDoc into a StTokenizedDoc. */
int st_tokenize_parsed_doc(
    const StParsedDoc *parsed,
    const char *doc_id,
    bool exclude_bibliography,
    bool exclude_quotes,
    StTokenizedDoc *out_tok
);

#endif /* ST_DOC_PARSER_H */
