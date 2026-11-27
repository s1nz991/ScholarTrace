"""Document extraction and validation for PDF, DOCX, TXT, and pasted text.

Uses PyMuPDF (fitz) for page-aware PDF extraction and python-docx for DOCX files.
Validates file extensions, size limits, safe filenames, encrypted PDFs, scanned
image-only PDFs, and empty/malformed documents.
"""

from __future__ import annotations

import io
import re
import uuid
import zipfile
from dataclasses import dataclass
from pathlib import Path
from typing import List, Optional, Tuple

import docx
import pymupdf as fitz  # PyMuPDF

ALLOWED_EXTENSIONS = {".pdf", ".docx", ".txt"}
MAX_FILE_SIZE_BYTES = 25 * 1024 * 1024  # 25 MB
MIN_EXTRACTABLE_ALNUM_CHARS = 10


class DocumentParseError(ValueError):
    """Raised when an uploaded or imported document cannot be safely parsed."""


@dataclass
class ParsedDocument:
    """Extracted page-level text and optional embedded metadata."""

    pages: List[Tuple[int, str]]
    file_format: str
    page_count: int
    extracted_title: Optional[str] = None
    extracted_authors: List[str] | None = None


def sanitize_filename(filename: str) -> str:
    """Produce a safe basename without directory traversal or unsafe characters."""
    base = Path(filename or "document.txt").name
    base = base.replace("\x00", "")
    # Strip any path separators or leading dots
    base = re.sub(r"[^A-Za-z0-9._-]", "_", base).lstrip(".")
    if not base:
        base = "document.txt"
    return base[:180]


def validate_upload(filename: str, content: bytes, max_size_bytes: int = MAX_FILE_SIZE_BYTES) -> Tuple[str, str]:
    """Validate filename extension and payload size. Returns (safe_filename, format_ext_without_dot)."""
    if not filename:
        raise DocumentParseError("Uploaded file must have a valid filename.")

    safe_name = sanitize_filename(filename)
    ext = Path(safe_name).suffix.lower()
    if ext not in ALLOWED_EXTENSIONS:
        raise DocumentParseError(
            f"Unsupported file type '{ext or 'none'}'. Supported formats are PDF, DOCX, and TXT."
        )

    if len(content) == 0:
        raise DocumentParseError("Uploaded file is empty (0 bytes).")

    if len(content) > max_size_bytes:
        max_mb = max_size_bytes // (1024 * 1024)
        raise DocumentParseError(f"File exceeds the maximum allowed size of {max_mb} MB.")

    return safe_name, ext.lstrip(".")


def save_uploaded_bytes(directory: Path, safe_filename: str, content: bytes) -> Path:
    """Safely persist bytes under `directory` using a UUID-prefixed filename."""
    directory.mkdir(parents=True, exist_ok=True)
    target = (directory / f"{uuid.uuid4().hex}_{safe_filename}").resolve()
    # Prevent path traversal outside target directory
    if directory.resolve() not in target.parents:
        raise DocumentParseError("Invalid file path detected.")
    target.write_bytes(content)
    return target


def _count_alnum(text: str) -> int:
    return sum(1 for ch in text if ch.isalnum())


def parse_pdf_bytes(content: bytes) -> ParsedDocument:
    """Extract page-by-page text and embedded metadata from a PDF file using PyMuPDF."""
    if not content.startswith(b"%PDF") and b"%PDF-" not in content[:1024]:
        raise DocumentParseError("Invalid or malformed PDF file (missing %PDF header).")

    try:
        doc = fitz.open(stream=content, filetype="pdf")
    except Exception as exc:
        raise DocumentParseError(f"Malformed or unreadable PDF file: {exc}") from exc

    try:
        if doc.needs_pass:
            raise DocumentParseError(
                "Encrypted or password-protected PDF files are not supported. Please provide an unlocked PDF."
            )

        page_count = doc.page_count
        if page_count == 0:
            raise DocumentParseError("PDF contains zero pages.")

        pages: List[Tuple[int, str]] = []
        total_alnum = 0
        for idx in range(page_count):
            page = doc.load_page(idx)
            page_text = page.get_text("text") or ""
            total_alnum += _count_alnum(page_text)
            pages.append((idx + 1, page_text))

        if total_alnum < MIN_EXTRACTABLE_ALNUM_CHARS:
            raise DocumentParseError(
                "No extractable text found in this PDF. It appears to be a scanned image-only PDF "
                "without an embedded text layer (OCR is not enabled)."
            )

        meta = doc.metadata or {}
        raw_title = (meta.get("title") or "").strip()
        raw_author = (meta.get("author") or "").strip()
        authors = (
            [a.strip() for a in re.split(r"[;,]| and ", raw_author) if a.strip()]
            if raw_author
            else []
        )

        return ParsedDocument(
            pages=pages,
            file_format="pdf",
            page_count=page_count,
            extracted_title=raw_title if len(raw_title) >= 3 else None,
            extracted_authors=authors,
        )
    finally:
        doc.close()


