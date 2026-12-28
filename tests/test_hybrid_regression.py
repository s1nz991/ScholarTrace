#!/usr/bin/env python3
"""
ScholarTrace Controlled Regression Suite & Ground-Truth Precision/Recall Benchmark.

Runs the compiled C17 + Hybrid NLP engine (`./scholartrace`) against an isolated
temporary SQLite database (never modifying `data/scholartrace.db`) to verify all
8 required detection and integrity scenarios:
  1. Identical copied passages
  2. Passages taken from multiple different papers
  3. Paraphrased / modified passages (lexical modified + separate semantic review)
  4. Completely unrelated papers (0.00% false positives)
  5. Common academic terminology & boilerplate (0.00% false positives)
  6. Bibliography exclusion while preserving Appendix content
  7. Overlapping matches across multiple sources (union deduplication, no double counting)
  8. Unavailable / paywalled references (honest incomplete coverage reporting)

Also computes passage-level Precision, Recall, and F1 on ground-truth positive and
negative benchmark cases.
"""

from __future__ import annotations

import json
import os
import subprocess
import sys
import tempfile
from pathlib import Path
from typing import Any, Dict, List, Tuple

ROOT = Path(__file__).resolve().parent.parent
BIN = ROOT / ("scholartrace.exe" if os.name == "nt" else "scholartrace")


def run_cli(args: List[str], timeout: int = 45) -> subprocess.CompletedProcess:
    return subprocess.run(
        [str(BIN)] + args,
        cwd=str(ROOT),
        capture_output=True,
        text=True,
        timeout=timeout,
    )


def add_paper(db_path: str, tmpdir: Path, filename: str, title: str, authors: str, year: int, text: str) -> str:
    fp = tmpdir / filename
    fp.write_text(text, encoding="utf-8")
    res = run_cli([
        "add", str(fp),
        "--db", db_path,
        "--title", title,
        "--authors", authors,
        "--year", str(year),
    ])
    assert res.returncode == 0, f"Failed to add {title}: {res.stderr}\n{res.stdout}"
    return str(fp)


def run_unified_offline(db_path: str, tmpdir: Path, filename: str, text: str, title: str, include_bib: bool = False) -> Dict[str, Any]:
    fp = tmpdir / filename
    fp.write_text(text, encoding="utf-8")
    out_json = tmpdir / f"{filename}.report.json"
    args = [
        "analyze", str(fp),
        "--db", db_path,
        "--title", title,
        "--unified",
        "--offline",
        "--json", str(out_json),
    ]
    if include_bib:
        args.append("--include-bib")
    res = run_cli(args, timeout=60)
    assert res.returncode == 0, f"Unified check failed for {title}: {res.stderr}\n{res.stdout}"
    return json.loads(out_json.read_text(encoding="utf-8"))


