#!/usr/bin/env python3
"""
ScholarTrace Hybrid NLP Engine (v3.1)
Provides:
  1. Sentence & paragraph/window segmentation with exact character offsets and 1-based page
     mapping (excluding bibliography while preserving appendices, filtering table/citation noise).
  2. Sequence alignment for modified / lightly paraphrased passages across cited full-text
     sources, priority sources, and topically relevant local repository papers.
  3. Sentence-level and paragraph-level dense semantic embedding comparison
     (FastEmbed ONNX BAAI/bge-small-en-v1.5 or Sentence-Transformers all-MiniLM-L6-v2, with
     calibrated pure-Python concept TF-IDF fallback) using BOTH absolute cosine similarity and
     background contrast margin, strictly prioritizing all cited full-text sources.
  4. Separate deduplicated semantic source contribution breakdown (`semantic_sources`) strictly
     separated from lexical textual similarity.
"""

import argparse
import hashlib
import json
import math
import os
import re
import sqlite3
import sys
import time
import zlib
from collections import Counter, defaultdict
from typing import Any, Dict, List, Optional, Set, Tuple

PREPROC_VERSION = "v3.2"

STOP_WORDS = {
    "a", "about", "above", "across", "after", "again", "against", "al", "all", "almost", "alone",
    "along", "already", "also", "although", "always", "am", "among", "an", "and", "another",
    "any", "anybody", "anyone", "anything", "anywhere", "are", "aren", "arent", "around", "as", "at",
    "back", "be", "became", "because", "become", "becomes", "been", "before", "being", "below",
    "between", "both", "but", "by", "can", "cannot", "cant", "could", "couldn", "couldnt", "did",
    "didn", "didnt", "do", "does", "doesn", "doesnt", "doing", "don", "done", "dont", "down",
    "during", "each", "eg", "either", "else", "enough", "et", "etc", "even", "ever", "every", "few",
    "fig", "figure", "first", "for", "found", "from", "further", "get", "give", "given", "go", "had",
    "hadnt", "has", "hasn", "hasnt", "have", "haven", "havent", "having", "he", "her", "here",
    "hers", "herself", "him", "himself", "his", "how", "however", "i", "ie", "if", "in", "indeed",
    "into", "is", "isn", "isnt", "it", "its", "itself", "just", "keep", "known", "last", "least",
    "less", "let", "like", "likely", "ll", "made", "make", "makes", "many", "may", "me", "might",
    "more", "moreover", "most", "mostly", "much", "must", "my", "myself", "namely", "near",
    "neither", "never", "new", "next", "no", "nobody", "non", "none", "nor", "not", "nothing",
    "now", "nowhere", "of", "off", "often", "on", "once", "one", "only", "onto", "or", "other",
    "others", "otherwise", "our", "ours", "ourselves", "out", "over", "own", "paper", "part", "per",
    "perhaps", "put", "quite", "rather", "re", "really", "regarding", "same", "say", "section",
    "see", "seem", "seemed", "seeming", "seems", "several", "shall", "she", "should", "shouldnt",
    "show", "shown", "shows", "since", "so", "some", "somehow", "someone", "something", "sometimes",
    "somewhere", "still", "study", "such", "table", "take", "taken", "than", "that", "thats", "the",
    "their", "theirs", "them", "themselves", "then", "thence", "there", "thereafter", "thereby",
    "therefore", "therein", "theres", "thereupon", "these", "they", "theyre", "this", "those",
    "though", "three", "through", "throughout", "thru", "thus", "to", "together", "too", "toward",
    "towards", "two", "under", "until", "up", "upon", "us", "use", "used", "using", "ve", "very",
    "via", "was", "wasn", "wasnt", "we", "well", "were", "weren", "werent", "what", "whatever",
    "when", "whence", "whenever", "where", "whereafter", "whereas", "whereby", "wherein",
    "whereupon", "wherever", "whether", "which", "while", "whither", "who", "whoever", "whole",
    "whom", "whose", "why", "will", "with", "within", "without", "won", "wont", "work", "would",
    "wouldn", "wouldnt", "yet", "you", "your", "yours", "yourself", "yourselves",
}

GENERIC_ACADEMIC_WORDS = {
    "accuracy", "algorithm", "algorithms", "analysis", "approach", "approaches", "art", "average",
    "based", "benchmark", "comparison", "conclude", "concludes", "conclusion", "data", "dataset",
    "datasets", "demonstrate", "demonstrates", "detail", "details", "different", "direction",
    "directions", "discuss", "discusses", "discussion", "effective", "error", "evaluate",
    "evaluated", "evaluating", "evaluation", "example", "experiment", "experimental", "experiments",
    "feature", "features", "finally", "follow", "follows", "framework", "future", "high", "higher",
    "important", "improve", "improved", "improvement", "input", "introduction", "large", "level",
    "low", "lower", "method", "methodology", "methods", "metric", "metrics", "model", "models",
    "novel", "number", "obtained", "optimal", "order", "organized", "outperform", "outperforms",
    "output", "overall", "paper", "parameter", "parameters", "performance", "present", "presented",
    "presents", "previous", "problem", "process", "propose", "proposed", "rate", "real", "recent",
    "related", "remainder", "rest", "result", "results", "review", "reviews", "sample", "samples",
    "section", "sections", "set", "show", "shows", "significant", "similar", "small", "standard",
    "state", "study", "system", "systems", "task", "tasks", "technique", "techniques", "term",
    "terms", "test", "testing", "time", "total", "training", "type", "value", "values", "various",
    "validation", "work", "works",
}

BOILERPLATE_PHRASES = (
    "in this paper we propose",
    "in this paper we present",
    "in this study we investigate",
    "in this work we propose",
    "the remainder of this paper is organized as follows",
    "the rest of this paper is organized as follows",
    "this paper is organized as follows",
    "to the best of our knowledge",
    "the experimental results show that",
    "the experimental results demonstrate that",
    "in order to evaluate the performance of",
    "compared with the state of the art",
    "all rights reserved",
    "creative commons attribution license",
    "preprint submitted to",
)

