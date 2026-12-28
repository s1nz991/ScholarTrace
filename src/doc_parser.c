#define _POSIX_C_SOURCE 200809L

#include "st_doc_parser.h"
#include "st_platform.h"
#include "miniz.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#define MIN_ALNUM_CHARS 10

static void set_err(char *buf, size_t sz, const char *msg) {
    if (buf && sz > 0) {
        snprintf(buf, sz, "%s", msg ? msg : "Document parse error");
    }
}

static size_t count_alnum(const char *s, size_t len) {
    size_t c = 0;
    for (size_t i = 0; i < len; i++) {
        if (isalnum((unsigned char)s[i])) c++;
    }
    return c;
}

void st_parsed_doc_free(StParsedDoc *doc) {
    if (!doc) return;
    if (doc->page_texts) {
        for (size_t i = 0; i < doc->page_count; i++) {
            free(doc->page_texts[i]);
        }
        free(doc->page_texts);
    }
    free(doc->page_lens);
    free(doc->page_numbers);
    free(doc->extracted_title);
    memset(doc, 0, sizeof(*doc));
}

void st_sanitize_filename(const char *raw_name, char *out_buf, size_t out_sz) {
    if (!out_buf || out_sz == 0) return;
    if (!raw_name || !*raw_name) {
        snprintf(out_buf, out_sz, "document.txt");
        return;
    }
    /* Strip directory components (both / and \) */
    const char *base = raw_name;
    for (const char *p = raw_name; *p; p++) {
        if (*p == '/' || *p == '\\') base = p + 1;
    }
    while (*base == '.') base++;

    size_t w = 0;
    for (const char *p = base; *p && w + 1 < out_sz && w < 180; p++) {
        unsigned char c = (unsigned char)*p;
        if (isalnum(c) || c == '.' || c == '_' || c == '-') {
            out_buf[w++] = (char)c;
        } else {
            out_buf[w++] = '_';
        }
    }
    if (w == 0) {
        snprintf(out_buf, out_sz, "document.txt");
    } else {
        out_buf[w] = '\0';
    }
}

static const char *get_extension_lower(const char *filename, char *ext_buf, size_t ext_sz) {
    ext_buf[0] = '\0';
    const char *dot = strrchr(filename, '.');
    if (!dot || dot[1] == '\0') return ext_buf;
    size_t i = 0;
    for (const char *p = dot + 1; *p && i + 1 < ext_sz; p++) {
        ext_buf[i++] = (char)tolower((unsigned char)*p);
    }
    ext_buf[i] = '\0';
    return ext_buf;
}

static int add_page(StParsedDoc *doc, int page_num, const char *text, size_t len) {
    size_t n = doc->page_count;
    char **nt = (char **)realloc(doc->page_texts, (n + 1) * sizeof(char *));
    size_t *nl = (size_t *)realloc(doc->page_lens, (n + 1) * sizeof(size_t));
    int *np = (int *)realloc(doc->page_numbers, (n + 1) * sizeof(int));
    if (!nt || !nl || !np) {
        if (nt) doc->page_texts = nt;
        if (nl) doc->page_lens = nl;
        if (np) doc->page_numbers = np;
        return -1;
    }
    doc->page_texts = nt;
    doc->page_lens = nl;
    doc->page_numbers = np;
    doc->page_texts[n] = st_strndup(text ? text : "", len);
    if (!doc->page_texts[n]) return -1;
    doc->page_lens[n] = len;
    doc->page_numbers[n] = page_num;
    doc->page_count = n + 1;
    return 0;
}

#ifndef _WIN32
/* Read all bytes from a file descriptor into a heap buffer. */
static char *read_all_fd(int fd, size_t *out_len) {
    size_t cap = 8192;
    size_t len = 0;
    char *buf = (char *)malloc(cap);
    if (!buf) return NULL;

    for (;;) {
        if (len + 4096 >= cap) {
            cap *= 2;
            char *grown = (char *)realloc(buf, cap);
            if (!grown) {
                free(buf);
                return NULL;
            }
            buf = grown;
        }
        ssize_t r = read(fd, buf + len, cap - len - 1);
        if (r < 0) {
            if (errno == EINTR) continue;
            free(buf);
            return NULL;
        }
        if (r == 0) break;
        len += (size_t)r;
    }
    buf[len] = '\0';
    if (out_len) *out_len = len;
    return buf;
}
#else
static char *read_file_text_heap(const char *path, size_t *out_len) {
    if (out_len) *out_len = 0;
    FILE *fp = fopen(path, "rb");
    if (!fp) return NULL;
    if (fseek(fp, 0, SEEK_END) != 0) { fclose(fp); return NULL; }
    long sz = ftell(fp);
    if (sz < 0) { fclose(fp); return NULL; }
    rewind(fp);
    char *buf = (char *)malloc((size_t)sz + 1);
    if (!buf) { fclose(fp); return NULL; }
    size_t nr = (sz > 0) ? fread(buf, 1, (size_t)sz, fp) : 0;
    fclose(fp);
    buf[nr] = '\0';
    if (out_len) *out_len = nr;
    return buf;
}