def _paragraph_has_explicit_page_break(paragraph: docx.text.paragraph.Paragraph) -> bool:
    """Check whether a DOCX paragraph contains an explicit page break XML element."""
    if paragraph.paragraph_format.page_break_before:
        return True
    xml = paragraph._p.xml
    return 'w:type="page"' in xml or "w:lastRenderedPageBreak" in xml


def parse_docx_bytes(content: bytes) -> ParsedDocument:
    """Extract text from a DOCX file using python-docx, tracking explicit page breaks."""
    try:
        document = docx.Document(io.BytesIO(content))
    except (zipfile.BadZipFile, Exception) as exc:
        raise DocumentParseError(f"Malformed or unreadable DOCX file: {exc}") from exc

    pages_buffers: List[List[str]] = [[]]
    for para in document.paragraphs:
        if _paragraph_has_explicit_page_break(para) and pages_buffers[-1]:
            pages_buffers.append([])
        text = para.text.strip()
        if text:
            pages_buffers[-1].append(text)

    # Also extract table text onto the last page buffer so academic tables aren't lost
    for table in document.tables:
        for row in table.rows:
            row_cells = [cell.text.strip() for cell in row.cells if cell.text.strip()]
            if row_cells:
                pages_buffers[-1].append(" | ".join(row_cells))

    pages: List[Tuple[int, str]] = [
        (idx + 1, "\n".join(lines)) for idx, lines in enumerate(pages_buffers) if lines
    ]
    if not pages:
        raise DocumentParseError("DOCX file is empty or contains no readable text.")

    total_alnum = sum(_count_alnum(p_text) for _, p_text in pages)
    if total_alnum < MIN_EXTRACTABLE_ALNUM_CHARS:
        raise DocumentParseError("DOCX file contains insufficient readable text.")

    props = document.core_properties
    raw_title = (props.title or "").strip() if props else ""
    raw_author = (props.author or "").strip() if props else ""
    authors = (
        [a.strip() for a in re.split(r"[;,]| and ", raw_author) if a.strip()]
        if raw_author
        else []
    )

    return ParsedDocument(
        pages=pages,
        file_format="docx",
        page_count=len(pages),
        extracted_title=raw_title if len(raw_title) >= 3 else None,
        extracted_authors=authors,
    )


def parse_txt_bytes(content: bytes) -> ParsedDocument:
    """Extract text from a UTF-8 / plain-text file."""
    if b"\x00" in content:
        raise DocumentParseError("Invalid TXT file: binary content detected.")

    text: Optional[str] = None
    for encoding in ("utf-8-sig", "utf-8", "cp1252", "latin-1"):
        try:
            text = content.decode(encoding)
            break
        except UnicodeDecodeError:
            continue

    if text is None or _count_alnum(text) < 1:
        raise DocumentParseError("TXT file is empty or contains no readable text.")

    # Split on form-feed (\f) characters if present, otherwise single page
    raw_pages = text.split("\f")
    pages = [(idx + 1, p) for idx, p in enumerate(raw_pages)]
    return ParsedDocument(
        pages=pages,
        file_format="txt",
        page_count=len(pages),
    )


def parse_plain_text(text: str) -> ParsedDocument:
    """Validate and wrap pasted academic text as a single-page ParsedDocument."""
    if not text or not text.strip():
        raise DocumentParseError("Submitted text is empty. Please paste academic text or upload a file.")
    if _count_alnum(text) < 1:
        raise DocumentParseError("Submitted text contains no readable alphanumeric words.")
    return ParsedDocument(
        pages=[(1, text)],
        file_format="text",
        page_count=1,
    )


def parse_uploaded_file(filename: str, content: bytes) -> Tuple[str, ParsedDocument]:
    """Validate and parse an uploaded PDF, DOCX, or TXT file."""
    safe_name, fmt = validate_upload(filename, content)
    if fmt == "pdf":
        parsed = parse_pdf_bytes(content)
    elif fmt == "docx":
        parsed = parse_docx_bytes(content)
    elif fmt == "txt":
        parsed = parse_txt_bytes(content)
    else:
        raise DocumentParseError(f"Unsupported file format: {fmt}")
    return safe_name, parsed
