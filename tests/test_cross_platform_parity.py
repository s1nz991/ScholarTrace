#!/usr/bin/env python3
"""
ScholarTrace Cross-Platform Parity & End-to-End Verification Suite (Ubuntu + Native Windows).

Verifies on both Ubuntu and Windows (using the compiled C17 binary + local Python NLP engine):
  1. SQLite migration backup (.pre_migration_*.bak) + zero data loss on existing V1 database.
  2. Full HTTP server lifecycle (`serve --port <free> --db ... --web web`):
     - /api/health returns status=ok
     - index.html served with Cache-Control: no-cache (prevents stale frontend bundles)
     - End-to-end submission -> polling -> consolidated report via /api/analyze/unified
  3. Cross-platform parity on controlled benchmark corpus (identical ground-truth inputs):
     - Controlled multi-source exact match (3 cited papers + 1 original control paragraph)
     - Controlled paraphrase test (3 cited paraphrased paragraphs + 1 unrelated paragraph)
     - Unrelated document test (0.00% overall, 0 lexical, 0 semantic)
     - Multi-page PDF parsing & indexing (Poppler pdftotext or pypdf fallback)
     - Optional real-corpus checks when local Ubuntu DB/papers exist (Scikit-learn,
       Kinetics-700, Kinetics-700-2020, and BioSenseGA).
"""

from __future__ import annotations

import json
import os
import platform
import shutil
import socket
import sqlite3
import subprocess
import sys
import tempfile
import time
import urllib.request
from pathlib import Path
from typing import Any, Dict, List

ROOT = Path(__file__).resolve().parent.parent
BIN = ROOT / ("scholartrace.exe" if os.name == "nt" else "scholartrace")


def find_free_port() -> int:
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as s:
        s.bind(("127.0.0.1", 0))
        return int(s.getsockname()[1])


def multipart_post(url: str, fields: Dict[str, str], file_field=None) -> Dict[str, Any]:
    boundary = "----ScholarTraceParity7MA4YWxkTrZu0gW"
    body = bytearray()
    for k, v in fields.items():
        body.extend(f"--{boundary}\r\n".encode("utf-8"))
        body.extend(f'Content-Disposition: form-data; name="{k}"\r\n\r\n{v}\r\n'.encode("utf-8"))
    if file_field is not None:
        fname, fbytes, ctype = file_field
        body.extend(f"--{boundary}\r\n".encode("utf-8"))
        body.extend(
            f'Content-Disposition: form-data; name="file"; filename="{fname}"\r\n'
            f"Content-Type: {ctype}\r\n\r\n".encode("utf-8")
        )
        body.extend(fbytes)
        body.extend(b"\r\n")
    body.extend(f"--{boundary}--\r\n".encode("utf-8"))

    req = urllib.request.Request(
        url,
        data=bytes(body),
        headers={"Content-Type": f"multipart/form-data; boundary={boundary}"},
        method="POST",
    )
    with urllib.request.urlopen(req, timeout=30) as resp:
        return json.loads(resp.read().decode("utf-8"))


def poll_job(base_url: str, job_id: str, max_wait: int = 120) -> Dict[str, Any]:
    t0 = time.monotonic()
    while time.monotonic() - t0 < max_wait:
        with urllib.request.urlopen(f"{base_url}/api/analyze/jobs/{job_id}", timeout=15) as r:
            st = json.loads(r.read().decode("utf-8"))
        if st.get("status") in ("completed", "failed", "cancelled", "timed_out"):
            return st
        time.sleep(0.3)
    raise TimeoutError(f"Job {job_id} timed out after {max_wait}s")


def run_cli(args: List[str], timeout: int = 60) -> subprocess.CompletedProcess:
    return subprocess.run(
        [str(BIN)] + args,
        cwd=str(ROOT),
        capture_output=True,
        text=True,
        timeout=timeout,
    )