static void resolve_win_pdftotext(char *out_buf, size_t out_sz) {
    struct stat st;
    const char *env_bin = getenv("SCHOLARTRACE_PDFTOTEXT");
    if (env_bin && *env_bin && stat(env_bin, &st) == 0) {
        snprintf(out_buf, out_sz, "%s", env_bin);
        return;
    }
    const char *candidates[] = {
        ".tools\\poppler\\Library\\bin\\pdftotext.exe",
        ".tools\\poppler\\bin\\pdftotext.exe",
        NULL
    };
    for (int i = 0; candidates[i]; i++) {
        if (stat(candidates[i], &st) == 0) {
            snprintf(out_buf, out_sz, "%s", candidates[i]);
            return;
        }
    }
    snprintf(out_buf, out_sz, "pdftotext.exe");
}

static void resolve_win_python(char *out_buf, size_t out_sz) {
    struct stat st;
    const char *env_py = getenv("SCHOLARTRACE_PYTHON");
    if (env_py && *env_py && stat(env_py, &st) == 0) {
        snprintf(out_buf, out_sz, "%s", env_py);
        return;
    }
    if (stat(".semantic-venv\\Scripts\\python.exe", &st) == 0) {
        snprintf(out_buf, out_sz, ".semantic-venv\\Scripts\\python.exe");
        return;
    }
    snprintf(out_buf, out_sz, "python.exe");
}
#endif

static bool has_pdf_header(const unsigned char *bytes, size_t len) {
    size_t lim = (len < 1024) ? len : 1024;
    if (lim < 5) return false;
    for (size_t i = 0; i + 5 <= lim; i++) {
        if (memcmp(bytes + i, "%PDF-", 5) == 0) return true;
    }
    return false;
}

/* Securely invoke Poppler `pdftotext` via fork() + execvp() (zero shell invocation).
 * Preserves form-feed (\f) page separators so every token maps to its true 1-based PDF page.
 */