# Irregular plurals & general academic/technical synonym canonicalization
SYNONYM_MAP = {
    # Irregular / short morphological variants
    "gases": "gas", "gas": "gas",
    "noses": "nose", "nose": "nose", "enose": "olfact",
    "analyses": "analys", "analysis": "analys",
    "matrices": "matrix", "indices": "index",
    # Usage / demonstration verbs
    "utilize": "use", "utilizing": "use", "utilized": "use", "employ": "use", "employed": "use",
    "employing": "use", "leverage": "use", "leveraging": "use", "leveraged": "use",
    "demonstrate": "show", "demonstrates": "show", "demonstrated": "show", "indicate": "show",
    "indicates": "show", "illustrate": "show", "illustrates": "show", "reveal": "show",
    # Improvement / reduction / compensation
    "enhance": "improve", "enhances": "improve", "enhanced": "improve", "boost": "improve",
    "advance": "improve", "advances": "improve", "advancement": "improve", "progress": "improve",
    "improvement": "improve", "improvements": "improve",
    "decrease": "reduce", "decreases": "reduce", "decreased": "reduce", "diminish": "reduce",
    "minimize": "reduce", "lower": "reduce",
    "mitigate": "compens", "mitigating": "compens", "mitigation": "compens",
    "counteract": "compens", "counteracting": "compens", "counteraction": "compens",
    "correct": "compens", "corrects": "compens", "correcting": "compens", "correction": "compens",
    "compensate": "compens", "compensating": "compens", "compensation": "compens",
    # Calibration / recalibration family
    "calibrate": "calibrat", "calibrated": "calibrat", "calibrating": "calibrat", "calibration": "calibrat",
    "recalibrate": "calibrat", "recalibrated": "calibrat", "recalibrating": "calibrat", "recalibration": "calibrat",
    # Labeling / annotation / supervision family
    "label": "label", "labels": "label", "labeled": "label", "labelled": "label", "labeling": "label", "labelling": "label",
    "annotate": "label", "annotated": "label", "annotating": "label", "annotation": "label", "annotations": "label",
    "supervised": "label",
    "unlabeled": "unlabel", "unlabelled": "unlabel", "unsupervised": "unlabel",
    # Collection / acquisition family
    "acquire": "acquir", "acquired": "acquir", "acquiring": "acquir", "acquisition": "acquir",
    "collect": "acquir", "collected": "acquir", "collecting": "acquir", "collection": "acquir",
    "gather": "acquir", "gathered": "acquir", "gathering": "acquir",
    # Traditional / conventional & approaches / methods
    "traditional": "tradit", "conventional": "tradit", "classical": "tradit",
    "approach": "method", "approaches": "method", "method": "method", "methods": "method",
    "technique": "method", "techniques": "method", "procedure": "method", "procedures": "method",
    # Cost / effort family
    "laborious": "costly", "costly": "costly", "expensive": "costly", "burdensome": "costly",
    "tedious": "costly", "demanding": "costly", "resources": "costly", "resource": "costly",
    # Measurements / samples / instruments / sensors
    "measurement": "sample", "measurements": "sample", "sample": "sample", "samples": "sample",
    "sampling": "sample", "observation": "sample", "observations": "sample",
    "instrument": "sensor", "instruments": "sensor", "chemosensor": "sensor", "chemosensors": "sensor",
    "sensor": "sensor", "sensors": "sensor", "sensing": "sensor",
    "frequent": "frequent", "frequently": "frequent", "repeated": "frequent", "repeatedly": "frequent",
    "periodic": "frequent", "periodically": "frequent",
    # Olfaction / ML / optimization terms
    "classify": "classif", "classification": "classif", "classifier": "classif", "classifiers": "classif",
    "predict": "predict", "prediction": "predict", "predictions": "predict", "predictive": "predict",
    "subset": "subset", "subsets": "subset", "descriptor": "feature", "descriptors": "feature",
    "attribute": "feature", "attributes": "feature", "variable": "feature", "variables": "feature",
    "dimensional": "dimension", "dimensionality": "dimension", "dimensions": "dimension",
    "evolutionary": "evolut", "genetic": "genet", "chromosom": "chromosom", "population": "populat",
    "ensemble": "ensembl", "ensembles": "ensembl",
    "olfactory": "olfact", "olfaction": "olfact",
    "chemical": "chemic", "arrays": "array",
    "drifting": "drift", "drifted": "drift", "degradation": "drift", "aging": "drift",
    "poisoning": "poison",
    "accuracy": "accurac", "precision": "precis", "recall": "recal", "generalization": "generaliz",
    "overfitting": "overfit", "computational": "comput", "complexity": "complex",
    "architecture": "architect", "architectures": "architect", "mechanism": "mechan",
    "mechanisms": "mechan", "attention": "attent", "sequence": "sequenc", "sequences": "sequenc",
    "representation": "repres", "representations": "repres", "dependencies": "depend",
    "dependency": "depend", "optimization": "optim", "optimize": "optim", "optimized": "optim",
    "discriminative": "discrimin", "discrimination": "discrimin", "distinguish": "discrimin",
    "separability": "separ", "separation": "separ", "redundant": "redund", "redundancy": "redund",
    "irrelevant": "irrelev", "noise": "nois", "noisy": "nois",
    "microcircuitry": "circuit", "circuits": "circuit", "circuitry": "circuit", "circuit": "circuit",
    "miniaturization": "miniatur", "integration": "integr", "integrated": "integr", "integrating": "integr",
    "module": "library", "library": "library", "package": "library",
    "moderate": "medium", "moderately": "medium", "medium": "medium",
    "scale": "size", "sized": "size", "size": "size",
    "problem": "task", "problems": "task", "task": "task", "tasks": "task",
}

GENERIC_ACADEMIC_STEMS: Set[str] = set()

ABBREV_RE = re.compile(r"\b(?:et al|fig|figs|eq|eqs|sec|tab|vol|no|nos|pp|dr|mr|mrs|ms|prof|vs|e\.g|i\.e|etc|proc|conf)\.$", re.I)
WORD_RE = re.compile(r"[A-Za-z0-9]+")
CITATION_BRACKET_RE = re.compile(r"\[\s*\d+(?:\s*[-–,]\s*\d+)*\s*\]")


def light_stem(word: str) -> str:
    w = word.lower()
    if w in SYNONYM_MAP:
        return SYNONYM_MAP[w]
    if len(w) <= 4:
        return w
    # Handle common re- prefix when stem is in SYNONYM_MAP
    if w.startswith("re") and len(w) >= 7 and w[2:] in SYNONYM_MAP:
        return SYNONYM_MAP[w[2:]]
    for suf in ("ational", "tional", "ization", "fulness", "ousness", "iveness", "ements", "ement",
                "ments", "ment", "ities", "ility", "ations", "ation", "ators", "ator", "ising",
                "izing", "ised", "ized", "ingly", "edly", "iness", "ness", "less", "able", "ible",
                "ical", "ance", "ence", "ship", "ally", "ting", "ing", "ies", "ied", "ers", "ion",
                "ive", "ous", "ful", "al", "ic", "ed", "er", "es", "ly", "s"):
        if w.endswith(suf) and len(w) - len(suf) >= 4:
            cand = w[:-len(suf)]
            return SYNONYM_MAP.get(cand, cand)
    return w


for _gw in GENERIC_ACADEMIC_WORDS:
    GENERIC_ACADEMIC_STEMS.add(light_stem(_gw))


def tokenize_with_offsets(text: str) -> List[Tuple[str, int, int]]:
    return [(m.group(0).lower(), m.start(), m.end()) for m in WORD_RE.finditer(text)]


def is_meaningful(word: str) -> bool:
    if len(word) < 2 or word.isdigit() or word in STOP_WORDS:
        return False
    return any(c.isalpha() for c in word)


def is_noisy_fragment(raw: str, toks: List[Tuple[str, int, int]]) -> bool:
    """Filter out table rows, equation dumps, author/affiliation headers, and citation-list fragments."""
    if not toks:
        return True
    # Reject raw bibliography lines
    if re.match(r"^\s*\[\d+\]\s+[A-Z]\.", raw):
        return True
    # Reject author/university affiliation blocks (e.g. "Department of Computer Science ... College of Engineering")
    low_head = raw[:180].lower()
    if any(k in low_head for k in (
        "college of engineering", "department of computer", "department of electrical",
        "department of electronics", "institute of technology", "faculty of engineering",
        "university of ", "bengaluru, india", "corresponding author", "@gmail.", "@ieee.", "orcid:"
    )):
        return True
    # Reject dense bracket-citation tables like "Model ByteNet [18] Deep-Att [39] GNMT [38]"
    cites = len(CITATION_BRACKET_RE.findall(raw))
    if cites >= 3 and (cites / max(1, len(toks))) >= 0.12:
        return True
    # Reject high digit/symbol density (tables, numeric matrices)
    alpha_toks = [t[0] for t in toks if any(c.isalpha() for c in t[0])]
    if len(alpha_toks) < 8 or (len(alpha_toks) / max(1, len(toks))) < 0.62:
        return True
    # Reject lines with excessive short uppercase acronyms/headers (>45% capitalized words without verb/prose flow)
    raw_words = re.findall(r"[A-Za-z]+", raw)
    if len(raw_words) >= 8:
        title_or_caps = sum(1 for w in raw_words if w[0].isupper())
        if title_or_caps / len(raw_words) > 0.62:
            return True
    return False


def find_page_for_offset(offset: int, page_spans: List[Dict[str, int]]) -> int:
    if not page_spans:
        return 1
    lo, hi = 0, len(page_spans) - 1
    while lo <= hi:
        mid = (lo + hi) // 2
        sp = page_spans[mid]
        if offset < sp["char_start"]:
            hi = mid - 1
        elif offset >= sp["char_end"]:
            lo = mid + 1
        else:
            return int(sp["page"])
    return int(page_spans[0]["page"] if offset < page_spans[0]["char_start"] else page_spans[-1]["page"])