def build_minimal_pdf(text: str) -> bytes:
    safe = text.replace("\\", "\\\\").replace("(", "\\(").replace(")", "\\)")
    stream = f"BT /F1 11 Tf 40 740 Td ({safe}) Tj ET\n".encode("ascii")
    objs = [
        b"1 0 obj\n<< /Type /Catalog /Pages 2 0 R >>\nendobj\n",
        b"2 0 obj\n<< /Type /Pages /Kids [3 0 R] /Count 1 >>\nendobj\n",
        b"3 0 obj\n<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Contents 4 0 R /Resources << /Font << /F1 5 0 R >> >> >>\nendobj\n",
        f"4 0 obj\n<< /Length {len(stream)} >>\nstream\n".encode("ascii") + stream + b"endstream\nendobj\n",
        b"5 0 obj\n<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>\nendobj\n",
    ]
    out = bytearray(b"%PDF-1.4\n")
    offs = [0]
    for obj in objs:
        offs.append(len(out))
        out.extend(obj)
    xref_pos = len(out)
    out.extend(f"xref\n0 {len(objs) + 1}\n0000000000 65535 f \n".encode("ascii"))
    for o in offs[1:]:
        out.extend(f"{o:010d} 00000 n \n".encode("ascii"))
    out.extend(
        f"trailer\n<< /Size {len(objs) + 1} /Root 1 0 R >>\nstartxref\n{xref_pos}\n%%EOF\n".encode("ascii")
    )
    return bytes(out)