static int parse_pdf_bytes(
    const unsigned char *bytes,
    size_t len,
    StParsedDoc *out_doc,
    char *err_buf,
    size_t err_sz
) {
    if (!has_pdf_header(bytes, len)) {
        set_err(err_buf, err_sz, "Invalid or malformed PDF file (missing %PDF- header).");
        return -1;
    }

    size_t text_len = 0;
    char *extracted = NULL;
    char *stderr_text = NULL;
    int code = -1;

#ifdef _WIN32
    char tmp_path[MAX_PATH], out_path[MAX_PATH], err_path[MAX_PATH];
    if (st_create_temp_file("stp", tmp_path, sizeof(tmp_path)) != 0 ||
        st_create_temp_file("sto", out_path, sizeof(out_path)) != 0 ||
        st_create_temp_file("ste", err_path, sizeof(err_path)) != 0) {
        set_err(err_buf, err_sz, "Failed to create temporary files for PDF extraction.");
        return -1;
    }
    FILE *tfp = fopen(tmp_path, "wb");
    if (!tfp || fwrite(bytes, 1, len, tfp) != len) {
        if (tfp) fclose(tfp);
        remove(tmp_path); remove(out_path); remove(err_path);
        set_err(err_buf, err_sz, "Failed writing temporary PDF file.");
        return -1;
    }
    fclose(tfp);

    char pdftotext_bin[512];
    resolve_win_pdftotext(pdftotext_bin, sizeof(pdftotext_bin));
    const char *p_argv[] = { pdftotext_bin, "-enc", "UTF-8", "-eol", "unix", tmp_path, out_path, NULL };
    bool timed_out = false, cancelled = false;
    int prc = st_win32_run_process(p_argv, NULL, err_path, 45, NULL, &code, &timed_out, &cancelled);

    /* Automatic Python pypdf fallback if Poppler pdftotext is not installed on Windows */
    if (prc != 0 && code == 127) {
        struct stat sst;
        if (stat("scripts/pdf_extract_fallback.py", &sst) == 0) {
            char py_bin[512];
            resolve_win_python(py_bin, sizeof(py_bin));
            const char *py_argv[] = { py_bin, "scripts/pdf_extract_fallback.py", tmp_path, out_path, NULL };
            prc = st_win32_run_process(py_argv, NULL, err_path, 45, NULL, &code, &timed_out, &cancelled);
        }
    }

    size_t stderr_len = 0;
    stderr_text = read_file_text_heap(err_path, &stderr_len);
    if (prc == 0 && code == 0) {
        extracted = read_file_text_heap(out_path, &text_len);
    }
    remove(tmp_path);
    remove(out_path);
    remove(err_path);

    if (prc != 0 || code != 0) {
        if (code == 127) {
            set_err(err_buf, err_sz,
                    "Poppler 'pdftotext' was not found on PATH (and Python pypdf fallback was unavailable). Run setup-windows.bat.");
        } else if (stderr_text && (strstr(stderr_text, "password") || strstr(stderr_text, "encrypt") ||
                                   strstr(stderr_text, "Encrypted") || strstr(stderr_text, "Incorrect password") || code == 3)) {
            set_err(err_buf, err_sz,
                    "Encrypted or password-protected PDF files are not supported. Please provide an unlocked PDF.");
        } else {
            set_err(err_buf, err_sz, "Malformed or unreadable PDF file (PDF extraction failed).");
        }
        free(extracted);
        free(stderr_text);
        return -1;
    }
    free(stderr_text);
#else
    char tmp_path[512];
    if (st_create_temp_file("scholartrace_pdf", tmp_path, sizeof(tmp_path)) != 0) {
        set_err(err_buf, err_sz, "Failed to create temporary file for PDF extraction.");
        return -1;
    }
    FILE *tfp = fopen(tmp_path, "wb");
    if (!tfp || fwrite(bytes, 1, len, tfp) != len) {
        if (tfp) fclose(tfp);
        unlink(tmp_path);
        set_err(err_buf, err_sz, "Failed writing temporary PDF file.");
        return -1;
    }
    fclose(tfp);

    int out_pipe[2];
    int err_pipe[2];
    if (pipe(out_pipe) != 0) {
        unlink(tmp_path);
        set_err(err_buf, err_sz, "Failed to create pipe for pdftotext.");
        return -1;
    }
    if (pipe(err_pipe) != 0) {
        close(out_pipe[0]);
        close(out_pipe[1]);
        unlink(tmp_path);
        set_err(err_buf, err_sz, "Failed to create stderr pipe for pdftotext.");
        return -1;
    }

    pid_t pid = fork();
    if (pid < 0) {
        close(out_pipe[0]);
        close(out_pipe[1]);
        close(err_pipe[0]);
        close(err_pipe[1]);
        unlink(tmp_path);
        set_err(err_buf, err_sz, "Failed to fork pdftotext subprocess.");
        return -1;
    }

    if (pid == 0) {
        /* Child process: redirect stdout/stderr and execvp pdftotext directly (no shell) */
        close(out_pipe[0]);
        close(err_pipe[0]);
        dup2(out_pipe[1], STDOUT_FILENO);
        dup2(err_pipe[1], STDERR_FILENO);
        close(out_pipe[1]);
        close(err_pipe[1]);

        char *const argv[] = {
            "pdftotext",
            "-enc", "UTF-8",
            "-eol", "unix",
            tmp_path,
            "-",
            NULL
        };
        execvp("pdftotext", argv);
        _exit(127);
    }

    /* Parent process */
    close(out_pipe[1]);
    close(err_pipe[1]);

    extracted = read_all_fd(out_pipe[0], &text_len);
    size_t stderr_len = 0;
    stderr_text = read_all_fd(err_pipe[0], &stderr_len);
    close(out_pipe[0]);
    close(err_pipe[0]);

    int status = 0;
    waitpid(pid, &status, 0);
    unlink(tmp_path);

    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
        if (code == 127) {
            set_err(err_buf, err_sz, "Poppler 'pdftotext' binary was not found on PATH.");
        } else if (stderr_text && (strstr(stderr_text, "password") || strstr(stderr_text, "encrypt") ||
                                   strstr(stderr_text, "Incorrect password") || code == 3)) {
            set_err(err_buf, err_sz,
                    "Encrypted or password-protected PDF files are not supported. Please provide an unlocked PDF.");
        } else {
            set_err(err_buf, err_sz, "Malformed or unreadable PDF file (pdftotext extraction failed).");
        }
        free(extracted);
        free(stderr_text);
        return -1;
    }
    free(stderr_text);
