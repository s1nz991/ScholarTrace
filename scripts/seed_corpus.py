#!/usr/bin/env python3
"""Seed the ScholarTrace reference repository with real open-access arXiv papers.

Downloads full-text PDFs and verified bibliographic metadata directly from arXiv
(never substituting abstracts for full text). Records source URLs and open-access
licensing notes in `data/metadata/seeded_corpus.json`.
"""

from __future__ import annotations

import json
import sys
import time
from pathlib import Path

PROJECT_ROOT = Path(__file__).resolve().parents[1]
BACKEND_DIR = PROJECT_ROOT / "backend"
if str(BACKEND_DIR) not in sys.path:
    sys.path.insert(0, str(BACKEND_DIR))

from app.database import DEFAULT_DATA_DIR
from app.services.document_parser import DocumentParseError, parse_pdf_bytes, save_uploaded_bytes
from app.services.paper_importer import PaperImportError, fetch_arxiv_paper
from app.services.paper_repository import PaperRepository

# 15 well-known, compact-to-medium open-access arXiv papers across CS, Algorithms, ML, IR, and Systems
SEED_ARXIV_IDS = [
    "1706.03762",  # Attention Is All You Need (Vaswani et al., 2017)
    "1810.04805",  # BERT: Pre-training of Deep Bidirectional Transformers (Devlin et al., 2018)
    "1512.03385",  # Deep Residual Learning for Image Recognition (He et al., 2015)
    "1412.6980",   # Adam: A Method for Stochastic Optimization (Kingma & Ba, 2014)
    "1301.3781",   # Efficient Estimation of Word Representations in Vector Space (Mikolov et al., 2013)
    "1409.0473",   # Neural Machine Translation by Jointly Learning to Align and Translate (Bahdanau et al., 2014)
    "1603.02754",  # XGBoost: A Scalable Tree Boosting System (Chen & Guestrin, 2016)
    "1609.02907",  # Semi-Supervised Classification with Graph Convolutional Networks (Kipf & Welling, 2016)
    "1710.10903",  # Graph Attention Networks (Velickovic et al., 2017)
    "2005.11401",  # Retrieval-Augmented Generation for Knowledge-Intensive NLP Tasks (Lewis et al., 2020)
    "1505.04597",  # U-Net: Convolutional Networks for Biomedical Image Segmentation (Ronneberger et al., 2015)
    "1406.2661",   # Generative Adversarial Networks (Goodfellow et al., 2014)
    "2106.09685",  # LoRA: Low-Rank Adaptation of Large Language Models (Hu et al., 2021)
    "1207.0580",   # Improving neural networks by preventing co-adaptation of feature detectors (Hinton et al., 2012)
    "1502.03167",  # Batch Normalization: Accelerating Deep Network Training (Ioffe & Szegedy, 2015)
]


def seed_corpus(arxiv_ids: list[str] | None = None, delay_seconds: float = 1.5) -> dict:
    ids = arxiv_ids or SEED_ARXIV_IDS
    repo = PaperRepository()
    repo.initialize()
    papers_dir = DEFAULT_DATA_DIR / "papers"
    metadata_path = DEFAULT_DATA_DIR / "metadata" / "seeded_corpus.json"
    metadata_path.parent.mkdir(parents=True, exist_ok=True)

    succeeded: list[dict] = []
    skipped_existing: list[str] = []
    failed: list[dict] = []

    for idx, arxiv_id in enumerate(ids, start=1):
        abs_url = f"https://arxiv.org/abs/{arxiv_id}"
        existing = repo.find_by_source_url(abs_url)
        if existing is not None:
            print(f"[{idx}/{len(ids)}] Already indexed: {arxiv_id} — {existing['title']}")
            skipped_existing.append(arxiv_id)
            succeeded.append(existing)
            continue

        print(f"[{idx}/{len(ids)}] Fetching arXiv:{arxiv_id} (metadata + full-text PDF)...")
        try:
            imported = fetch_arxiv_paper(arxiv_id, timeout_seconds=45.0)
            parsed = parse_pdf_bytes(imported.pdf_bytes)
            safe_name = f"arxiv_{arxiv_id.replace('/', '_')}.pdf"
            saved_path = save_uploaded_bytes(papers_dir, safe_name, imported.pdf_bytes)
            meta = repo.add_paper(
                title=imported.title,
                authors=imported.authors,
                pages=parsed.pages,
                file_format="pdf",
                source_type="arxiv_open_access",
                year=imported.year,
                doi=imported.doi,
                source_url=imported.source_url,
                license_info=imported.license,
                original_filename=safe_name,
                stored_file_path=str(saved_path),
            )
            print(
                f"    -> Indexed '{meta['title']}' ({meta['year']}) | "
                f"{meta['page_count']} pages, {meta['token_count']} tokens, "
                f"{meta['fingerprint_count']} fingerprints"
            )
            succeeded.append(meta)
        except (PaperImportError, DocumentParseError, Exception) as exc:
            print(f"    !! Failed arXiv:{arxiv_id}: {exc}")
            failed.append({"arxiv_id": arxiv_id, "error": str(exc)})

        if idx < len(ids):
            time.sleep(delay_seconds)

    summary = {
        "total_attempted": len(ids),
        "total_indexed_in_run": len(succeeded),
        "skipped_already_indexed": len(skipped_existing),
        "failed_count": len(failed),
        "failed": failed,
        "repository_stats": repo.get_stats(),
        "papers": succeeded,
    }
    metadata_path.write_text(json.dumps(summary, indent=2), encoding="utf-8")
    print(f"\nCorpus seeding complete. Indexed: {len(succeeded)}/{len(ids)}. Manifest saved to {metadata_path}")
    return summary


if __name__ == "__main__":
    seed_corpus()