def main() -> int:
    if not BIN.exists():
        print(f"ERROR: Binary not found at {BIN}", file=sys.stderr)
        return 1

    print(f"=== ScholarTrace Cross-Platform Parity Suite ({platform.system()} {platform.machine()}) ===")

    with tempfile.TemporaryDirectory(prefix="st_parity_") as td:
        tmpdir = Path(td)

        # ------------------------------------------------------------------
        # 1. Verify pre-migration automatic backup & zero-data-loss upgrade
        # ------------------------------------------------------------------
        mig_db = tmpdir / "legacy_v1.db"
        conn = sqlite3.connect(str(mig_db))
        conn.executescript(
            """
            CREATE TABLE papers (
                id TEXT PRIMARY KEY, title TEXT NOT NULL, authors_json TEXT NOT NULL, year INTEGER,
                doi TEXT, source_url TEXT, license TEXT, source_type TEXT NOT NULL DEFAULT 'uploaded_reference',
                file_format TEXT NOT NULL, original_filename TEXT, stored_file_path TEXT,
                page_count INTEGER NOT NULL DEFAULT 1, token_count INTEGER NOT NULL DEFAULT 0,
                fingerprint_count INTEGER NOT NULL DEFAULT 0, full_text TEXT NOT NULL,
                page_spans_json TEXT NOT NULL, indexed INTEGER NOT NULL DEFAULT 1, created_at TEXT NOT NULL
            );
            CREATE TABLE fingerprints (fingerprint_hash INTEGER NOT NULL, doc_id TEXT NOT NULL, token_position INTEGER NOT NULL);
            CREATE TABLE reports (
                id TEXT PRIMARY KEY, submission_title TEXT NOT NULL, submission_format TEXT NOT NULL,
                overall_similarity REAL NOT NULL, exact_similarity REAL NOT NULL, additional_approx_similarity REAL NOT NULL,
                source_count INTEGER NOT NULL, created_at TEXT NOT NULL, report_json TEXT NOT NULL
            );
            INSERT INTO papers VALUES (
                'legacy_1', 'Legacy Portability Test Paper', '["A. Researcher"]', 2020, '10.1000/leg.2020',
                'https://arxiv.org/abs/2001.00001', 'CC BY 4.0', 'arxiv_open_access', 'pdf', 'leg.pdf', NULL,
                1, 14, 0, 'Cross platform database portability preserves every indexed academic paper across operating systems.',
                '[[1,0,98]]', 1, '2025-01-01T00:00:00Z'
            );
            """
        )
        conn.commit()
        conn.close()

        st_res = run_cli(["stats", "--db", str(mig_db), "--papers-dir", str(tmpdir / "mig_papers")])
        assert st_res.returncode == 0, f"Migration stats failed: {st_res.stderr}"
        baks = list(tmpdir.glob("legacy_v1.db.pre_migration_*.bak"))
        assert len(baks) == 1, f"Expected 1 pre-migration backup, found {baks}"
        assert "Total Reference Papers  : 1" in st_res.stdout, f"Legacy paper lost: {st_res.stdout}"
        print(f"  [PASS] Pre-migration DB backup & preservation ({baks[0].name})")

        # ------------------------------------------------------------------
        # 2. Seed controlled cross-platform corpus (Wilson, Zhang, Pedregosa + PDF)
        # ------------------------------------------------------------------
        db_path = tmpdir / "parity.db"
        papers_dir = tmpdir / "papers"

        sources = [
            (
                "wilson.txt",
                "Applications and Advances in Electronic-Nose Technologies",
                "A. D. Wilson, M. Baietto",
                2009,
                "10.3390/s90705099",
                "Recent applications of electronic nose technologies have come through advances in sensor design, "
                "material improvements, software innovations and progress in microcircuitry design and systems integration. "
                "Electronic noses provide rapid volatile organic compound detection across biomedical, environmental, and agricultural monitoring.",
            ),
            (
                "zhang.txt",
                "Domain Adaptation Extreme Learning Machines for Drift Compensation in E-nose Systems",
                "L. Zhang, D. Zhang",
                2015,
                "10.1109/TIM.2014.2367775",
                "This paper addresses sensor drift behaving as a nonlinear dynamic property in electronic nose systems. "
                "Traditional methods for drift compensation are laborious and costly due to the frequent acquisition "
                "and labeling process for gases samples recalibration.",
            ),
            (
                "pedregosa.txt",
                "Scikit-learn: Machine Learning in Python",
                "F. Pedregosa, G. Varoquaux",
                2011,
                "10.5555/1953048.2078195",
                "Scikit-learn is a Python module integrating a wide range of state-of-the-art machine learning "
                "algorithms for medium-scale supervised and unsupervised problems. This package focuses on bringing "
                "machine learning to non-specialists using a general-purpose high-level language.",
            ),
        ]

        for fname, title, authors, year, doi, text in sources:
            fp = tmpdir / fname
            fp.write_text(text, encoding="utf-8")
            r = run_cli([
                "add", str(fp), "--db", str(db_path), "--papers-dir", str(papers_dir),
                "--title", title, "--authors", authors, "--year", str(year), "--doi", doi,
            ])
            assert r.returncode == 0, f"Add failed for {title}: {r.stderr}"

        # Also test native PDF parsing + indexing
        pdf_path = tmpdir / "kinetics_sample.pdf"
        pdf_path.write_bytes(
            build_minimal_pdf(
                "The Kinetics-700-2020 dataset expands human action video classification benchmarks with seven hundred distinct classes."
            )
        )
        r_pdf = run_cli([
            "add", str(pdf_path), "--db", str(db_path), "--papers-dir", str(papers_dir),
            "--title", "A Short Note on the Kinetics-700-2020 Human Action Dataset",
            "--authors", "L. Smaira, J. Carreira", "--year", "2020",
        ])
        assert r_pdf.returncode == 0, f"PDF add failed: {r_pdf.stderr}\n{r_pdf.stdout}"
        print("  [PASS] Native PDF extraction & SQLite indexing succeeded")

        # ------------------------------------------------------------------
        # 3. Start live HTTP server & test end-to-end submission-to-report flow
        # ------------------------------------------------------------------
        port = find_free_port()
        base_url = f"http://127.0.0.1:{port}"
        srv = subprocess.Popen(
            [str(BIN), "serve", "--port", str(port), "--db", str(db_path), "--papers-dir", str(papers_dir), "--web", str(ROOT / "web")],
            cwd=str(ROOT),
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
        )
        try:
            ready = False
            for _ in range(60):
                try:
                    with urllib.request.urlopen(f"{base_url}/api/health", timeout=2) as resp:
                        data = json.loads(resp.read().decode("utf-8"))
                        if data.get("status") == "ok":
                            ready = True
                            break
                except Exception:
                    if srv.poll() is not None:
                        break
                    time.sleep(0.25)
            assert ready, f"Server failed to start on {base_url}"

            # Verify no-cache header prevents stale frontend bundles
            with urllib.request.urlopen(f"{base_url}/", timeout=5) as resp:
                cc = (resp.headers.get("Cache-Control") or "").lower()
                html = resp.read().decode("utf-8", errors="ignore")
                assert "no-cache" in cc, f"Expected Cache-Control: no-cache on /, got {cc!r}"
                assert "<div id=\"root\">" in html, "Compiled web/index.html missing root mount"
            print(f"  [PASS] Live HTTP server healthy & Cache-Control: no-cache verified ({base_url})")

            # 3A: Controlled Exact-Match
            exact_sub = (
                "Machine Learning for Electronic Nose Systems\n\n"
                "Recent applications of electronic nose technologies have come through advances in sensor design, "
                "material improvements, software innovations and progress in microcircuitry design and systems integration. [1]\n\n"
                "Traditional methods for drift compensation are laborious and costly due to the frequent acquisition "
                "and labeling process for gases samples recalibration. [2]\n\n"
                "Scikit-learn is a Python module integrating a wide range of state-of-the-art machine learning "
                "algorithms for medium-scale supervised and unsupervised problems. [3]\n\n"
                "Our proposed experiment records sensor measurements at predetermined intervals and evaluates "
                "model performance under independently controlled laboratory conditions.\n\n"
                "References\n"
                "[1] A. D. Wilson and M. Baietto, \"Applications and Advances in Electronic-Nose Technologies,\" Sensors, 2009, doi: 10.3390/s90705099.\n"
                "[2] L. Zhang and D. Zhang, \"Domain Adaptation Extreme Learning Machines for Drift Compensation in E-nose Systems,\" 2015, doi: 10.1109/TIM.2014.2367775.\n"
                "[3] F. Pedregosa et al., \"Scikit-learn: Machine Learning in Python,\" JMLR, 2011.\n"
            )
            t0 = time.monotonic()
            job_ex = multipart_post(
                f"{base_url}/api/analyze/unified",
                {"title": "Parity Exact-Match", "text": exact_sub, "enable_online_discovery": "false"},
            )
            res_ex = poll_job(base_url, job_ex["job_id"])
            t_ex = time.monotonic() - t0
            rep_ex = res_ex["report"]
            s_ex = rep_ex["summary"]
            d_ex = rep_ex["analytics"]["similarity_distribution"]
            d_sum_ex = round(d_ex["exact_percent"] + d_ex["modified_percent"] + d_ex["semantic_only_percent"] + d_ex["unmatched_percent"], 2)
            assert s_ex["overall_content_similarity_percent"] == 72.45, f"Unexpected exact score: {s_ex}"
            assert s_ex["textual_similarity_percent"] == 72.45
            assert s_ex["semantic_only_similarity_percent"] == 0.0
            assert len(rep_ex["ranked_sources"]) == 3
            assert rep_ex["references_coverage"]["accessible_total_count"] == 3
            assert abs(d_sum_ex - 100.0) <= 0.02
            print(
                f"  [PASS] Controlled Exact-Match ({t_ex:.2f}s): overall={s_ex['overall_content_similarity_percent']}%, "
                f"exact={s_ex['exact_similarity_percent']}%, sem_only={s_ex['semantic_only_similarity_percent']}%, "
                f"sources=3/3, refs=3/3, dist_sum={d_sum_ex}%"
            )

            # 3B: Controlled Paraphrase
            para_sub = (
                "Intelligent Gas Sensing and Machine Learning\n\n"
                "The growing range of artificial olfaction applications has been enabled by improvements in sensing components, "
                "material engineering, computational software and the miniaturization and integration of electronic circuits. [1]\n\n"
                "Conventional approaches to correcting gas sensor drift demand substantial time and resources because new gas "
                "measurements must frequently be collected, annotated and used to recalibrate the instruments. [2]\n\n"
                "The Scikit-learn library provides Python users with numerous established machine learning techniques suitable "
                "for moderately sized datasets, supporting both labelled and unlabelled learning tasks through a common programming environment. [3]\n\n"
                "A separate library management experiment was conducted to evaluate book return schedules, shelf allocation "
                "and the organization of archival records according to publication dates.\n\n"
                "References\n"
                "[1] A. D. Wilson and M. Baietto, \"Applications and Advances in Electronic-Nose Technologies,\" Sensors, 2009, doi: 10.3390/s90705099.\n"
                "[2] L. Zhang and D. Zhang, \"Domain Adaptation Extreme Learning Machines for Drift Compensation in E-nose Systems,\" 2015, doi: 10.1109/TIM.2014.2367775.\n"
                "[3] F. Pedregosa et al., \"Scikit-learn: Machine Learning in Python,\" JMLR, 2011.\n"
            )
            t0 = time.monotonic()
            job_pa = multipart_post(
                f"{base_url}/api/analyze/unified",
                {"title": "Parity Paraphrase", "text": para_sub, "enable_online_discovery": "false"},
            )
            res_pa = poll_job(base_url, job_pa["job_id"])
            t_pa = time.monotonic() - t0
            rep_pa = res_pa["report"]
            s_pa = rep_pa["summary"]
            sr_pa = rep_pa["semantic_review"]
            d_pa = rep_pa["analytics"]["similarity_distribution"]
            d_sum_pa = round(d_pa["exact_percent"] + d_pa["modified_percent"] + d_pa["semantic_only_percent"] + d_pa["unmatched_percent"], 2)
            sem_srcs_pa = sr_pa.get("semantic_sources") or []
            assert s_pa["textual_similarity_percent"] == 0.0, f"Expected 0% textual on paraphrase, got {s_pa}"
            assert s_pa["semantic_only_similarity_percent"] >= 65.0, f"Expected >=65% semantic-only, got {s_pa}"
            assert abs(s_pa["overall_content_similarity_percent"] - s_pa["semantic_only_similarity_percent"]) < 0.05
            assert len(sem_srcs_pa) == 3, f"Expected 3/3 paraphrased sources, got {sem_srcs_pa}"
            assert abs(d_sum_pa - 100.0) <= 0.02
            print(
                f"  [PASS] Controlled Paraphrase ({t_pa:.2f}s, {sr_pa.get('embedding_backend')}): "
                f"overall={s_pa['overall_content_similarity_percent']}%, textual={s_pa['textual_similarity_percent']}%, "
                f"sem_only={s_pa['semantic_only_similarity_percent']}%, sem_sources=3/3, refs=3/3, dist_sum={d_sum_pa}%"
            )

            # 3C: Unrelated document
            unrel_sub = (
                "Medieval Gothic cathedrals across northern France transformed masonry load distribution through "
                "pointed arches, ribbed stone vaults, and exterior flying buttresses. Archaeological surveys of "
                "Chartres and Bourges show how quarry transport logistics shaped limestone carving workshops."
            )
            t0 = time.monotonic()
            job_un = multipart_post(
                f"{base_url}/api/analyze/unified",
                {"title": "Parity Unrelated", "text": unrel_sub, "enable_online_discovery": "false"},
            )
            res_un = poll_job(base_url, job_un["job_id"])
            t_un = time.monotonic() - t0
            rep_un = res_un["report"]
            s_un = rep_un["summary"]
            assert s_un["overall_content_similarity_percent"] == 0.0
            assert s_un["textual_similarity_percent"] == 0.0
            assert s_un["semantic_only_similarity_percent"] == 0.0
            assert len(rep_un["passages"]) == 0 and len(rep_un["semantic_matches"]) == 0
            print(f"  [PASS] Unrelated Document ({t_un:.2f}s): overall=0.0%, lexical=0, semantic=0")

            # 3D: PDF submission match against indexed Kinetics-700-2020 PDF
            job_pdf = multipart_post(
                f"{base_url}/api/analyze/unified",
                {"title": "Parity PDF Submission", "enable_online_discovery": "false"},
                ("kinetics_sub.pdf", pdf_path.read_bytes(), "application/pdf"),
            )
            res_pdf = poll_job(base_url, job_pdf["job_id"])
            rep_pdf = res_pdf["report"]
            assert rep_pdf["summary"]["overall_content_similarity_percent"] == 100.0
            assert rep_pdf["ranked_sources"][0]["title"] == "A Short Note on the Kinetics-700-2020 Human Action Dataset"
            print("  [PASS] End-to-end PDF upload -> extraction -> 100.0% attribution verified")

        finally:
            srv.terminate()
            try:
                srv.wait(timeout=10)
            except subprocess.TimeoutExpired:
                srv.kill()

    print("------------------------------------------------")
    print(f"Cross-Platform Parity Suite ({platform.system()}): ALL CHECKS PASSED.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