#endif

    if (!extracted || count_alnum(extracted, text_len) < MIN_ALNUM_CHARS) {
        free(extracted);
        set_err(err_buf, err_sz,
                "No extractable text found in this PDF. It appears to be a scanned image-only PDF "
                "without an embedded text layer (OCR is not enabled).");
        return -1;
    }

    /* Split extracted text on form-feed (\f) boundaries for exact 1-based PDF page numbers */
    snprintf(out_doc->file_format, sizeof(out_doc->file_format), "pdf");
    size_t page_start = 0;
    int page_num = 1;
    for (size_t i = 0; i <= text_len; i++) {
        if (i == text_len || extracted[i] == '\f') {
            size_t seg_len = i - page_start;
            /* pdftotext appends a trailing \f after the final page; ignore empty trailing segment */
            if (i == text_len && seg_len == 0 && page_num > 1) {
                break;
            }
            if (add_page(out_doc, page_num, extracted + page_start, seg_len) != 0) {
                free(extracted);
                st_parsed_doc_free(out_doc);
                set_err(err_buf, err_sz, "Out of memory storing PDF pages.");
                return -1;
            }
            page_num++;
            page_start = i + 1;
        }
    }

    free(extracted);
    if (out_doc->page_count == 0) {
        set_err(err_buf, err_sz, "PDF contains zero readable pages.");
        return -1;
    }
    return 0;
}

typedef struct {
    char *data;
    size_t len;
    size_t cap;
} StrBuf;

static int sb_append(StrBuf *sb, const char *s, size_t n) {
    if (n == 0) return 0;
    if (sb->len + n + 1 >= sb->cap) {
        size_t next = (sb->cap == 0) ? 1024 : sb->cap;
        while (next <= sb->len + n + 1) next *= 2;
        char *grown = (char *)realloc(sb->data, next);
        if (!grown) return -1;
        sb->data = grown;
        sb->cap = next;
    }
    memcpy(sb->data + sb->len, s, n);
    sb->len += n;
    sb->data[sb->len] = '\0';
    return 0;
}

static int sb_append_ch(StrBuf *sb, char c) {
    return sb_append(sb, &c, 1);
}

static size_t decode_xml_entity(const char *p, size_t rem, char *out_ch) {
    if (rem >= 5 && memcmp(p, "&amp;", 5) == 0)  { *out_ch = '&';  return 5; }
    if (rem >= 4 && memcmp(p, "&lt;", 4) == 0)   { *out_ch = '<';  return 4; }
    if (rem >= 4 && memcmp(p, "&gt;", 4) == 0)   { *out_ch = '>';  return 4; }
    if (rem >= 6 && memcmp(p, "&quot;", 6) == 0) { *out_ch = '"';  return 6; }
    if (rem >= 6 && memcmp(p, "&apos;", 6) == 0) { *out_ch = '\''; return 6; }
    return 0;
}