def make_text_unit(
    text: str,
    s: int,
    e: int,
    page_spans: List[Dict[str, int]],
    granularity: str = "sentence",
    min_tokens: int = 9,
    min_content: int = 5,
) -> Optional[Dict[str, Any]]:
    while s < e and text[s].isspace():
        s += 1
    while e > s and text[e - 1].isspace():
        e -= 1
    if e - s < 35:
        return None
    raw = text[s:e]
    toks = tokenize_with_offsets(raw)
    if len(toks) < min_tokens:
        return None
    if is_noisy_fragment(raw, toks):
        return None
    content = [t[0] for t in toks if is_meaningful(t[0])]
    if len(content) < min_content:
        return None
    stems = [light_stem(w) for w in content]
    clean = re.sub(r"-\s*\n\s*", "", raw)
    # Strip trailing standalone bracket citation tags like "[1]" or "[2]." for cleaner semantic embeddings
    clean_for_embed = re.sub(r"\s*\[\s*\d+(?:\s*[-–,]\s*\d+)*\s*\]", "", clean)
    clean_for_embed = re.sub(r"\s+", " ", clean_for_embed).strip()
    clean = re.sub(r"\s+", " ", clean).strip()
    return {
        "char_start": s,
        "char_end": e,
        "page_start": find_page_for_offset(s, page_spans),
        "page_end": find_page_for_offset(max(s, e - 1), page_spans),
        "text": clean_for_embed or clean,
        "raw_excerpt": raw.strip(),
        "tokens": [t[0] for t in toks],
        "tok_offsets": [(s + t[1], s + t[2]) for t in toks],
        "content": content,
        "stems": stems,
        "stem_set": set(stems),
        "granularity": granularity,
    }


def segment_sentences(
    text: str,
    page_spans: List[Dict[str, int]],
    bib_start: int = -1,
    bib_end: int = -1,
) -> List[Dict[str, Any]]:
    """Split text into clean sentences with exact char offsets and page numbers, skipping bibliography."""
    if not text:
        return []
    n = len(text)
    sentences: List[Dict[str, Any]] = []
    start = 0

    def flush(s: int, e: int) -> None:
        while s < e and text[s].isspace():
            s += 1
        if bib_start >= 0 and bib_end > bib_start and s >= bib_start and s < bib_end:
            return
        unit = make_text_unit(text, s, e, page_spans, granularity="sentence", min_tokens=9, min_content=5)
        if unit is not None:
            sentences.append(unit)

    i = 0
    while i < n:
        c = text[i]
        if c == "\f" or (c == "\n" and i + 1 < n and text[i + 1] == "\n"):
            flush(start, i)
            i += 1
            while i < n and text[i] in "\r\n\f ":
                i += 1
            start = i
            continue
        if c in ".!?":
            if c == "." and i > 0 and i + 1 < n and text[i - 1].isdigit() and text[i + 1].isdigit():
                i += 1
                continue
            prefix = text[max(start, i - 14):i + 1]
            if c == "." and (ABBREV_RE.search(prefix) or (i >= 2 and text[i - 1].isalpha() and not text[i - 2].isalpha())):
                i += 1
                continue
            j = i + 1
            while j < n and text[j] in "\"')]":
                j += 1
            # Also include trailing IEEE citation brackets like "[1]" or "[2]." on the same sentence
            k = j
            while k < n and text[k] == " ":
                k += 1
            if k < n and text[k] == "[":
                m_cb = CITATION_BRACKET_RE.match(text[k:min(n, k + 20)])
                if m_cb:
                    j = k + m_cb.end()
                    if j < n and text[j] == ".":
                        j += 1
            if j >= n or text[j].isspace():
                flush(start, j)
                start = j
                i = j
                continue
        i += 1
    if start < n:
        flush(start, n)
    return sentences


def build_paragraph_units(
    text: str,
    sents: List[Dict[str, Any]],
    page_spans: List[Dict[str, int]],
    max_units: int = 180,
) -> List[Dict[str, Any]]:
    """Build multi-sentence paragraph & 2-sentence sliding window units for paragraph-level semantic comparison."""
    units: List[Dict[str, Any]] = []
    if len(sents) < 2:
        return units

    seen_spans: Set[Tuple[int, int]] = set()

    # 1. Adjacent 2-sentence sliding windows within the same paragraph (no double newline between them)
    for i in range(len(sents) - 1):
        a = sents[i]
        b = sents[i + 1]
        gap_text = text[a["char_end"]:b["char_start"]]
        if "\n\n" in gap_text or "\f" in gap_text:
            continue
        if len(a["tokens"]) + len(b["tokens"]) > 130:
            continue
        span = (a["char_start"], b["char_end"])
        if span in seen_spans:
            continue
        u = make_text_unit(text, span[0], span[1], page_spans, granularity="paragraph", min_tokens=18, min_content=10)
        if u is not None:
            seen_spans.add(span)
            units.append(u)
            if len(units) >= max_units:
                return units

    # 2. Full contiguous paragraphs (3 to 5 sentences separated by single newlines/spaces)
    i = 0
    while i < len(sents) and len(units) < max_units:
        j = i
        tok_sum = len(sents[i]["tokens"])
        while j + 1 < len(sents) and (j - i + 1) < 5:
            gap_text = text[sents[j]["char_end"]:sents[j + 1]["char_start"]]
            if "\n\n" in gap_text or "\f" in gap_text:
                break
            if tok_sum + len(sents[j + 1]["tokens"]) > 160:
                break
            j += 1
            tok_sum += len(sents[j]["tokens"])
        if j - i >= 2:  # >= 3 sentences (2-sentence already covered above)
            span = (sents[i]["char_start"], sents[j]["char_end"])
            if span not in seen_spans:
                u = make_text_unit(text, span[0], span[1], page_spans, granularity="paragraph", min_tokens=28, min_content=14)
                if u is not None:
                    seen_spans.add(span)
                    units.append(u)
        i = j + 1

    return units


def is_boilerplate_text(tokens: List[str], specific_stems: int) -> bool:
    if specific_stems == 0:
        return True
    joined = " ".join(tokens)
    hits = sum(1 for bp in BOILERPLATE_PHRASES if bp in joined)
    if len(tokens) < 18 and hits >= 1 and specific_stems <= 2:
        return True
    if hits >= 2 and specific_stems <= 2:
        return True
    return False


def range_overlap_ratio(a_s: int, a_e: int, ranges: List[Tuple[int, int]], symmetric: bool = False) -> float:
    span = max(1, a_e - a_s)
    covered = 0
    max_sym = 0.0
    for r_s, r_e in ranges:
        ov_s = max(a_s, r_s)
        ov_e = min(a_e, r_e)
        if ov_e > ov_s:
            ov = ov_e - ov_s
            covered += ov
            if symmetric:
                r_span = max(1, r_e - r_s)
                sym = max(ov / span, ov / r_span)
                if sym > max_sym:
                    max_sym = sym
    direct = min(1.0, covered / span)
    return max(direct, max_sym) if symmetric else direct


def token_stem_lcs(seq_a: List[str], seq_b: List[str]) -> Tuple[int, List[int], List[int]]:
    """DP LCS over lightly stemmed tokens (bounded window <= 100 tokens for speed)."""
    la, lb = len(seq_a), len(seq_b)
    if la == 0 or lb == 0:
        return 0, [], []
    dp = [[0] * (lb + 1) for _ in range(la + 1)]
    for i in range(1, la + 1):
        wa = seq_a[i - 1]
        row = dp[i]
        prev = dp[i - 1]
        for j in range(1, lb + 1):
            if wa == seq_b[j - 1]:
                row[j] = prev[j - 1] + 1
            else:
                v1 = prev[j]
                v2 = row[j - 1]
                row[j] = v1 if v1 >= v2 else v2
    i, j = la, lb
    al_a: List[int] = []
    al_b: List[int] = []
    while i > 0 and j > 0:
        if seq_a[i - 1] == seq_b[j - 1]:
            al_a.append(i - 1)
            al_b.append(j - 1)
            i -= 1
            j -= 1
        elif dp[i - 1][j] >= dp[i][j - 1]:
            i -= 1
        else:
            j -= 1
    al_a.reverse()
    al_b.reverse()
    return len(al_a), al_a, al_b


def detect_bib_span_py(text: str) -> Tuple[int, int]:
    """Mirror C17 bibliography span detector (preserving trailing Appendix)."""
    n = len(text)
    min_pos = int(n * 0.10)
    if min_pos < 40 and n > 80:
        min_pos = 40
    bib_start = -1
    for m in re.finditer(r"(?im)^[ \t]*(?:(?:\d+\.?|[IVXL]+\.?)[ \t]+)?(?:references|bibliography|works cited|literature cited)[ \t:]*$", text):
        if m.start() >= min_pos:
            bib_start = m.start()
    if bib_start < 0:
        return -1, -1
    bib_end = n
    after_hdr = text.find("\n", bib_start)
    if after_hdr >= 0:
        app_m = re.search(r"(?im)^[ \t]*(?:(?:\d+\.?|[IVXL]+\.?)[ \t]+)?(?:appendix(?:\b|:)|appendices\b|supplementary material|supplementary information|annex\b)", text[after_hdr + 1:])
        if app_m:
            bib_end = after_hdr + 1 + app_m.start()
    return bib_start, bib_end


