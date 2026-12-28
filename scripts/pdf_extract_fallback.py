#!/usr/bin/env python3
"""
Fallback PDF text extractor using pypdf/pymupdf when Poppler `pdftotext` is unavailable.
Preserves form-feed (\f) page boundaries so 1-based page numbers match pdftotext.
Exit codes:
  0 = success
  3 = encrypted / password-protected PDF
  1 = unreadable or missing pypdf/fitz
"""
import sys


def extract_with_pypdf(pdf_path: str) -> str:
    from pypdf import PdfReader  # type: ignore

    reader = PdfReader(pdf_path)
    if reader.is_encrypted:
        try:
            if reader.decrypt("") == 0:
                sys.stderr.write("Encrypted or password-protected PDF\n")
                sys.exit(3)
        except Exception:
            sys.stderr.write("Encrypted or password-protected PDF\n")
            sys.exit(3)

    pages = []
    for page in reader.pages:
        pages.append(page.extract_text() or "")
    return "\f".join(pages)


def extract_with_fitz(pdf_path: str) -> str:
    import fitz  # type: ignore

    doc = fitz.open(pdf_path)
    if doc.needs_pass:
        sys.stderr.write("Encrypted or password-protected PDF\n")
        sys.exit(3)
    pages = [page.get_text("text") or "" for page in doc]
    doc.close()
    return "\f".join(pages)


def main() -> int:
    if len(sys.argv) < 3:
        sys.stderr.write("Usage: pdf_extract_fallback.py <input.pdf> <output.txt>\n")
        return 1
    pdf_path, out_path = sys.argv[1], sys.argv[2]

    text = None
    last_err = None
    for fn in (extract_with_pypdf, extract_with_fitz):
        try:
            text = fn(pdf_path)
            break
        except SystemExit:
            raise
        except Exception as e:
            last_err = e

    if text is None:
        sys.stderr.write(f"PDF fallback extraction failed: {last_err}\n")
        return 1

    with open(out_path, "w", encoding="utf-8", errors="replace") as f:
        f.write(text)
    return 0


if __name__ == "__main__":
    sys.exit(main())