/* Pure-C DOCX extraction using miniz to unpack word/document.xml and parse paragraphs + page breaks. */
static int parse_docx_bytes(
    const unsigned char *bytes,
    size_t len,
    StParsedDoc *out_doc,
    char *err_buf,
    size_t err_sz
) {
    mz_zip_archive zip;
    memset(&zip, 0, sizeof(zip));
    if (!mz_zip_reader_init_mem(&zip, bytes, len, 0)) {
        set_err(err_buf, err_sz, "Malformed or unreadable DOCX file (invalid ZIP archive).");
        return -1;
    }

    size_t xml_len = 0;
    char *xml = (char *)mz_zip_reader_extract_file_to_heap(&zip, "word/document.xml", &xml_len, 0);
    mz_zip_reader_end(&zip);

    if (!xml || xml_len == 0) {
        free(xml);
        set_err(err_buf, err_sz, "Malformed DOCX file: missing word/document.xml.");
        return -1;
    }

    snprintf(out_doc->file_format, sizeof(out_doc->file_format), "docx");
    StrBuf page_buf = { NULL, 0, 0 };
    int page_num = 1;
    bool in_text_tag = false;

    size_t i = 0;
    while (i < xml_len) {
        if (xml[i] == '<') {
            size_t tag_start = i + 1;
            size_t tag_end = tag_start;
            while (tag_end < xml_len && xml[tag_end] != '>') tag_end++;
            size_t tag_len = tag_end - tag_start;
            const char *tag = xml + tag_start;

            if (tag_len >= 3 && memcmp(tag, "w:t", 3) == 0 &&
                (tag_len == 3 || tag[3] == ' ' || tag[3] == '>')) {
                /* Self-closing <w:t/> does not open text */
                if (!(tag_len >= 1 && tag[tag_len - 1] == '/')) {
                    in_text_tag = true;
                }
            } else if (tag_len >= 4 && memcmp(tag, "/w:t", 4) == 0) {
                in_text_tag = false;
            } else if (tag_len >= 4 && memcmp(tag, "/w:p", 4) == 0 && (tag_len == 4 || tag[4] == ' ')) {
                if (page_buf.len > 0 && page_buf.data[page_buf.len - 1] != '\n') {
                    sb_append_ch(&page_buf, '\n');
                }
            } else if (tag_len >= 5 && memcmp(tag, "w:tab", 5) == 0) {
                sb_append_ch(&page_buf, ' ');
            } else if ((tag_len >= 4 && memcmp(tag, "w:br", 4) == 0 && strstr(tag, "page") != NULL &&
                        (size_t)(strstr(tag, "page") - tag) < tag_len) ||
                       (tag_len >= 21 && memcmp(tag, "w:lastRenderedPageBreak", 21) == 0)) {
                if (page_buf.len > 0) {
                    add_page(out_doc, page_num++, page_buf.data, page_buf.len);
                    page_buf.len = 0;
                    if (page_buf.data) page_buf.data[0] = '\0';
                }
            }
            i = (tag_end < xml_len) ? (tag_end + 1) : xml_len;
        } else {
            if (in_text_tag) {
                if (xml[i] == '&') {
                    char dec = 0;
                    size_t elen = decode_xml_entity(xml + i, xml_len - i, &dec);
                    if (elen > 0) {
                        sb_append_ch(&page_buf, dec);
                        i += elen;
                        continue;
                    }
                }
                sb_append_ch(&page_buf, xml[i]);
            }
            i++;
        }
    }

    if (page_buf.len > 0) {
        add_page(out_doc, page_num++, page_buf.data, page_buf.len);
    }
    free(page_buf.data);
    mz_free(xml);

    size_t total_alnum = 0;
    for (size_t p = 0; p < out_doc->page_count; p++) {
        total_alnum += count_alnum(out_doc->page_texts[p], out_doc->page_lens[p]);
    }
    if (out_doc->page_count == 0 || total_alnum < MIN_ALNUM_CHARS) {
        st_parsed_doc_free(out_doc);
        set_err(err_buf, err_sz, "DOCX file is empty or contains insufficient readable text.");
        return -1;
    }
    return 0;
}

static int parse_txt_bytes(
    const unsigned char *bytes,
    size_t len,
    StParsedDoc *out_doc,
    char *err_buf,
    size_t err_sz
) {
    /* Reject binary files with embedded NUL bytes */
    for (size_t i = 0; i < len; i++) {
        if (bytes[i] == 0) {
            set_err(err_buf, err_sz, "Invalid TXT file: binary content detected.");
            return -1;
        }
    }
    /* Strip UTF-8 BOM if present */
    size_t start = 0;
    if (len >= 3 && bytes[0] == 0xEF && bytes[1] == 0xBB && bytes[2] == 0xBF) {
        start = 3;
    }
    const char *text = (const char *)(bytes + start);
    size_t tlen = len - start;
    if (count_alnum(text, tlen) < 1) {
        set_err(err_buf, err_sz, "TXT file is empty or contains no readable alphanumeric words.");
        return -1;
    }

    snprintf(out_doc->file_format, sizeof(out_doc->file_format), "txt");
    size_t pstart = 0;
    int pnum = 1;
    for (size_t i = 0; i <= tlen; i++) {
        if (i == tlen || text[i] == '\f') {
            if (add_page(out_doc, pnum++, text + pstart, i - pstart) != 0) {
                st_parsed_doc_free(out_doc);
                set_err(err_buf, err_sz, "Out of memory parsing TXT file.");
                return -1;
            }
            pstart = i + 1;
        }
    }
    return 0;
}

