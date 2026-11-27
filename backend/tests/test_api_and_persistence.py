"""Integration tests for PDF/DOCX/TXT parsing, SQLite persistence, index recovery, and FastAPI endpoints.

Covers mandatory test requirements:
14. PDF page-number and offset mapping
15. Reference insertion and deletion
16. Persistent index recovery after application restart
19. API upload, analysis, report retrieval, export, algorithm trace, SSRF protection, and error handling
"""

from __future__ import annotations

import io
from pathlib import Path

import docx
import pymupdf as fitz  # PyMuPDF
import pytest
from fastapi.testclient import TestClient

from app.main import create_app


def _make_multipage_pdf(pages_text: list[str]) -> bytes:
    doc = fitz.open()
    for text in pages_text:
        page = doc.new_page()
        page.insert_text((72, 72), text, fontsize=11)
    pdf_bytes = doc.tobytes()
    doc.close()
    return pdf_bytes


def _make_docx_bytes(paragraphs: list[str]) -> bytes:
    d = docx.Document()
    for p in paragraphs:
        d.add_paragraph(p)
    buf = io.BytesIO()
    d.save(buf)
    return buf.getvalue()


@pytest.fixture
def isolated_env(tmp_path: Path):
    db_path = tmp_path / "test_scholartrace.db"
    papers_dir = tmp_path / "papers"
    return db_path, papers_dir


# --- Test 14: PDF page-number and character offset mapping ---
def test_14_pdf_page_number_and_offset_mapping(isolated_env):
    db_path, papers_dir = isolated_env
    page1_text = "Page one introduces foundational graph algorithms and breadth first traversal."
    page2_text = (
        "Page two presents polynomial rolling hash fingerprinting with Winnowing selection "
        "for fast candidate retrieval across academic manuscripts."
    )
    page3_text = "Page three summarizes experimental throughput measurements and concludes the paper."

    ref_pdf = _make_multipage_pdf([page1_text, page2_text, page3_text])
    sub_pdf = _make_multipage_pdf(
        [
            "Submitted cover page with original methodology overview and experimental design.",
            "Submitted page two copies text: " + page2_text,
        ]
    )

    app = create_app(db_path=db_path, papers_dir=papers_dir)
    with TestClient(app) as client:
        up_resp = client.post(
            "/api/references/upload",
            files={"file": ("multipage_ref.pdf", ref_pdf, "application/pdf")},
            data={
                "title": "Multipage Fingerprinting Reference",
                "authors": "Alice Researcher, Bob Scientist",
                "year": "2023",
                "doi": "10.1000/test.2023.001",
            },
        )
        assert up_resp.status_code == 201, up_resp.text
        paper = up_resp.json()
        assert paper["page_count"] == 3

        an_resp = client.post(
            "/api/analyze",
            files={"file": ("submission.pdf", sub_pdf, "application/pdf")},
            data={"title": "Student Submission PDF"},
        )
        assert an_resp.status_code == 200, an_resp.text
        report = an_resp.json()
        assert report["page_count"] == 2
        assert len(report["passages"]) >= 1

        exact = [p for p in report["passages"] if p["match_type"] == "exact"][0]
        assert exact["source_page_start"] == 2
        assert exact["source_page_end"] == 2
        assert exact["query_page_start"] == 2
        assert exact["query_page_end"] == 2
        # Verify character offsets map accurately into submitted_text
        sliced = report["submitted_text"][exact["query_char_start"] : exact["query_char_end"]]
        assert "polynomial rolling hash" in sliced.lower()
        assert sliced == exact["query_excerpt"]


# --- Test 15: Reference insertion and deletion ---
def test_15_reference_insertion_and_deletion(isolated_env):
    db_path, papers_dir = isolated_env
    passage = (
        "Monotonic double ended queues maintain sliding window minima in amortized constant time "
        "per input k-gram across streaming document collections."
    )
    app = create_app(db_path=db_path, papers_dir=papers_dir)
    with TestClient(app) as client:
        # Insert reference
        resp = client.post(
            "/api/references/upload",
            files={"file": ("deque_paper.txt", passage.encode("utf-8"), "text/plain")},
            data={"title": "Monotonic Deques in Winnowing", "authors": "Jane Doe", "year": "2024"},
        )
        assert resp.status_code == 201
        paper_id = resp.json()["id"]

        # Confirm match exists
        an1 = client.post("/api/analyze", data={"text": passage, "title": "Check Before Delete"})
        assert an1.status_code == 200
        assert an1.json()["summary"]["overall_similarity_percent"] == 100.0

        # Delete reference
        del_resp = client.delete(f"/api/references/{paper_id}")
        assert del_resp.status_code == 200
        assert del_resp.json()["deleted"] is True

        # Confirm paper and inverted index entries are gone
        list_resp = client.get("/api/references")
        assert list_resp.json()["total"] == 0

        an2 = client.post("/api/analyze", data={"text": passage, "title": "Check After Delete"})
        assert an2.status_code == 200
        assert an2.json()["summary"]["overall_similarity_percent"] == 0.0
        assert an2.json()["ranked_sources"] == []