def select_candidate_papers(
    conn: sqlite3.Connection,
    cited_doc_ids: List[str],
    priority_doc_ids: List[str],
    query_top_terms: List[str],
    max_total_candidates: int = 40,
) -> List[Dict[str, Any]]:
    """Load 100% of cited full-text papers first, then other priority papers, then top BM25/keyword local papers."""
    cur = conn.cursor()
    cited_set = {did for did in cited_doc_ids if did}
    priority_set = {did for did in priority_doc_ids if did} | cited_set

    selected_ids: List[str] = []
    seen: Set[str] = set()
    # 1. ALL cited full-text sources (never truncated!)
    for did in cited_doc_ids:
        if did and did not in seen:
            selected_ids.append(did)
            seen.add(did)
    # 2. Other priority sources (online downloads + lexical matches)
    for did in priority_doc_ids:
        if did and did not in seen:
            selected_ids.append(did)
            seen.add(did)

    # 3. Topically relevant local repository papers
    if len(selected_ids) < max_total_candidates and query_top_terms:
        rows = cur.execute("SELECT id, title, abstract FROM papers WHERE indexed = 1").fetchall()
        scored: List[Tuple[float, str]] = []
        terms_l = [t.lower() for t in query_top_terms[:25]]
        for row in rows:
            pid = row[0]
            if pid in seen:
                continue
            hay = f"{row[1] or ''} {row[2] or ''}".lower()
            if not hay.strip():
                continue
            sc = 0.0
            for idx, term in enumerate(terms_l):
                if term in hay:
                    sc += (2.5 if idx < 10 else 1.2)
            if sc >= 3.5:
                scored.append((sc, pid))
        scored.sort(key=lambda x: (-x[0], x[1]))
        for _, pid in scored[: max(0, max_total_candidates - len(selected_ids))]:
            selected_ids.append(pid)
            seen.add(pid)

    papers: List[Dict[str, Any]] = []
    if not selected_ids:
        return papers

    placeholders = ",".join("?" for _ in selected_ids)
    sql = (
        f"SELECT id, title, authors_json, year, doi, source_url, source_type, full_text, page_spans_json, content_checksum "
        f"FROM papers WHERE id IN ({placeholders}) AND indexed = 1"
    )
    by_id: Dict[str, Dict[str, Any]] = {}
    for row in cur.execute(sql, selected_ids).fetchall():
        spans_raw = []
        try:
            for item in json.loads(row[8] or "[]"):
                if isinstance(item, list) and len(item) >= 3:
                    spans_raw.append({"page": int(item[0]), "char_start": int(item[1]), "char_end": int(item[2])})
        except Exception:
            pass
        authors = []
        try:
            a_parsed = json.loads(row[2] or "[]")
            if isinstance(a_parsed, list):
                authors = [str(x) for x in a_parsed]
        except Exception:
            pass
        ft = row[7] or ""
        cksum = row[9] or hashlib.sha256(ft.encode("utf-8", errors="ignore")).hexdigest()
        by_id[row[0]] = {
            "doc_id": row[0],
            "title": row[1] or row[0],
            "authors": authors,
            "year": row[3],
            "doi": row[4],
            "source_url": row[5],
            "source_type": row[6] or "uploaded_reference",
            "full_text": ft,
            "content_checksum": cksum,
            "page_spans": spans_raw,
            "is_cited": row[0] in cited_set,
            "is_priority": row[0] in priority_set,
        }

    for did in selected_ids:
        if did in by_id:
            papers.append(by_id[did])
    return papers


def load_embedding_backend():
    """Return a lazy-loading local dense embedding backend (FastEmbed ONNX or Sentence-Transformers).
    The heavy ONNX/PyTorch model is only loaded on the first cache miss, making warm-cache runs near-instant."""
    import importlib.util

    if importlib.util.find_spec("fastembed") is not None:
        model_name = os.environ.get("SCHOLARTRACE_EMBED_MODEL", "BAAI/bge-small-en-v1.5")
        cache_dir = os.environ.get("SCHOLARTRACE_MODEL_CACHE", os.path.expanduser("~/.cache/scholartrace_models"))
        state: Dict[str, Any] = {"model": None}

        def encode_fn(texts: List[str]):
            import numpy as np  # type: ignore
            if not texts:
                return np.zeros((0, 384), dtype=np.float32)
            if state["model"] is None:
                from fastembed import TextEmbedding  # type: ignore
                os.makedirs(cache_dir, exist_ok=True)
                state["model"] = TextEmbedding(model_name=model_name, cache_dir=cache_dir)
            model = state["model"]
            # Length-sorted batching avoids ONNX padding short sentences to the longest paragraph (4-6x faster on CPU)
            indexed = [(i, t[:480]) for i, t in enumerate(texts)]
            indexed.sort(key=lambda pair: len(pair[1]))
            sorted_texts = [p[1] for p in indexed]
            vecs_sorted = list(model.embed(sorted_texts, batch_size=32))
            arr = np.empty((len(texts), len(vecs_sorted[0])), dtype=np.float32)
            for pos, (orig_i, _) in enumerate(indexed):
                arr[orig_i] = vecs_sorted[pos]
            norms = np.linalg.norm(arr, axis=1, keepdims=True)
            norms[norms == 0] = 1.0
            return arr / norms

        return f"fastembed:{model_name}", encode_fn, True

    if importlib.util.find_spec("sentence_transformers") is not None:
        model_name = os.environ.get("SCHOLARTRACE_EMBED_MODEL", "all-MiniLM-L6-v2")
        state_st: Dict[str, Any] = {"model": None}

        def encode_fn(texts: List[str]):
            import numpy as np  # type: ignore
            if not texts:
                return np.zeros((0, 384), dtype=np.float32)
            if state_st["model"] is None:
                from sentence_transformers import SentenceTransformer  # type: ignore
                state_st["model"] = SentenceTransformer(model_name)
            arr = state_st["model"].encode(texts, batch_size=64, normalize_embeddings=True, show_progress_bar=False)
            return np.asarray(arr, dtype=np.float32)

        return f"sentence_transformers:{model_name}", encode_fn, True

    return "tfidf_concept_fallback", None, False