int st_parse_uploaded_bytes(
    const char *filename,
    const unsigned char *bytes,
    size_t len,
    StParsedDoc *out_doc,
    char *err_buf,
    size_t err_sz
) {
    if (!out_doc) return -1;
    memset(out_doc, 0, sizeof(*out_doc));

    if (!filename || !*filename) {
        set_err(err_buf, err_sz, "Uploaded file must have a valid filename.");
        return -1;
    }
    if (!bytes || len == 0) {
        set_err(err_buf, err_sz, "Uploaded file is empty (0 bytes).");
        return -1;
    }
    if (len > ST_MAX_FILE_SIZE_BYTES) {
        set_err(err_buf, err_sz, "File exceeds the maximum allowed size of 25 MB.");
        return -1;
    }

    char safe_name[200];
    st_sanitize_filename(filename, safe_name, sizeof(safe_name));
    char ext[16];
    get_extension_lower(safe_name, ext, sizeof(ext));

    if (strcmp(ext, "pdf") == 0) {
        return parse_pdf_bytes(bytes, len, out_doc, err_buf, err_sz);
    }
    if (strcmp(ext, "docx") == 0) {
        return parse_docx_bytes(bytes, len, out_doc, err_buf, err_sz);
    }
    if (strcmp(ext, "txt") == 0) {
        return parse_txt_bytes(bytes, len, out_doc, err_buf, err_sz);
    }

    char msg[160];
    snprintf(msg, sizeof(msg),
             "Unsupported file type '.%s'. Supported formats are PDF, DOCX, and TXT.",
             ext[0] ? ext : "none");
    set_err(err_buf, err_sz, msg);
    return -1;
}

int st_parse_file(
    const char *filepath,
    StParsedDoc *out_doc,
    char *err_buf,
    size_t err_sz
) {
    if (!filepath || !*filepath || !out_doc) {
        set_err(err_buf, err_sz, "Invalid file path.");
        return -1;
    }
    FILE *fp = fopen(filepath, "rb");
    if (!fp) {
        char msg[256];
        snprintf(msg, sizeof(msg), "Cannot open file '%s': %s", filepath, strerror(errno));
        set_err(err_buf, err_sz, msg);
        return -1;
    }
    if (fseek(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        set_err(err_buf, err_sz, "Failed to determine file size.");
        return -1;
    }
    long sz = ftell(fp);
    if (sz < 0) {
        fclose(fp);
        set_err(err_buf, err_sz, "Failed to read file size.");
        return -1;
    }
    if ((size_t)sz > ST_MAX_FILE_SIZE_BYTES) {
        fclose(fp);
        set_err(err_buf, err_sz, "File exceeds the maximum allowed size of 25 MB.");
        return -1;
    }
    rewind(fp);

    unsigned char *buf = (unsigned char *)malloc((size_t)sz + 1);
    if (!buf) {
        fclose(fp);
        set_err(err_buf, err_sz, "Out of memory reading file.");
        return -1;
    }
    size_t nread = fread(buf, 1, (size_t)sz, fp);
    fclose(fp);

    int rc = st_parse_uploaded_bytes(filepath, buf, nread, out_doc, err_buf, err_sz);
    free(buf);
    return rc;
}

int st_parse_plain_text(
    const char *text,
    size_t len,
    StParsedDoc *out_doc,
    char *err_buf,
    size_t err_sz
) {
    if (!out_doc) return -1;
    memset(out_doc, 0, sizeof(*out_doc));
    if (!text || len == 0 || count_alnum(text, len) < 1) {
        set_err(err_buf, err_sz, "Submitted text is empty or contains no readable words.");
        return -1;
    }
    snprintf(out_doc->file_format, sizeof(out_doc->file_format), "text");
    if (add_page(out_doc, 1, text, len) != 0) {
        set_err(err_buf, err_sz, "Out of memory buffering submitted text.");
        return -1;
    }
    return 0;
}

int st_tokenize_parsed_doc(
    const StParsedDoc *parsed,
    const char *doc_id,
    bool exclude_bibliography,
    bool exclude_quotes,
    StTokenizedDoc *out_tok
) {
    if (!parsed || parsed->page_count == 0 || !doc_id || !out_tok) return -1;
    StPageInput *inputs = (StPageInput *)malloc(parsed->page_count * sizeof(StPageInput));
    if (!inputs) return -1;
    for (size_t i = 0; i < parsed->page_count; i++) {
        inputs[i].page_number = parsed->page_numbers[i];
        inputs[i].text = parsed->page_texts[i];
        inputs[i].text_len = parsed->page_lens[i];
    }
    int rc = st_tokenize_pages(inputs, parsed->page_count, doc_id, exclude_bibliography, exclude_quotes, out_tok);
    free(inputs);
    return rc;
}
