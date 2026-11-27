"""Text normalization and word-level tokenization for academic papers.

Preserves exact character offsets and 1-based page mappings back to the extracted
document text while normalizing case, punctuation, ligatures, whitespace, and
hyphenated line breaks. Stop words are intentionally preserved so matching token
positions and passage spans remain faithful to the source text.
"""

from __future__ import annotations

import re
import unicodedata
from dataclasses import dataclass, field
from typing import Iterable, List, Optional, Sequence, Tuple


LIGATURE_MAP = str.maketrans(
    {
        "\ufb00": "ff",
        "\ufb01": "fi",
        "\ufb02": "fl",
        "\ufb03": "ffi",
        "\ufb04": "ffl",
        "\ufb05": "st",
        "\ufb06": "st",
        "\u2018": "'",
        "\u2019": "'",
        "\u201c": '"',
        "\u201d": '"',
        "\u2013": "-",
        "\u2014": "-",
        "\u00a0": " ",
        "\u200b": "",
        "\ufeff": "",
    }
)

# Matches either:
# 1. A hyphenated word split across a newline (e.g., "algo-\nrithm" or "pre-\n  processing")
# 2. A standard word token with optional internal apostrophes (inline hyphens split into separate words
#    so "self-attention" and "self attention" normalize identically)
TOKEN_PATTERN = re.compile(
    r"[A-Za-z0-9\u00C0-\u024F\ufb00-\ufb06]+(?:-[ \t]*\r?\n[ \t]*[A-Za-z0-9\u00C0-\u024F\ufb00-\ufb06]+)+"
    r"|[A-Za-z0-9\u00C0-\u024F\ufb00-\ufb06]+(?:['\u2019][A-Za-z0-9\u00C0-\u024F\ufb00-\ufb06]+)*"
)

# Matches standalone bibliography / references section headings
BIBLIOGRAPHY_HEADING_PATTERN = re.compile(
    r"(?im)^[ \t]*(?:(?:\d+(?:\.\d+)*|[IVXLCDM]+)\.?\s+)?(references|bibliography|works\s+cited|literature\s+cited)[ \t]*:?[ \t]*$"
)

# Matches quoted segments in straight or curly double quotes (bounded to <= 2000 chars to avoid unclosed-quote runaway)
QUOTE_SPAN_PATTERN = re.compile(r'["\u201c]([^"\u201d\n]{5,2000}|[^"\u201d]{5,1200})["\u201d]')


@dataclass(frozen=True)
class Token:
    """Single normalized word token with exact mapping to source text and page."""

    normalized: str
    original: str
    index: int
    char_start: int
    char_end: int
    page: int
    doc_id: str
    eligible: bool = True
    exclusion_reason: Optional[str] = None

    def to_dict(self) -> dict:
        return {
            "normalized": self.normalized,
            "original": self.original,
            "index": self.index,
            "char_start": self.char_start,
            "char_end": self.char_end,
            "page": self.page,
            "doc_id": self.doc_id,
            "eligible": self.eligible,
            "exclusion_reason": self.exclusion_reason,
        }


@dataclass
class TokenizedDocument:
    """Canonical text, page span map, and token stream for a document."""

    doc_id: str
    full_text: str
    page_spans: List[Tuple[int, int, int]]  # list of (page_number, char_start, char_end)
    tokens: List[Token]
    exclude_bibliography: bool = False
    exclude_quotes: bool = False
    bibliography_start_offset: Optional[int] = None
    excluded_quote_spans: List[Tuple[int, int]] = field(default_factory=list)

    @property
    def total_tokens(self) -> int:
        return len(self.tokens)

    @property
    def eligible_token_count(self) -> int:
        return sum(1 for t in self.tokens if t.eligible)

    @property
    def excluded_bibliography_count(self) -> int:
        return sum(1 for t in self.tokens if t.exclusion_reason == "bibliography")

    @property
    def excluded_quote_count(self) -> int:
        return sum(1 for t in self.tokens if t.exclusion_reason == "quote")


def normalize_word(raw_word: str) -> str:
    """Normalize a single extracted word while handling ligatures and hyphenated line breaks."""
    # Remove soft hyphens and join line-break hyphenations: "algo-\n  rithm" -> "algorithm"
    cleaned = raw_word.replace("\u00ad", "")
    cleaned = re.sub(r"-[ \t]*\r?\n[ \t]*", "", cleaned)
    cleaned = cleaned.translate(LIGATURE_MAP)
    cleaned = unicodedata.normalize("NFKC", cleaned).lower()
    # Strip any remaining non-alphanumeric characters except internal digits/letters
    # (internal hyphens/apostrophes are stripped so "k-gram" and "kgram" or "don't" normalize consistently,
    # while keeping alphanumeric characters intact)
    cleaned = re.sub(r"[^a-z0-9]", "", cleaned)
    return cleaned