# --- Test 16: Persistent index recovery after application restart ---
def test_16_persistent_index_recovery_after_restart(isolated_env):
    db_path, papers_dir = isolated_env
    text = (
        "Inverted hash indices persist fingerprint postings to SQLite so application restarts "
        "recover full candidate retrieval capability without losing indexed academic papers."
    )

    # First application lifecycle: upload and index paper
    app1 = create_app(db_path=db_path, papers_dir=papers_dir)
    with TestClient(app1) as client1:
        up = client1.post(
            "/api/references/upload",
            files={"file": ("persist.txt", text.encode("utf-8"), "text/plain")},
            data={"title": "Persistent Index Paper", "authors": "Dr. Persist", "year": "2025"},
        )
        assert up.status_code == 201
        paper_id = up.json()["id"]
        assert up.json()["fingerprint_count"] > 0

    # Second completely fresh application instance reading the same SQLite database
    app2 = create_app(db_path=db_path, papers_dir=papers_dir)
    with TestClient(app2) as client2:
        health = client2.get("/api/health").json()
        assert health["indexed_papers"] == 1
        assert health["unique_fingerprints"] > 0

        an = client2.post("/api/analyze", data={"text": text, "title": "Post-Restart Query"})
        assert an.status_code == 200
        report = an.json()
        assert report["summary"]["overall_similarity_percent"] == 100.0
        assert report["ranked_sources"][0]["doc_id"] == paper_id


# --- Test 19: Full API workflow, DOCX support, export, trace, SSRF & error handling ---
def test_19_api_upload_analysis_export_trace_and_security(isolated_env):
    db_path, papers_dir = isolated_env
    doc_para = (
        "Spectral graph theory relates eigenvalues of the Laplacian matrix to combinatorial "
        "connectivity, graph partitioning cuts, and random walk mixing times."
    )
    docx_bytes = _make_docx_bytes([doc_para])

    app = create_app(db_path=db_path, papers_dir=papers_dir)
    with TestClient(app) as client:
        # Upload DOCX reference
        up = client.post(
            "/api/references/upload",
            files={
                "file": (
                    "spectral.docx",
                    docx_bytes,
                    "application/vnd.openxmlformats-officedocument.wordprocessingml.document",
                )
            },
            data={"title": "Spectral Graph Theory Notes", "authors": "Prof. Chung", "year": "2021"},
        )
        assert up.status_code == 201, up.text
        assert up.json()["file_format"] == "docx"

        # Analyze pasted text
        an = client.post("/api/analyze", data={"text": doc_para, "title": "Spectral Query"})
        assert an.status_code == 200
        report = an.json()
        report_id = report["report_id"]
        assert report["summary"]["overall_similarity_percent"] == 100.0

        # Retrieve saved report & export JSON
        get_rep = client.get(f"/api/reports/{report_id}")
        assert get_rep.status_code == 200
        assert get_rep.json()["report_id"] == report_id

        exp_rep = client.get(f"/api/reports/{report_id}/export")
        assert exp_rep.status_code == 200
        assert "attachment;" in exp_rep.headers["content-disposition"]
        assert exp_rep.json()["report_id"] == report_id

        # Algorithm trace endpoint returns real intermediate results
        trace_resp = client.post("/api/algorithms/trace", json={"text": doc_para, "k": 5, "w": 4})
        assert trace_resp.status_code == 200
        trace = trace_resp.json()
        assert trace["stage_1_tokenization"]["total_tokens"] > 15
        assert trace["stage_2_rolling_hash"]["kgram_count"] > 10
        assert trace["stage_3_winnowing"]["fingerprint_count"] > 0
        assert trace["stage_4_inverted_index"]["candidate_docs_found"] == 1
        assert trace["stage_7_similarity"]["overall_similarity_percent"] == 100.0

        # Stats endpoint
        stats = client.get("/api/stats").json()
        assert stats["total_papers"] == 1
        assert stats["saved_reports_count"] == 1

        # Error handling: unsupported file type
        bad_ext = client.post(
            "/api/references/upload",
            files={"file": ("malware.exe", b"MZ\x90\x00", "application/octet-stream")},
        )
        assert bad_ext.status_code == 400

        # Error handling: malformed PDF
        bad_pdf = client.post(
            "/api/analyze",
            files={"file": ("broken.pdf", b"not a real pdf", "application/pdf")},
        )
        assert bad_pdf.status_code == 400

        # Error handling: scanned/empty PDF (blank page with no text)
        blank_pdf_doc = fitz.open()
        blank_pdf_doc.new_page()
        blank_pdf_bytes = blank_pdf_doc.tobytes()
        blank_pdf_doc.close()
        scanned_resp = client.post(
            "/api/analyze",
            files={"file": ("scanned.pdf", blank_pdf_bytes, "application/pdf")},
        )
        assert scanned_resp.status_code == 400
        assert "scanned" in scanned_resp.json()["detail"].lower()

        # Error handling: SSRF protection blocks localhost & non-arXiv URLs
        for blocked_url in [
            "http://127.0.0.1:8000/api/health",
            "http://localhost/etc/passwd",
            "https://example.com/paper.pdf",
            "file:///etc/passwd",
        ]:
            ssrf = client.post("/api/references/import", json={"identifier_or_url": blocked_url})
            assert ssrf.status_code == 400, f"Expected 400 for {blocked_url}"