class PersistentEmbeddingCache:
    """Persistent SQLite embedding cache keyed by (doc_id, content_checksum, model_version, preproc_version)."""

    def __init__(self, main_db_path: str, model_version: str, preproc_version: str):
        self.model_version = model_version
        self.preproc_version = preproc_version
        self.conn: Optional[sqlite3.Connection] = None
        if not main_db_path:
            return
        try:
            cache_dir = os.path.dirname(os.path.abspath(main_db_path))
            cache_path = os.path.join(cache_dir, "embedding_cache.db")
            conn = sqlite3.connect(cache_path, timeout=5.0)
            conn.execute("PRAGMA journal_mode=WAL;")
            conn.execute("PRAGMA synchronous=NORMAL;")
            conn.execute(
                """
                CREATE TABLE IF NOT EXISTS doc_unit_embeddings (
                    doc_key TEXT PRIMARY KEY,
                    model_version TEXT NOT NULL,
                    preproc_version TEXT NOT NULL,
                    vec_dim INTEGER NOT NULL,
                    unit_hashes_json TEXT NOT NULL,
                    vecs_blob BLOB NOT NULL,
                    updated_at INTEGER NOT NULL
                )
                """
            )
            conn.commit()
            self.conn = conn
        except Exception:
            self.conn = None

    def close(self) -> None:
        if self.conn is not None:
            try:
                self.conn.close()
            except Exception:
                pass
            self.conn = None

    def make_doc_key(self, doc_id: str, checksum: str) -> str:
        return f"{doc_id}|{checksum}|{self.model_version}|{self.preproc_version}"

    @staticmethod
    def unit_hash(text: str) -> str:
        return hashlib.sha256(text[:480].encode("utf-8", errors="ignore")).hexdigest()[:16]

    def encode_units(
        self,
        units: List[Dict[str, Any]],
        encode_fn,
        default_doc_id: str = "",
        default_checksum: str = "",
    ) -> Tuple[Any, int, int]:
        import numpy as np  # type: ignore

        n = len(units)
        if n == 0:
            return np.zeros((0, 384), dtype=np.float32), 0, 0

        if self.conn is None:
            return encode_fn([u["text"] for u in units]), 0, n

        unit_keys: List[Tuple[str, str]] = []
        needed_doc_keys: Set[str] = set()
        for u in units:
            did = u.get("doc_id") or default_doc_id
            ck = u.get("content_checksum") or default_checksum
            dk = self.make_doc_key(did, ck)
            uh = self.unit_hash(u["text"])
            unit_keys.append((dk, uh))
            needed_doc_keys.add(dk)

        # Load cached per-document embedding maps in one batch query
        doc_maps: Dict[str, Dict[str, Any]] = {}
        vec_dim = 0
        try:
            dk_list = list(needed_doc_keys)
            for chunk_s in range(0, len(dk_list), 200):
                chunk = dk_list[chunk_s:chunk_s + 200]
                ph = ",".join("?" for _ in chunk)
                rows = self.conn.execute(
                    f"SELECT doc_key, vec_dim, unit_hashes_json, vecs_blob FROM doc_unit_embeddings WHERE doc_key IN ({ph})",
                    chunk,
                ).fetchall()
                for r_dk, r_dim, r_uh_json, r_blob in rows:
                    try:
                        hashes = json.loads(r_uh_json)
                        raw = zlib.decompress(r_blob)
                        arr = np.frombuffer(raw, dtype=np.float16).reshape(len(hashes), int(r_dim))
                        vec_dim = int(r_dim)
                        doc_maps[r_dk] = {h: arr[i] for i, h in enumerate(hashes)}
                    except Exception:
                        pass
        except Exception:
            doc_maps = {}

        hits = 0
        miss_indices: List[int] = []
        miss_texts: List[str] = []
        hit_vecs: Dict[int, Any] = {}

        for i, (dk, uh) in enumerate(unit_keys):
            dmap = doc_maps.get(dk)
            if dmap is not None and uh in dmap:
                hit_vecs[i] = dmap[uh]
                hits += 1
            else:
                miss_indices.append(i)
                miss_texts.append(units[i]["text"])

        misses = len(miss_indices)
        miss_arr = None
        if misses > 0:
            miss_arr = encode_fn(miss_texts)
            if miss_arr.shape[0] > 0:
                vec_dim = int(miss_arr.shape[1])

        if vec_dim <= 0:
            vec_dim = 384

        out = np.empty((n, vec_dim), dtype=np.float32)
        for idx, vec16 in hit_vecs.items():
            out[idx] = vec16.astype(np.float32)

        dirty_docs: Set[str] = set()
        if misses > 0 and miss_arr is not None:
            for pos, orig_idx in enumerate(miss_indices):
                vec32 = miss_arr[pos]
                out[orig_idx] = vec32
                dk, uh = unit_keys[orig_idx]
                if dk not in doc_maps:
                    doc_maps[dk] = {}
                doc_maps[dk][uh] = vec32.astype(np.float16)
                dirty_docs.add(dk)

        # Persist newly computed embeddings back into embedding_cache.db
        if dirty_docs and self.conn is not None:
            now_ts = int(time.time())
            try:
                rows_to_put = []
                for dk in dirty_docs:
                    dmap = doc_maps.get(dk)
                    if not dmap:
                        continue
                    hashes = list(dmap.keys())
                    stacked = np.vstack([dmap[h] for h in hashes]).astype(np.float16)
                    blob = zlib.compress(stacked.tobytes(), level=1)
                    rows_to_put.append((
                        dk, self.model_version, self.preproc_version,
                        vec_dim, json.dumps(hashes), blob, now_ts,
                    ))
                if rows_to_put:
                    self.conn.executemany(
                        """
                        INSERT INTO doc_unit_embeddings
                            (doc_key, model_version, preproc_version, vec_dim, unit_hashes_json, vecs_blob, updated_at)
                        VALUES (?, ?, ?, ?, ?, ?, ?)
                        ON CONFLICT(doc_key) DO UPDATE SET
                            vec_dim=excluded.vec_dim,
                            unit_hashes_json=excluded.unit_hashes_json,
                            vecs_blob=excluded.vecs_blob,
                            updated_at=excluded.updated_at
                        """,
                        rows_to_put,
                    )
                    self.conn.commit()
            except Exception:
                pass

        return out, hits, misses


def build_tfidf_vectors(q_texts: List[str], s_texts: List[str]) -> Tuple[List[Dict[str, float]], List[Dict[str, float]]]:
    """Pure-Python IDF-weighted stemmed/synonym concept vectors (zero ML deps)."""
    all_texts = q_texts + s_texts
    docs_feats: List[Counter] = []
    df: Counter = Counter()
    for idx, txt in enumerate(all_texts):
        toks = [t[0] for t in tokenize_with_offsets(txt) if is_meaningful(t[0])]
        stems = [light_stem(w) for w in toks]
        c: Counter = Counter()
        for st in stems:
            weight = 1.65 if st not in GENERIC_ACADEMIC_STEMS else 0.55
            c[f"u:{st}"] += weight
        for a, b in zip(stems, stems[1:]):
            if a != b:
                c[f"b:{a}_{b}"] += 0.25
        docs_feats.append(c)
        if len(s_texts) >= 20:
            if idx >= len(q_texts):
                for k in c.keys():
                    df[k] += 1
        else:
            for k in c.keys():
                df[k] += 1

    n_docs = len(s_texts) if len(s_texts) >= 20 else max(1, len(all_texts))
    use_idf = len(s_texts) >= 20
    vecs: List[Dict[str, float]] = []
    for c in docs_feats:
        v: Dict[str, float] = {}
        sq = 0.0
        for k, tf in c.items():
            idf = (math.log((n_docs + 1.0) / (df[k] + 1.0)) + 1.0) if use_idf else 1.0
            val = (1.0 + math.log(tf)) * idf
            v[k] = val
            sq += val * val
        norm = math.sqrt(sq) if sq > 0 else 1.0
        if norm > 0:
            for k in list(v.keys()):
                v[k] /= norm
        vecs.append(v)
    return vecs[:len(q_texts)], vecs[len(q_texts):]


def sparse_cosine(a: Dict[str, float], b: Dict[str, float]) -> float:
    if len(a) > len(b):
        a, b = b, a
    s = 0.0
    for k, v in a.items():
        bv = b.get(k)
        if bv is not None:
            s += v * bv
    return s


def compute_median(vals: List[float]) -> float:
    if not vals:
        return 0.0
    s = sorted(vals)
    mid = len(s) // 2
    if len(s) % 2 == 1:
        return s[mid]
    return 0.5 * (s[mid - 1] + s[mid])