def _find_page_for_offset(offset: int, page_spans: Sequence[Tuple[int, int, int]]) -> int:
    """Binary search the 1-based page number containing `offset` in O(log P)."""
    if not page_spans:
        return 1
    lo, hi = 0, len(page_spans) - 1
    while lo <= hi:
        mid = (lo + hi) // 2
        page_num, start, end = page_spans[mid]
        if offset < start:
            hi = mid - 1
        elif offset >= end:
            lo = mid + 1
        else:
            return page_num
    if offset < page_spans[0][1]:
        return page_spans[0][0]
    return page_spans[-1][0]


def _detect_bibliography_offset(full_text: str) -> Optional[int]:
    """Locate the start offset of a standalone References/Bibliography section heading.

    Uses the last qualifying heading located at or after 35% of the document length
    (or any qualifying heading in short texts if it appears after the first line)
    so mentions of "References" in a Table of Contents are not misclassified.
    """
    text_len = len(full_text)
    if text_len == 0:
        return None
    matches = list(BIBLIOGRAPHY_HEADING_PATTERN.finditer(full_text))
    if not matches:
        return None
    min_pos = int(text_len * 0.35)
    for match in reversed(matches):
        if match.start() >= min_pos:
            return match.start()
    return None


def _detect_quote_spans(full_text: str) -> List[Tuple[int, int]]:
    """Find bounded double-quoted text spans for optional quote exclusion."""
    spans: List[Tuple[int, int]] = []
    for match in QUOTE_SPAN_PATTERN.finditer(full_text):
        spans.append((match.start(), match.end()))
    return spans


def _offset_in_spans(offset: int, spans: Sequence[Tuple[int, int]]) -> bool:
    """Binary search whether `offset` falls inside any sorted non-overlapping span."""
    lo, hi = 0, len(spans) - 1
    while lo <= hi:
        mid = (lo + hi) // 2
        start, end = spans[mid]
        if offset < start:
            hi = mid - 1
        elif offset >= end:
            lo = mid + 1
        else:
            return True
    return False


def build_canonical_text(pages: Sequence[Tuple[int, str]]) -> Tuple[str, List[Tuple[int, int, int]]]:
    """Concatenate per-page text into a single canonical string and record page spans."""
    if not pages:
        return "", []
    parts: List[str] = []
    page_spans: List[Tuple[int, int, int]] = []
    cursor = 0
    separator = "\n\n"
    for idx, (page_num, page_text) in enumerate(pages):
        # Clean stray null bytes and normalize CRLF to LF for deterministic offsets
        cleaned_page = page_text.replace("\x00", "").replace("\r\n", "\n").replace("\r", "\n")
        start = cursor
        parts.append(cleaned_page)
        cursor += len(cleaned_page)
        page_spans.append((page_num, start, cursor))
        if idx < len(pages) - 1:
            parts.append(separator)
            cursor += len(separator)
    return "".join(parts), page_spans


def tokenize_pages(
    pages: Sequence[Tuple[int, str]],
    doc_id: str,
    exclude_bibliography: bool = False,
    exclude_quotes: bool = False,
) -> TokenizedDocument:
    """Tokenize multi-page document text while retaining exact character and page mappings."""
    full_text, page_spans = build_canonical_text(pages)
    bib_offset = _detect_bibliography_offset(full_text) if exclude_bibliography else None
    quote_spans = _detect_quote_spans(full_text) if exclude_quotes else []

    tokens: List[Token] = []
    token_idx = 0

    for match in TOKEN_PATTERN.finditer(full_text):
        raw = match.group(0)
        norm = normalize_word(raw)
        if not norm:
            continue
        start = match.start()
        end = match.end()
        page = _find_page_for_offset(start, page_spans)

        eligible = True
        reason: Optional[str] = None
        if bib_offset is not None and start >= bib_offset:
            eligible = False
            reason = "bibliography"
        elif quote_spans and _offset_in_spans(start, quote_spans):
            eligible = False
            reason = "quote"

        tokens.append(
            Token(
                normalized=norm,
                original=raw,
                index=token_idx,
                char_start=start,
                char_end=end,
                page=page,
                doc_id=doc_id,
                eligible=eligible,
                exclusion_reason=reason,
            )
        )
        token_idx += 1

    return TokenizedDocument(
        doc_id=doc_id,
        full_text=full_text,
        page_spans=page_spans,
        tokens=tokens,
        exclude_bibliography=exclude_bibliography,
        exclude_quotes=exclude_quotes,
        bibliography_start_offset=bib_offset,
        excluded_quote_spans=quote_spans,
    )


def tokenize_text(
    text: str,
    doc_id: str,
    exclude_bibliography: bool = False,
    exclude_quotes: bool = False,
) -> TokenizedDocument:
    """Tokenize a single-page string (e.g., pasted academic text or TXT file)."""
    return tokenize_pages(
        pages=[(1, text)],
        doc_id=doc_id,
        exclude_bibliography=exclude_bibliography,
        exclude_quotes=exclude_quotes,
    )


def extract_normalized_words(tokens: Iterable[Token]) -> List[str]:
    """Return normalized string sequence for tokens."""
    return [t.normalized for t in tokens]
