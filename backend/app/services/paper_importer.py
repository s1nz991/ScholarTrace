"""Open-access academic paper importer with strict SSRF protection.

Restricts external network requests strictly to verified arXiv open-access endpoints:
- Metadata API: https://export.arxiv.org/api/query?id_list=<arxiv_id>
- Full-text PDF: https://arxiv.org/pdf/<arxiv_id>.pdf

Never invents metadata and never falls back to abstracts when full-text PDF
retrieval fails.
"""

from __future__ import annotations

import ipaddress
import re
import socket
import xml.etree.ElementTree as ET
from dataclasses import dataclass
from typing import List, Optional
from urllib.parse import urlparse

import httpx

ALLOWED_HOSTS = {"arxiv.org", "export.arxiv.org"}
ARXIV_NEW_ID_RE = re.compile(r"^\d{4}\.\d{4,5}(?:v\d+)?$")
ARXIV_OLD_ID_RE = re.compile(r"^[a-z-]+(?:\.[A-Z]{2})?/\d{7}(?:v\d+)?$")

ATOM_NS = {
    "atom": "http://www.w3.org/2005/Atom",
    "arxiv": "http://arxiv.org/schemas/atom",
}


class PaperImportError(ValueError):
    """Raised when an open-access import URL is disallowed or retrieval fails."""


@dataclass
class ImportedPaperData:
    arxiv_id: str
    title: str
    authors: List[str]
    year: Optional[int]
    doi: Optional[str]
    source_url: str
    pdf_url: str
    license: str
    pdf_bytes: bytes


def _is_valid_arxiv_id(candidate: str) -> bool:
    return bool(ARXIV_NEW_ID_RE.match(candidate) or ARXIV_OLD_ID_RE.match(candidate))


def parse_and_validate_arxiv_input(identifier_or_url: str) -> str:
    """Validate user input as a bare arXiv ID or an https://arxiv.org URL.

    Rejects arbitrary domains, non-HTTPS schemes, IP literals, and malformed identifiers
    to prevent Server-Side Request Forgery (SSRF).
    """
    raw = (identifier_or_url or "").strip()
    if not raw:
        raise PaperImportError("Please provide an arXiv identifier (e.g., 1706.03762) or an arXiv URL.")

    # Handle bare "arXiv:1706.03762" or "1706.03762"
    cleaned_id = re.sub(r"^arxiv:\s*", "", raw, flags=re.IGNORECASE)
    if _is_valid_arxiv_id(cleaned_id):
        return cleaned_id

    # Otherwise must be a strictly valid URL pointing to an allowed arXiv host
    parsed = urlparse(raw)
    if parsed.scheme not in {"https", "http"}:
        raise PaperImportError(
            "Unsupported URL scheme. Only https://arxiv.org URLs or bare arXiv identifiers are supported."
        )

    host = (parsed.hostname or "").lower()
    if host not in ALLOWED_HOSTS:
        raise PaperImportError(
            f"Unsupported import host '{host}'. For security and SSRF protection, "
            f"external imports are restricted to arXiv ({', '.join(sorted(ALLOWED_HOSTS))})."
        )

    # Extract arXiv ID from /abs/<id> or /pdf/<id>[.pdf]
    path = parsed.path.strip("/")
    match = re.match(r"^(?:abs|pdf|html)/(.+?)(?:\.pdf)?$", path)
    if not match:
        raise PaperImportError(
            "Could not extract a valid arXiv paper ID from the URL. "
            "Expected format: https://arxiv.org/abs/1706.03762 or https://arxiv.org/pdf/1706.03762.pdf"
        )

    arxiv_id = match.group(1)
    if not _is_valid_arxiv_id(arxiv_id):
        raise PaperImportError(f"Invalid arXiv identifier '{arxiv_id}'.")

    return arxiv_id


def _assert_host_resolves_public(hostname: str) -> None:
    """Defense-in-depth SSRF check: verify resolved IPs are public (not loopback/private/link-local)."""
    if hostname.lower() not in ALLOWED_HOSTS:
        raise PaperImportError(f"Disallowed redirect or target host: {hostname}")
    try:
        infos = socket.getaddrinfo(hostname, 443, type=socket.SOCK_STREAM)
    except OSError as exc:
        raise PaperImportError(f"Could not resolve {hostname}: {exc}") from exc

    for info in infos:
        ip_str = info[4][0]
        ip_obj = ipaddress.ip_address(ip_str)
        if (
            ip_obj.is_private
            or ip_obj.is_loopback
            or ip_obj.is_link_local
            or ip_obj.is_reserved
            or ip_obj.is_multicast
        ):
            raise PaperImportError(f"Blocked non-public IP address for host {hostname}.")