def evaluate_semantic_pair(
    qu: Dict[str, Any],
    su: Dict[str, Any],
    cos_val: float,
    bg_median: float,
    bg_count: int,
    dense_active: bool,
) -> Optional[str]:
    """Calibrated semantic classifier using absolute cosine, background contrast margin,
    concept overlap, and length/boilerplate guards. Returns category or None."""
    len_ratio = len(qu["tokens"]) / max(1, len(su["tokens"]))
    # Allow wider ratio when comparing a single sentence against a 2-sentence source window
    min_r = 0.28 if (qu["granularity"] == "sentence" and su["granularity"] == "paragraph") else 0.36
    max_r = 2.8
    if len_ratio < min_r or len_ratio > max_r:
        return None

    shared_stems = qu["stem_set"] & su["stem_set"]
    specific_shared = sum(1 for st in shared_stems if st not in GENERIC_ACADEMIC_STEMS)
    if is_boilerplate_text(qu["tokens"], max(specific_shared, 1 if dense_active else 0)):
        return None

    margin = cos_val - bg_median
    has_bg = bg_count >= 12
    is_cited_src = bool(su.get("is_cited", False))

    if dense_active:
        # Calibrated for BAAI/bge-small-en-v1.5 and all-MiniLM-L6-v2 using positive + negative controls:
        # - Paragraph-level embeddings have a slightly higher baseline cosine (~+0.03) than single
        #   sentences, so paragraph matches require a +0.03 stricter threshold to prevent topic-only hits.
        # - Background contrast margin (>= 0.14-0.18 above median) rejects shared-subject-matter-only text.
        para_pad = 0.03 if qu["granularity"] == "paragraph" else 0.0
        min_margin = 0.14 if is_cited_src else 0.18

        if cos_val < (0.73 + para_pad):
            return None
        if has_bg and margin < min_margin:
            return None

        # Tier A: High-confidence pure dense paraphrase (even with minimal lexical overlap)
        if is_cited_src:
            if cos_val >= (0.84 + para_pad) and (not has_bg or margin >= max(min_margin, 0.16)):
                return "paraphrase_candidate"
        else:
            if cos_val >= (0.86 + para_pad) and (not has_bg or margin >= max(min_margin, 0.18)) and specific_shared >= 2:
                return "paraphrase_candidate"

        # Tier B: Dense + multi-concept paraphrase / semantic match
        if is_cited_src:
            if cos_val >= (0.78 + para_pad) and (not has_bg or margin >= min_margin) and len(shared_stems) >= 3 and specific_shared >= 2:
                return "paraphrase_candidate" if cos_val >= (0.81 + para_pad) else "semantic_related"
        else:
            # Non-cited sources require higher cosine and >=3 domain-specific concepts to prevent cross-domain noise
            if cos_val >= (0.80 + para_pad) and (not has_bg or margin >= min_margin) and len(shared_stems) >= 4 and specific_shared >= 3:
                return "paraphrase_candidate" if cos_val >= (0.83 + para_pad) else "semantic_related"

        # Tier C: Cited-source dense match with strong contrast margin (handles heavy synonym substitution
        # while rejecting same-domain negative controls that only share generic experimental phrasing)
        if is_cited_src and cos_val >= (0.785 + para_pad) and (not has_bg or margin >= 0.16) and len(shared_stems) >= 2 and specific_shared >= 2:
            return "paraphrase_candidate" if cos_val >= (0.81 + para_pad) else "semantic_related"

        # Tier D: Joint dense + rich domain-specific conceptual alignment (catches fluent rewrites of technical prose)
        if is_cited_src:
            if cos_val >= (0.73 + para_pad) and (not has_bg or margin >= max(min_margin, 0.16)) and len(shared_stems) >= 6 and specific_shared >= 4:
                return "paraphrase_candidate" if (cos_val >= (0.76 + para_pad) and specific_shared >= 6) else "semantic_related"
        else:
            if cos_val >= (0.77 + para_pad) and (not has_bg or margin >= 0.18) and len(shared_stems) >= 6 and specific_shared >= 4:
                return "paraphrase_candidate" if (cos_val >= (0.80 + para_pad) and specific_shared >= 5) else "semantic_related"

        return None
    else:
        # Calibrated pure-Python concept TF-IDF fallback (requires strong concept overlap + contrast margin)
        if cos_val < 0.34:
            return None
        if has_bg and margin < 0.18:
            return None
        if cos_val >= 0.45 and len(shared_stems) >= 4 and specific_shared >= 3:
            return "paraphrase_candidate"
        if cos_val >= 0.34 and len(shared_stems) >= 5 and specific_shared >= 4:
            return "paraphrase_candidate" if (cos_val >= 0.42 and specific_shared >= 6) else "semantic_related"
        return None