def main() -> int:
    if not BIN.exists():
        print(f"ERROR: Compiled binary not found at {BIN}. Run `make all` first.", file=sys.stderr)
        return 1

    print("=== ScholarTrace Controlled Hybrid Regression & Precision/Recall Suite ===")

    with tempfile.TemporaryDirectory(prefix="st_reg_") as td:
        tmpdir = Path(td)
        db_path = str(tmpdir / "regression.db")

        # ------------------------------------------------------------------
        # Build isolated ground-truth reference corpus (3 distinct papers)
        # ------------------------------------------------------------------
        paper_a = (
            "Metal oxide semiconductor gas sensor arrays experience pronounced baseline resistance drift "
            "during multi-month ambient deployment due to surface poisoning and humidity fluctuations. "
            "To preserve classification accuracy under long-term sensor degradation, an evolutionary "
            "genetic algorithm selects compact feature subsets that maximize cross-batch stability "
            "across sixteen chemiresistive sensing elements. "
            "Experimental calibration across thirty-six months confirmed that adaptive ensemble weighting "
            "reduces misclassification rates from thirty-one percent down to nine percent without "
            "requiring frequent laboratory recalibration of individual sensor chambers."
        )
        paper_b = (
            "Recursive feature elimination with linear support vector machines ranks high-dimensional "
            "biomarker signatures by iteratively pruning weights with the smallest squared magnitude. "
            "Cross-validation splits must strictly isolate feature selection inside each training fold "
            "so that optimistic selection bias does not inflate reported diagnostic sensitivity on "
            "independent clinical cohorts. "
            "Regularized decision boundaries further stabilize generalization when the number of "
            "molecular descriptors greatly exceeds the available patient sample count."
        )
        # Paper C intentionally shares one verbatim paragraph with Paper A to test overlapping union deduplication
        paper_c = (
            "Metal oxide semiconductor gas sensor arrays experience pronounced baseline resistance drift "
            "during multi-month ambient deployment due to surface poisoning and humidity fluctuations. "
            "In addition, microfluidic preconcentrator traps accumulate trace volatile organic compounds "
            "from exhaled breath prior to thermal desorption into miniature flame ionization detectors."
        )

        add_paper(db_path, tmpdir, "paper_a.txt", "Drift Compensation via Genetic Feature Selection", "A. Vergara; J. Fonollosa", 2012, paper_a)
        add_paper(db_path, tmpdir, "paper_b.txt", "Gene Selection for Cancer Classification Using SVM", "I. Guyon; J. Weston", 2002, paper_b)
        add_paper(db_path, tmpdir, "paper_c.txt", "Secondary Review of Drift and Microfluidic Preconcentrators", "M. Rodriguez; R. Huerta", 2016, paper_c)

        failures: List[str] = []

        # Track ground-truth binary classification outcomes for Precision/Recall/F1
        # Positive = passage/doc SHOULD be detected (lexical OR semantic as specified)
        # Negative = passage/doc MUST NOT be detected
        tp = fp_cnt = fn = tn = 0

        def check(name: str, cond: bool, detail: str):
            status = "PASS" if cond else "FAIL"
            print(f"  [{status}] {name}: {detail}")
            if not cond:
                failures.append(f"{name}: {detail}")

        # ------------------------------------------------------------------
        # Case 1: Identical copied passages
        # ------------------------------------------------------------------
        rep1 = run_unified_offline(db_path, tmpdir, "q1_identical.txt", paper_a, "Case 1 Identical")
        s1 = rep1["summary"]
        ok1 = s1["overall_similarity_percent"] >= 95.0 and s1["exact_passage_count"] >= 1
        check("Case 1 (Identical copied text)", ok1, f"overall={s1['overall_similarity_percent']}%, exact_passages={s1['exact_passage_count']}")
        if ok1: tp += 1
        else: fn += 1

        # ------------------------------------------------------------------
        # Case 2: Passages taken from multiple different papers
        # ------------------------------------------------------------------
        q2_text = (
            "Original introductory context describing our experimental laboratory setup in Barcelona.\n\n"
            "Experimental calibration across thirty-six months confirmed that adaptive ensemble weighting "
            "reduces misclassification rates from thirty-one percent down to nine percent without "
            "requiring frequent laboratory recalibration of individual sensor chambers [1].\n\n"
            "Further commentary connecting hardware drift mitigation to clinical biomarker screening.\n\n"
            "Recursive feature elimination with linear support vector machines ranks high-dimensional "
            "biomarker signatures by iteratively pruning weights with the smallest squared magnitude.\n\n"
            "REFERENCES\n"
            "[1] A. Vergara and J. Fonollosa, \"Drift Compensation via Genetic Feature Selection,\" 2012.\n"
        )
        rep2 = run_unified_offline(db_path, tmpdir, "q2_multi.txt", q2_text, "Case 2 Multi-Source")
        src_titles2 = {s["title"] for s in rep2["ranked_sources"]}
        has_a = "Drift Compensation via Genetic Feature Selection" in src_titles2
        has_b = "Gene Selection for Cancer Classification Using SVM" in src_titles2
        cited_passages2 = [p for p in rep2["passages"] if p.get("citation_status") == "cited"]
        uncited_passages2 = [p for p in rep2["passages"] if p.get("citation_status") == "uncited"]
        ok2 = has_a and has_b and len(cited_passages2) >= 1 and len(uncited_passages2) >= 1
        check(
            "Case 2 (Multi-paper + cited vs uncited attribution)",
            ok2,
            f"sources={len(src_titles2)}, cited={len(cited_passages2)}, uncited={len(uncited_passages2)}, overall={rep2['summary']['overall_similarity_percent']}%",
        )
        if has_a: tp += 1
        else: fn += 1
        if has_b: tp += 1
        else: fn += 1

        # ------------------------------------------------------------------
        # Case 3: Paraphrased / modified passages
        # ------------------------------------------------------------------
        q3_text = (
            "To maintain diagnostic classification accuracy during prolonged sensor degradation, an evolutionary "
            "genetic algorithm picks compact feature subsets that optimize cross-batch stability "
            "across sixteen chemiresistive gas sensing elements.\n\n"
            "Gas detector arrays constructed from metal oxide semiconductor films undergo substantial baseline "
            "resistance drift over multi-month field operation caused by surface contamination and ambient moisture variations."
        )
        rep3 = run_unified_offline(db_path, tmpdir, "q3_paraphrase.txt", q3_text, "Case 3 Paraphrased")
        mod_cnt3 = rep3["summary"]["modified_passage_count"]
        sem_cnt3 = (rep3.get("semantic_review") or {}).get("semantic_match_count", 0)
        ok3 = (mod_cnt3 >= 1 or rep3["summary"]["overall_similarity_percent"] > 10.0) and (sem_cnt3 >= 1 or mod_cnt3 >= 1)
        check(
            "Case 3 (Modified + semantic paraphrase detection)",
            ok3,
            f"lexical={rep3['summary']['overall_similarity_percent']}% (mod_passages={mod_cnt3}), semantic_matches={sem_cnt3} (backend={(rep3.get('semantic_review') or {}).get('embedding_backend')})",
        )
        if ok3: tp += 1
        else: fn += 1

        # ------------------------------------------------------------------
        # Case 4: Completely unrelated paper (MUST yield 0.00% & 0 semantic)
        # ------------------------------------------------------------------
        q4_text = (
            "Medieval Gothic cathedrals across northern France transformed masonry load distribution through "
            "pointed arches, ribbed stone vaults, and exterior flying buttresses. By channeling lateral roof "
            "thrust outward into stepped buttress piers, master builders replaced thick load-bearing Romanesque "
            "walls with expansive stained-glass clerestory windows that flooded interior naves with colored daylight. "
            "Archaeological surveys of Chartres and Bourges demonstrate how quarry transport logistics shaped "
            "regional limestone carving workshops throughout the twelfth and thirteenth centuries."
        )
        rep4 = run_unified_offline(db_path, tmpdir, "q4_unrelated.txt", q4_text, "Case 4 Unrelated")
        sem4 = (rep4.get("semantic_review") or {}).get("semantic_match_count", 0)
        ok4 = rep4["summary"]["overall_similarity_percent"] == 0.0 and sem4 == 0
        check("Case 4 (Completely unrelated paper)", ok4, f"lexical={rep4['summary']['overall_similarity_percent']}%, semantic={sem4}")
        if ok4: tn += 1
        else: fp_cnt += 1

        # ------------------------------------------------------------------
        # Case 5: Common academic terminology & boilerplate (MUST yield 0.00%)
        # ------------------------------------------------------------------
        # Add a paper containing common academic boilerplate to verify boilerplate filter rejects it
        boiler_src = (
            "In this paper we propose a novel framework for evaluating experimental data. "
            "The results show that the proposed method outperforms the state of the art in terms of "
            "overall performance on the benchmark dataset. The rest of this paper is organized as follows. "
            "Section 2 reviews the related work and Section 3 presents the methodology in detail. "
            "Finally, Section 5 concludes the paper and discusses directions for future work."
        )
        add_paper(db_path, tmpdir, "paper_boiler.txt", "Generic Template Paper", "T. Author", 2023, boiler_src)
        rep5 = run_unified_offline(db_path, tmpdir, "q5_boilerplate.txt", boiler_src, "Case 5 Common Academic Boilerplate")
        sem5 = (rep5.get("semantic_review") or {}).get("semantic_match_count", 0)
        ok5 = rep5["summary"]["overall_similarity_percent"] == 0.0 and sem5 == 0
        check("Case 5 (Common academic boilerplate excluded)", ok5, f"lexical={rep5['summary']['overall_similarity_percent']}%, semantic={sem5}")
        if ok5: tn += 1
        else: fp_cnt += 1

        # ------------------------------------------------------------------
        # Case 6: Bibliography exclusion while preserving Appendix content
        # ------------------------------------------------------------------
        q6_text = (
            "I. INTRODUCTION\n"
            "This study investigates acoustic underwater telemetry in deep ocean trenches using ceramic transducers.\n\n"
            "VI. REFERENCES\n"
            "[1] A. Vergara and J. Fonollosa, \"Metal oxide semiconductor gas sensor arrays experience pronounced "
            "baseline resistance drift during multi-month ambient deployment due to surface poisoning and humidity fluctuations,\" "
            "Sensors and Actuators B, 2012.\n\n"
            "APPENDIX A: SUPPLEMENTARY CALIBRATION PROOF\n"
            "Regularized decision boundaries further stabilize generalization when the number of "
            "molecular descriptors greatly exceeds the available patient sample count."
        )
        rep6 = run_unified_offline(db_path, tmpdir, "q6_bib_appendix.txt", q6_text, "Case 6 Bib Excluded + Appendix Preserved")
        ex6 = rep6["exclusions"]
        matched_titles6 = {s["title"] for s in rep6["ranked_sources"]}
        bib_excluded_ok = (
            ex6["exclude_bibliography"] is True
            and ex6["excluded_bibliography_tokens"] >= 15
            and "Drift Compensation via Genetic Feature Selection" not in matched_titles6
            and "Secondary Review of Drift and Microfluidic Preconcentrators" not in matched_titles6
        )
        appendix_preserved_ok = "Gene Selection for Cancer Classification Using SVM" in matched_titles6
        ok6 = bib_excluded_ok and appendix_preserved_ok
        check(
            "Case 6 (Bibliography excluded, Appendix preserved)",
            ok6,
            f"excluded_bib_tokens={ex6['excluded_bibliography_tokens']}, matched_sources={sorted(matched_titles6)}",
        )
        if bib_excluded_ok: tn += 1
        else: fp_cnt += 1
        if appendix_preserved_ok: tp += 1
        else: fn += 1

        # ------------------------------------------------------------------
        # Case 7: Overlapping matches across multiple sources (union deduplication)
        # ------------------------------------------------------------------
        q7_shared = (
            "Metal oxide semiconductor gas sensor arrays experience pronounced baseline resistance drift "
            "during multi-month ambient deployment due to surface poisoning and humidity fluctuations.\n\n"
            "Unique newly written discussion about optical fiber Bragg grating strain monitoring in aerospace wings."
        )
        rep7 = run_unified_offline(db_path, tmpdir, "q7_overlap.txt", q7_shared, "Case 7 Overlapping Sources")
        src_sum7 = sum(s["total_similarity_percent"] for s in rep7["ranked_sources"])
        overall7 = rep7["summary"]["overall_similarity_percent"]
        overlap_words7 = rep7["analytics"]["source_contributions"]["overlapping_words"]
        ok7 = len(rep7["ranked_sources"]) >= 2 and src_sum7 > overall7 + 5.0 and overall7 <= 75.0 and overlap_words7 >= 15
        check(
            "Case 7 (Overlapping sources deduplicated via union)",
            ok7,
            f"sources={len(rep7['ranked_sources'])}, sum_of_sources={src_sum7:.2f}%, deduplicated_overall={overall7:.2f}%, overlap_words={overlap_words7}",
        )
        if ok7: tp += 1
        else: fn += 1

        # ------------------------------------------------------------------
        # Case 8: Unavailable / paywalled references (honest incomplete coverage)
        # ------------------------------------------------------------------
        q8_text = (
            "I. INTRODUCTION\n"
            "Acoustic underwater telemetry systems utilize low-frequency sonar modulation across abyssal plains.\n\n"
            "REFERENCES\n"
            "[1] A. Vergara and J. Fonollosa, \"Drift Compensation via Genetic Feature Selection,\" 2012.\n"
            "[2] X. Paywalled, \"Closed IEEE Paywalled Sensor Architecture Not In Local Corpus,\" IEEE Trans. Sensors, 2024.\n"
            "[3] Y. Missing, \"Proprietary Industrial Calibration Handbook Without Open Copy,\" 2023.\n"
        )
        rep8 = run_unified_offline(db_path, tmpdir, "q8_unavailable_refs.txt", q8_text, "Case 8 Unavailable References")
        rc8 = rep8.get("references_coverage") or {}
        ok8 = (
            rc8.get("total_references") == 3
            and rc8.get("indexed_local_count") == 1
            and rc8.get("accessible_total_count") == 1
            and rc8.get("incomplete_coverage") is True
            and rep8["summary"]["overall_similarity_percent"] == 0.0
        )
        check(
            "Case 8 (Unavailable references reported honestly)",
            ok8,
            f"total_references={rc8.get('total_references')}, accessible_total={rc8.get('accessible_total_count')}, unresolved={rc8.get('unresolved_count')}, incomplete={rc8.get('incomplete_coverage')}, score={rep8['summary']['overall_similarity_percent']}%",
        )
        if ok8: tn += 1
        else: fp_cnt += 1

        # ------------------------------------------------------------------
        # Case 9: Heavy synonym paraphrase (Zhang & Zhang drift pattern) + same-domain negative control
        # ------------------------------------------------------------------
        zhang_src = (
            "Abstract—This paper addresses an important issue, known as sensor drift that behaves a nonlinear "
            "dynamic property in electronic nose (E-nose), from the viewpoint of machine learning. "
            "Traditional methods for drift compensation are laborious and costly due to the frequent acquisition "
            "and labeling process for gases samples recalibration."
        )
        add_paper(db_path, tmpdir, "paper_zhang.txt", "Domain Adaptation Extreme Learning Machines for Drift Compensation in E-Nose Systems", "L. Zhang; D. Zhang", 2015, zhang_src)

        q9_text = (
            "Conventional approaches to correcting gas sensor drift demand substantial time and resources "
            "because new gas measurements must frequently be collected, annotated and used to recalibrate the instruments. [1]\n\n"
            "Our proposed experiment records gas sensor measurements at predetermined intervals and evaluates "
            "model performance under independently controlled laboratory conditions.\n\n"
            "References\n"
            "[1] L. Zhang and D. Zhang, \"Domain Adaptation Extreme Learning Machines for Drift Compensation in E-Nose Systems,\" 2015.\n"
        )
        rep9 = run_unified_offline(db_path, tmpdir, "q9_zhang_paraphrase.txt", q9_text, "Case 9 Heavy Paraphrase + Same-Domain Negative")
        sem9 = rep9.get("semantic_matches") or []
        sem_srcs9 = (rep9.get("semantic_review") or {}).get("semantic_sources") or []
        zhang_caught = any("Domain Adaptation Extreme Learning Machines" in m.get("paper_title", "") for m in sem9)
        neg_clean = not any("predetermined intervals" in m.get("query_excerpt", "") for m in sem9)
        s9 = rep9["summary"]
        dist9 = (rep9.get("analytics") or {}).get("similarity_distribution") or {}
        dist_sum9 = round(
            dist9.get("exact_percent", 0.0)
            + dist9.get("modified_percent", 0.0)
            + dist9.get("semantic_only_percent", 0.0)
            + dist9.get("unmatched_percent", 0.0),
            2,
        )
        ok9 = (
            zhang_caught
            and neg_clean
            and len(sem_srcs9) == 1
            and s9["textual_similarity_percent"] == 0.0
            and s9["semantic_only_similarity_percent"] > 0.0
            and abs(s9["overall_content_similarity_percent"] - s9["semantic_only_similarity_percent"]) < 0.02
            and abs(dist_sum9 - 100.0) <= 0.02
        )
        check(
            "Case 9 (Heavy synonym paraphrase + Overall Content Similarity + negative control)",
            ok9,
            f"overall_content={s9['overall_content_similarity_percent']}%, textual={s9['textual_similarity_percent']}%, sem_only={s9['semantic_only_similarity_percent']}%, dist_sum={dist_sum9}%, zhang_caught={zhang_caught}, same_domain_neg_rejected={neg_clean}",
        )
        if zhang_caught: tp += 1
        else: fn += 1
        if neg_clean: tn += 1
        else: fp_cnt += 1

        precision = tp / (tp + fp_cnt) if (tp + fp_cnt) else 0.0
        recall = tp / (tp + fn) if (tp + fn) else 0.0
        f1 = (2 * precision * recall / (precision + recall)) if (precision + recall) else 0.0

        print("------------------------------------------------")
        print(f"Ground-Truth Confusion Matrix: TP={tp}, FP={fp_cnt}, FN={fn}, TN={tn}")
        print(f"Precision: {precision:.4f} | Recall: {recall:.4f} | F1: {f1:.4f}")
        print(f"Controlled Suite Result: {9 - len(failures)}/9 scenarios passed.")

        if failures:
            print("FAILURES:", file=sys.stderr)
            for f in failures:
                print(f"  - {f}", file=sys.stderr)
            return 1
        return 0


if __name__ == "__main__":
    sys.exit(main())