def _safe_get(client: httpx.Client, url: str, max_bytes: int = 30 * 1024 * 1024) -> httpx.Response:
    """Fetch URL with strict redirect allowlisting and response size capping."""
    current_url = url
    for _ in range(5):
        parsed = urlparse(current_url)
        if parsed.scheme != "https":
            raise PaperImportError("Only HTTPS requests are permitted for external paper imports.")
        host = (parsed.hostname or "").lower()
        _assert_host_resolves_public(host)

        resp = client.get(current_url, follow_redirects=False)
        if resp.status_code in (301, 302, 303, 307, 308):
            location = resp.headers.get("location")
            if not location:
                raise PaperImportError("Received redirect without Location header.")
            if location.startswith("/"):
                current_url = f"https://{host}{location}"
            else:
                current_url = location
            continue

        if resp.status_code != 200:
            raise PaperImportError(
                f"Failed to download from arXiv (HTTP {resp.status_code}). "
                "Local document upload remains fully available."
            )

        if len(resp.content) > max_bytes:
            raise PaperImportError("Downloaded PDF exceeds maximum allowed size (30 MB).")
        return resp

    raise PaperImportError("Too many redirects while fetching paper from arXiv.")


def fetch_arxiv_paper(identifier_or_url: str, timeout_seconds: float = 35.0) -> ImportedPaperData:
    """Fetch verified arXiv metadata and full-text PDF bytes."""
    arxiv_id = parse_and_validate_arxiv_input(identifier_or_url)
    api_url = f"https://export.arxiv.org/api/query?id_list={arxiv_id}"
    abs_url = f"https://arxiv.org/abs/{arxiv_id}"
    pdf_url = f"https://arxiv.org/pdf/{arxiv_id}.pdf"

    headers = {
        "User-Agent": "ScholarTrace/1.0 (Academic DSA Similarity Project; contact: local-academic-client)"
    }

    try:
        with httpx.Client(timeout=timeout_seconds, headers=headers) as client:
            meta_resp = _safe_get(client, api_url, max_bytes=2 * 1024 * 1024)
            root = ET.fromstring(meta_resp.text)
            entry = root.find("atom:entry", ATOM_NS)
            if entry is None:
                raise PaperImportError(f"arXiv paper '{arxiv_id}' was not found.")

            title_el = entry.find("atom:title", ATOM_NS)
            title = re.sub(r"\s+", " ", (title_el.text or "")).strip() if title_el is not None else ""
            if not title or title.lower() == "error":
                raise PaperImportError(f"arXiv paper '{arxiv_id}' returned invalid metadata.")

            authors = [
                re.sub(r"\s+", " ", (name_el.text or "")).strip()
                for author_el in entry.findall("atom:author", ATOM_NS)
                if (name_el := author_el.find("atom:name", ATOM_NS)) is not None and (name_el.text or "").strip()
            ]
            if not authors:
                authors = ["Unknown Author"]

            published_el = entry.find("atom:published", ATOM_NS)
            year: Optional[int] = None
            if published_el is not None and published_el.text:
                year_match = re.match(r"^(\d{4})", published_el.text.strip())
                if year_match:
                    year = int(year_match.group(1))

            doi_el = entry.find("arxiv:doi", ATOM_NS)
            doi = doi_el.text.strip() if doi_el is not None and doi_el.text else None

            # Download the FULL-TEXT PDF (never substitute the abstract!)
            pdf_resp = _safe_get(client, pdf_url, max_bytes=30 * 1024 * 1024)
            pdf_bytes = pdf_resp.content
            if not pdf_bytes.startswith(b"%PDF") and b"%PDF-" not in pdf_bytes[:1024]:
                raise PaperImportError(
                    f"arXiv did not return a valid PDF for '{arxiv_id}' (full text required; abstracts are not substituted)."
                )

            return ImportedPaperData(
                arxiv_id=arxiv_id,
                title=title,
                authors=authors,
                year=year,
                doi=doi,
                source_url=abs_url,
                pdf_url=pdf_url,
                license="arXiv Open Access (see source URL for per-paper license)",
                pdf_bytes=pdf_bytes,
            )
    except PaperImportError:
        raise
    except httpx.HTTPError as exc:
        raise PaperImportError(
            f"Network error while contacting arXiv: {exc}. Local PDF/DOCX/TXT uploads remain available."
        ) from exc
    except ET.ParseError as exc:
        raise PaperImportError(f"Failed to parse arXiv metadata response: {exc}") from exc