def run_hybrid_nlp(payload: Dict[str, Any]) -> Dict[str, Any]:
    t_start = time.monotonic()
    sub_text = payload.get("submitted_text") or ""
    sub_checksum = hashlib.sha256(sub_text.encode("utf-8", errors="ignore")).hexdigest()
    page_spans = payload.get("page_spans") or [{"page": 1, "char_start": 0, "char_end": len(sub_text)}]
    bib_span = payload.get("bib_span") or {}
    bib_start = int(bib_span.get("start", -1)) if bib_span else -1
    bib_end = int(bib_span.get("end", -1)) if bib_span else -1
    existing_ranges = [
        (int(r[0]), int(r[1]))
        for r in (payload.get("existing_lexical_ranges") or [])
        if isinstance(r, list) and len(r) >= 2
    ]
    cited_doc_ids = [str(x) for x in (payload.get("cited_doc_ids") or []) if x]
    priority_doc_ids = [str(x) for x in (payload.get("priority_doc_ids") or []) if x]
    db_path = payload.get("db_path") or ""
    enable_semantic = bool(payload.get("enable_semantic", True))
    max_candidates = int(payload.get("max_candidates", 40))
    eligible_query_tokens = int(payload.get("eligible_query_tokens", 0))

    q_sents = segment_sentences(sub_text, page_spans, bib_start, bib_end)
    q_paras = build_paragraph_units(sub_text, q_sents, page_spans, max_units=120)

    if not q_sents or not db_path or not os.path.exists(db_path):
        return {
            "modified_passages": [],
            "semantic_matches": [],
            "semantic_review": {
                "embedding_backend": "none",
                "dense_embeddings_active": False,
                "reviewed_passages_count": len(q_sents),
                "semantic_match_count": 0,
                "paraphrase_candidate_count": 0,
                "semantic_related_count": 0,
                "semantic_similarity_percent": 0.0,
                "max_cosine_similarity": 0.0,
                "avg_cosine_similarity": 0.0,
                "candidate_papers_checked": 0,
                "cited_papers_checked": 0,
                "semantic_sources": [],
                "review_note": "Semantic relatedness is reported separately from lexical textual similarity for human academic review.",
            },
        }

    # Compute top informative query terms for candidate selection
    q_term_freq: Counter = Counter()
    for qs in q_sents:
        for w in qs["content"]:
            if len(w) >= 4 and w not in GENERIC_ACADEMIC_WORDS:
                q_term_freq[w] += 1
    top_terms = [w for w, _ in q_term_freq.most_common(30)]

    from pathlib import Path
    try:
        ro_uri = Path(db_path).resolve().as_uri() + "?mode=ro"
        conn = sqlite3.connect(ro_uri, uri=True, timeout=10.0)
    except Exception:
        conn = sqlite3.connect(db_path, timeout=10.0)
    try:
        candidates = select_candidate_papers(conn, cited_doc_ids, priority_doc_ids, top_terms, max_candidates)
    finally:
        conn.close()

    # Segment all candidate papers into BOTH sentences AND paragraph/2-sentence windows
    src_sents: List[Dict[str, Any]] = []
    src_paras: List[Dict[str, Any]] = []
    stem_to_src_indices: Dict[str, List[int]] = defaultdict(list)
    cited_papers_checked = 0

    for paper in candidates:
        if paper["is_cited"]:
            cited_papers_checked += 1
        ft = paper["full_text"]
        sb_s, sb_e = detect_bib_span_py(ft)
        psents = segment_sentences(ft, paper["page_spans"], sb_s, sb_e)
        # Keep generous coverage for cited full-text papers (up to 320 sents); cap non-cited at 280
        cap_s = 320 if paper["is_cited"] else 280
        if len(psents) > cap_s:
            psents = psents[:cap_s]

        meta_fields = {
            "doc_id": paper["doc_id"],
            "content_checksum": paper["content_checksum"],
            "paper_title": paper["title"],
            "authors": paper["authors"],
            "year": paper["year"],
            "doi": paper["doi"],
            "source_url": paper["source_url"],
            "source_type": paper["source_type"],
            "is_cited": paper["is_cited"],
            "is_priority": paper["is_priority"],
        }

        for ps in psents:
            idx = len(src_sents)
            ps.update(meta_fields)
            src_sents.append(ps)
            for st in ps["stem_set"]:
                if len(stem_to_src_indices[st]) < 650:
                    stem_to_src_indices[st].append(idx)

        # Build paragraph / 2-sentence windows (always for cited papers + top priority papers)
        if paper["is_cited"] or paper["is_priority"]:
            pparas = build_paragraph_units(ft, psents, paper["page_spans"], max_units=100 if paper["is_cited"] else 40)
            for pp in pparas:
                pp.update(meta_fields)
                src_paras.append(pp)

    # =========================================================================
    # Stage 1: Sentence-Level Sequence Alignment for Modified / Mosaic Passages
    # =========================================================================
    modified_passages: List[Dict[str, Any]] = []
    mod_covered_ranges: List[Tuple[int, int]] = list(existing_ranges)

    for qs in q_sents:
        if range_overlap_ratio(qs["char_start"], qs["char_end"], existing_ranges) >= 0.70:
            continue
        q_stems = qs["stem_set"]
        if len(q_stems) < 5:
            continue

        votes: Counter = Counter()
        for st in q_stems:
            postings = stem_to_src_indices.get(st)
            if not postings:
                continue
            w_boost = 1.5 if st not in GENERIC_ACADEMIC_STEMS else 0.65
            for sidx in postings:
                votes[sidx] += w_boost

        if not votes:
            continue

        best_mod = None
        for sidx, _ in votes.most_common(8):
            ss = src_sents[sidx]
            shared = q_stems & ss["stem_set"]
            if len(shared) < 5:
                continue
            specific_shared = sum(1 for st in shared if st not in GENERIC_ACADEMIC_STEMS)
            if specific_shared < 3:
                continue

            qa_stems = [light_stem(t) for t in qs["tokens"][:90]]
            sb_stems = [light_stem(t) for t in ss["tokens"][:90]]
            lcs_len, al_a, al_b = token_stem_lcs(qa_stems, sb_stems)
            if lcs_len < 10:
                continue

            q_span_toks = al_a[-1] - al_a[0] + 1
            s_span_toks = al_b[-1] - al_b[0] + 1
            denom = max(q_span_toks, s_span_toks, 1)
            align_ratio = lcs_len / denom

            aligned_q_words = [qs["tokens"][idx] for idx in al_a]
            meaningful_aligned = [w for w in aligned_q_words if is_meaningful(w)]
            distinct_meaningful = len({light_stem(w) for w in meaningful_aligned})
            specific_aligned = len({light_stem(w) for w in meaningful_aligned if light_stem(w) not in GENERIC_ACADEMIC_STEMS})

            if distinct_meaningful < 6 or specific_aligned < 3:
                continue
            if align_ratio < 0.56:
                continue
            max_gap = max(
                max((al_a[k] - al_a[k - 1] for k in range(1, len(al_a))), default=1),
                max((al_b[k] - al_b[k - 1] for k in range(1, len(al_b))), default=1),
            )
            if max_gap > 6:
                continue
            if is_boilerplate_text(aligned_q_words, specific_aligned):
                continue

            q_cs = qs["tok_offsets"][al_a[0]][0]
            q_ce = qs["tok_offsets"][al_a[-1]][1]
            s_cs = ss["tok_offsets"][al_b[0]][0]
            s_ce = ss["tok_offsets"][al_b[-1]][1]

            if range_overlap_ratio(q_cs, q_ce, existing_ranges) >= 0.70:
                continue

            score = lcs_len * align_ratio
            if best_mod is None or score > best_mod["_score"]:
                best_mod = {
                    "_score": score,
                    "doc_id": ss["doc_id"],
                    "query_char_start": q_cs,
                    "query_char_end": q_ce,
                    "source_char_start": s_cs,
                    "source_char_end": s_ce,
                    "query_page_start": find_page_for_offset(q_cs, page_spans),
                    "query_page_end": find_page_for_offset(max(q_cs, q_ce - 1), page_spans),
                    "source_page_start": ss["page_start"],
                    "source_page_end": ss["page_end"],
                    "matched_token_count": lcs_len,
                    "alignment_ratio": round(align_ratio, 4),
                    "query_excerpt": sub_text[q_cs:q_ce].strip(),
                    "source_excerpt": ss["raw_excerpt"],
                }

        if best_mod is not None:
            best_mod.pop("_score", None)
            modified_passages.append(best_mod)
            mod_covered_ranges.append((best_mod["query_char_start"], best_mod["query_char_end"]))

    # =========================================================================
    # Stage 2: Sentence-Level & Paragraph-Level Semantic Embedding Comparison
    # =========================================================================
    semantic_matches: List[Dict[str, Any]] = []
    backend_name = "disabled"
    dense_active = False
    reviewed_units = 0
    embed_cache_hits = 0
    embed_cache_misses = 0

    if enable_semantic and src_sents:
        # Build eligible query units: (a) uncovered sentences, plus (b) uncovered multi-sentence paragraphs
        q_sem_sents: List[Dict[str, Any]] = []
        for qs in q_sents:
            if len(qs["content"]) < 6:
                continue
            if range_overlap_ratio(qs["char_start"], qs["char_end"], mod_covered_ranges) >= 0.55:
                continue
            q_sem_sents.append(qs)

        q_sem_paras: List[Dict[str, Any]] = []
        for qp in q_paras:
            if len(qp["content"]) < 10:
                continue
            if range_overlap_ratio(qp["char_start"], qp["char_end"], mod_covered_ranges) >= 0.55:
                continue
            q_sem_paras.append(qp)

        q_sem_sents = q_sem_sents[:180]
        q_sem_paras = q_sem_paras[:60]
        q_sem_all = q_sem_sents + q_sem_paras
        reviewed_units = len(q_sem_sents)

        if q_sem_all:
            backend_name, encode_fn, dense_active = load_embedding_backend()

            # Build strictly prioritized source unit pool (bounded for fast CPU ONNX inference):
            # Tier 1: ALL sentences & paragraph/2-sentence windows from CITED full-text papers
            # Tier 2: Top stem-voted sentences from other priority & local repository papers
            selected_src_units: List[Dict[str, Any]] = []
            used_sent_idx: Set[int] = set()

            # Tier 1A: All cited paper sentences (up to 700 total)
            for idx, ss in enumerate(src_sents):
                if ss["is_cited"] and len(ss["content"]) >= 6:
                    selected_src_units.append(ss)
                    used_sent_idx.add(idx)
                    if len(selected_src_units) >= 700:
                        break

            # Tier 1B: Cited paper 2-sentence / paragraph windows (up to 220)
            cited_para_added = 0
            for pp in src_paras:
                if pp["is_cited"]:
                    selected_src_units.append(pp)
                    cited_para_added += 1
                    if cited_para_added >= 220:
                        break

            # Tier 2: Stem-voted sentences from non-cited priority & candidate papers up to 850 total
            max_total_src_units = 850
            if len(selected_src_units) < max_total_src_units:
                cand_votes: Counter = Counter()
                for qu in q_sem_all:
                    q_votes: Counter = Counter()
                    for st in qu["stem_set"]:
                        w_boost = 1.5 if st not in GENERIC_ACADEMIC_STEMS else 0.55
                        for sidx in stem_to_src_indices.get(st, ()):
                            if sidx not in used_sent_idx:
                                q_votes[sidx] += w_boost
                    for sidx, sc in q_votes.most_common(6):
                        if sc >= 2.0:
                            cand_votes[sidx] = max(cand_votes[sidx], sc)
                for sidx, _ in cand_votes.most_common(max(0, max_total_src_units - len(selected_src_units))):
                    selected_src_units.append(src_sents[sidx])
                    used_sent_idx.add(sidx)

            # Tier 2B: Representative sentences from non-cited priority (online-discovered) papers if budget remains
            if dense_active and len(selected_src_units) < max_total_src_units:
                per_doc_cnt: Counter = Counter()
                for idx, ss in enumerate(src_sents):
                    if idx in used_sent_idx or not ss["is_priority"] or ss["is_cited"]:
                        continue
                    if len(ss["content"]) >= 7 and per_doc_cnt[ss["doc_id"]] < 25:
                        selected_src_units.append(ss)
                        used_sent_idx.add(idx)
                        per_doc_cnt[ss["doc_id"]] += 1
                        if len(selected_src_units) >= max_total_src_units:
                            break

            if selected_src_units:
                q_texts = [u["text"] for u in q_sem_all]
                s_texts = [u["text"] for u in selected_src_units]
                n_src = len(selected_src_units)
                raw_hits: List[Dict[str, Any]] = []

                if dense_active and encode_fn is not None:
                    import numpy as np  # type: ignore
                    emb_cache = PersistentEmbeddingCache(db_path, backend_name, PREPROC_VERSION)
                    try:
                        q_vecs, q_hits, q_misses = emb_cache.encode_units(
                            q_sem_all, encode_fn, default_doc_id="submission", default_checksum=sub_checksum
                        )
                        s_vecs, s_hits, s_misses = emb_cache.encode_units(
                            selected_src_units, encode_fn
                        )
                        embed_cache_hits = q_hits + s_hits
                        embed_cache_misses = q_misses + s_misses
                    finally:
                        emb_cache.close()
                    sim_mat = np.matmul(q_vecs, s_vecs.T)

                    for qi, qu in enumerate(q_sem_all):
                        row = sim_mat[qi]
                        bg_median = float(np.median(row)) if n_src >= 12 else 0.0
                        # Check top-5 source candidates so a valid cited/non-noisy match isn't blocked by a length-mismatched top-1
                        top_k = min(5, n_src)
                        top_indices = np.argpartition(row, -top_k)[-top_k:]
                        top_indices = top_indices[np.argsort(row[top_indices])[::-1]]

                        for best_j in top_indices:
                            j_int = int(best_j)
                            cos_val = float(row[j_int])
                            su = selected_src_units[j_int]
                            cat = evaluate_semantic_pair(qu, su, cos_val, bg_median, n_src, True)
                            if cat is None:
                                continue
                            raw_hits.append({
                                "doc_id": su["doc_id"],
                                "paper_title": su["paper_title"],
                                "authors": su["authors"],
                                "year": su["year"],
                                "doi": su["doi"],
                                "source_url": su["source_url"],
                                "source_type": su["source_type"],
                                "category": cat,
                                "granularity": qu["granularity"],
                                "cosine_similarity": round(cos_val, 4),
                                "background_margin": round(cos_val - bg_median, 4) if n_src >= 12 else None,
                                "query_char_start": qu["char_start"],
                                "query_char_end": qu["char_end"],
                                "source_char_start": su["char_start"],
                                "source_char_end": su["char_end"],
                                "query_page_start": qu["page_start"],
                                "query_page_end": qu["page_end"],
                                "source_page_start": su["page_start"],
                                "source_page_end": su["page_end"],
                                "word_count": len(qu["tokens"]),
                                "query_excerpt": qu["raw_excerpt"],
                                "source_excerpt": su["raw_excerpt"],
                            })
                            break
                else:
                    q_vecs, s_vecs = build_tfidf_vectors(q_texts, s_texts)
                    for qi, qu in enumerate(q_sem_all):
                        qv = q_vecs[qi]
                        scores = [sparse_cosine(qv, sv) for sv in s_vecs]
                        bg_median = compute_median(scores) if n_src >= 12 else 0.0
                        ranked_j = sorted(range(n_src), key=lambda idx: scores[idx], reverse=True)[:5]
                        for j_int in ranked_j:
                            cos_val = scores[j_int]
                            su = selected_src_units[j_int]
                            cat = evaluate_semantic_pair(qu, su, cos_val, bg_median, n_src, False)
                            if cat is None:
                                continue
                            raw_hits.append({
                                "doc_id": su["doc_id"],
                                "paper_title": su["paper_title"],
                                "authors": su["authors"],
                                "year": su["year"],
                                "doi": su["doi"],
                                "source_url": su["source_url"],
                                "source_type": su["source_type"],
                                "category": cat,
                                "granularity": qu["granularity"],
                                "cosine_similarity": round(cos_val, 4),
                                "background_margin": round(cos_val - bg_median, 4) if n_src >= 12 else None,
                                "query_char_start": qu["char_start"],
                                "query_char_end": qu["char_end"],
                                "source_char_start": su["char_start"],
                                "source_char_end": su["char_end"],
                                "query_page_start": qu["page_start"],
                                "query_page_end": qu["page_end"],
                                "source_page_start": su["page_start"],
                                "source_page_end": su["page_end"],
                                "word_count": len(qu["tokens"]),
                                "query_excerpt": qu["raw_excerpt"],
                                "source_excerpt": su["raw_excerpt"],
                            })
                            break

                # Deduplicate overlapping query regions cleanly (prefer paraphrase_candidate, then higher cosine, then sentence precision)
                raw_hits.sort(
                    key=lambda h: (
                        0 if h["category"] == "paraphrase_candidate" else 1,
                        -h["cosine_similarity"],
                        0 if h["granularity"] == "sentence" else 1,
                        h["query_char_start"],
                    )
                )
                accepted_spans: List[Tuple[int, int]] = []
                for h in raw_hits:
                    if range_overlap_ratio(h["query_char_start"], h["query_char_end"], accepted_spans, symmetric=True) >= 0.40:
                        continue
                    accepted_spans.append((h["query_char_start"], h["query_char_end"]))
                    semantic_matches.append(h)
                    if len(semantic_matches) >= 30:
                        break
                semantic_matches.sort(key=lambda h: h["query_char_start"])
                for idx, h in enumerate(semantic_matches, 1):
                    h["semantic_id"] = f"sem_{idx}"

    # Compute deduplicated semantic coverage & separate semantic source contributions
    denom_words = eligible_query_tokens if eligible_query_tokens > 0 else max(1, sum(len(qs["tokens"]) for qs in q_sents))
    sem_words = sum(h["word_count"] for h in semantic_matches)
    sem_pct = round(min(100.0, (sem_words / max(1, denom_words)) * 100.0), 2) if semantic_matches else 0.0
    max_cos = round(max((h["cosine_similarity"] for h in semantic_matches), default=0.0), 4)
    avg_cos = round(sum(h["cosine_similarity"] for h in semantic_matches) / len(semantic_matches), 4) if semantic_matches else 0.0
    para_cnt = sum(1 for h in semantic_matches if h["category"] == "paraphrase_candidate")
    rel_cnt = len(semantic_matches) - para_cnt

    # Build separate semantic_sources contribution breakdown (ranked by matched_words, tie-break max_cosine)
    by_src: Dict[str, Dict[str, Any]] = {}
    for h in semantic_matches:
        did = h["doc_id"]
        entry = by_src.get(did)
        if entry is None:
            entry = {
                "doc_id": did,
                "title": h["paper_title"],
                "authors": h["authors"],
                "year": h["year"],
                "doi": h["doi"],
                "source_url": h["source_url"],
                "source_type": h["source_type"],
                "matched_words": 0,
                "semantic_passage_count": 0,
                "paraphrase_candidate_count": 0,
                "semantic_related_count": 0,
                "cosines": [],
            }
            by_src[did] = entry
        entry["matched_words"] += h["word_count"]
        entry["semantic_passage_count"] += 1
        if h["category"] == "paraphrase_candidate":
            entry["paraphrase_candidate_count"] += 1
        else:
            entry["semantic_related_count"] += 1
        entry["cosines"].append(h["cosine_similarity"])

    semantic_sources: List[Dict[str, Any]] = []
    for entry in by_src.values():
        cos_list = entry.pop("cosines")
        entry["semantic_share_percent"] = round(min(100.0, (entry["matched_words"] / max(1, denom_words)) * 100.0), 2)
        entry["max_cosine_similarity"] = round(max(cos_list), 4)
        entry["avg_cosine_similarity"] = round(sum(cos_list) / len(cos_list), 4)
        semantic_sources.append(entry)

    semantic_sources.sort(key=lambda s: (-s["matched_words"], -s["max_cosine_similarity"], s["doc_id"]))
    rank_map: Dict[str, Tuple[int, int]] = {}
    for r_idx, src in enumerate(semantic_sources, 1):
        src["rank"] = r_idx
        src["color_index"] = (r_idx - 1) % 6
        rank_map[src["doc_id"]] = (r_idx, src["color_index"])

    for h in semantic_matches:
        r_idx, c_idx = rank_map.get(h["doc_id"], (1, 0))
        h["semantic_source_rank"] = r_idx
        h["semantic_color_index"] = c_idx

    return {
        "modified_passages": modified_passages,
        "semantic_matches": semantic_matches,
        "semantic_review": {
            "embedding_backend": backend_name,
            "dense_embeddings_active": dense_active,
            "reviewed_passages_count": reviewed_units,
            "semantic_match_count": len(semantic_matches),
            "paraphrase_candidate_count": para_cnt,
            "semantic_related_count": rel_cnt,
            "semantic_similarity_percent": sem_pct,
            "max_cosine_similarity": max_cos,
            "avg_cosine_similarity": avg_cos,
            "candidate_papers_checked": len(candidates),
            "cited_papers_checked": cited_papers_checked,
            "embedding_cache_hits": embed_cache_hits,
            "embedding_cache_misses": embed_cache_misses,
            "elapsed_ms": int((time.monotonic() - t_start) * 1000),
            "semantic_sources": semantic_sources,
            "review_note": (
                "Semantic relatedness is reported separately from lexical textual similarity for human academic review. "
                "Shared subject matter or domain vocabulary alone does not indicate plagiarism."
            ),
        },
    }


def main() -> int:
    parser = argparse.ArgumentParser(description="ScholarTrace Hybrid NLP Engine")
    parser.add_argument("--input", required=True, help="Path to JSON input payload")
    parser.add_argument("--output", required=True, help="Path to JSON output payload")
    args = parser.parse_args()

    with open(args.input, "r", encoding="utf-8") as f:
        payload = json.load(f)

    result = run_hybrid_nlp(payload)
    with open(args.output, "w", encoding="utf-8") as f:
        json.dump(result, f, ensure_ascii=False)
    return 0


if __name__ == "__main__":
    sys.exit(main())
