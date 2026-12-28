#!/usr/bin/env python3
"""
ScholarTrace Hybrid NLP Engine
Provides:
  1. Sentence & passage segmentation with exact character offsets and 1-based page mapping
     (excluding bibliography while preserving appendices).
  2. Sequence alignment for modified / lightly paraphrased passages across priority sources
     and topically relevant local repository papers.
  3. Dense semantic embedding comparison (FastEmbed ONNX BAAI/bge-small-en-v1.5 or
     Sentence-Transformers all-MiniLM-L6-v2, with transparent lexical-concept fallback)
     for paraphrased & semantically related passage review (strictly separate from lexical similarity).
"""

import argparse
import json
import math
import os
import re
import sqlite3
import sys
from collections import Counter, defaultdict
from typing import Any, Dict, List, Optional, Tuple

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
    "accuracy", "algorithm", "algorithms", "analysis", "approach", "approaches", "average",
    "based", "benchmark", "comparison", "data", "dataset", "datasets", "demonstrate", "demonstrates",
    "different", "effective", "error", "evaluate", "evaluated", "evaluation", "example", "experiment",
    "experimental", "experiments", "feature", "features", "framework", "high", "higher", "important",
    "improve", "improved", "improvement", "input", "large", "level", "low", "lower", "method",
    "methodology", "methods", "metric", "metrics", "model", "models", "number", "obtained", "optimal",
    "order", "output", "overall", "parameter", "parameters", "performance", "present", "presented",
    "previous", "problem", "process", "proposed", "propose", "rate", "real", "recent", "related",
    "result", "results", "sample", "samples", "set", "significant", "similar", "small", "standard",
    "state", "system", "systems", "task", "tasks", "technique", "techniques", "test", "testing",
    "time", "total", "training", "type", "value", "values", "various", "validation",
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

# Common academic synonym canonicalizer for lightweight paraphrase alignment
SYNONYM_MAP = {
    "utilize": "use", "utilizing": "use", "utilized": "use", "employ": "use", "employed": "use",
    "employing": "use", "leverage": "use", "leveraging": "use", "leveraged": "use",
    "demonstrate": "show", "demonstrates": "show", "demonstrated": "show", "indicate": "show",
    "indicates": "show", "illustrate": "show", "illustrates": "show", "reveal": "show",
    "enhance": "improve", "enhances": "improve", "enhanced": "improve", "boost": "improve",
    "decrease": "reduce", "decreases": "reduce", "decreased": "reduce", "diminish": "reduce",
    "minimize": "reduce", "lower": "reduce", "mitigate": "compensate", "mitigation": "compensate",
    "counteract": "compensate", "counteraction": "compensate", "correct": "compensate",
    "classify": "classif", "classification": "classif", "classifier": "classif", "classifiers": "classif",
    "predict": "predict", "prediction": "predict", "predictions": "predict", "predictive": "predict",
    "subset": "subset", "subsets": "subset", "descriptor": "feature", "descriptors": "feature",
    "attribute": "feature", "attributes": "feature", "variable": "feature", "variables": "feature",
    "dimensional": "dimension", "dimensionality": "dimension", "dimensions": "dimension",
    "evolutionary": "evolut", "genetic": "genet", "chromosom": "chromosom", "population": "populat",
    "ensemble": "ensembl", "ensembles": "ensembl", "olfactory": "olfact", "olfaction": "olfact",
    "chemical": "chemic", "chemosensor": "sensor", "chemosensors": "sensor", "sensors": "sensor",
    "arrays": "array", "drifting": "drift", "drifted": "drift", "degradation": "drift",
    "aging": "drift", "poisoning": "poison", "calibration": "calibrat", "recalibration": "calibrat",
    "accuracy": "accurac", "precision": "precis", "recall": "recal", "generalization": "generaliz",
    "overfitting": "overfit", "computational": "comput", "complexity": "complex",
    "architecture": "architect", "architectures": "architect", "mechanism": "mechan",
    "mechanisms": "mechan", "attention": "attent", "sequence": "sequenc", "sequences": "sequenc",
    "representation": "repres", "representations": "repres", "dependencies": "depend",
    "dependency": "depend", "optimization": "optim", "optimize": "optim", "optimized": "optim",
    "discriminative": "discrimin", "discrimination": "discrimin", "distinguish": "discrimin",
    "separability": "separ", "separation": "separ", "redundant": "redund", "redundancy": "redund",
    "irrelevant": "irrelev", "noise": "nois", "noisy": "nois",
}

ABBREV_RE = re.compile(r"\b(?:et al|fig|figs|eq|eqs|sec|tab|vol|no|nos|pp|dr|mr|mrs|ms|prof|vs|e\.g|i\.e|etc|proc|conf)\.$", re.I)
WORD_RE = re.compile(r"[A-Za-z0-9]+")


def light_stem(word: str) -> str:
    w = word.lower()
    if w in SYNONYM_MAP:
        return SYNONYM_MAP[w]
    if len(w) <= 4:
        return w
    for suf in ("ational", "tional", "ization", "fulness", "ousness", "iveness", "ements", "ement",
                "ments", "ment", "ities", "ility", "ations", "ation", "ators", "ator", "ising",
                "izing", "ised", "ized", "ingly", "edly", "iness", "ness", "less", "able", "ible",
                "ical", "ance", "ence", "ship", "ally", "ting", "ing", "ies", "ied", "ers", "ion",
                "ive", "ous", "ful", "al", "ic", "ed", "er", "es", "ly", "s"):
        if w.endswith(suf) and len(w) - len(suf) >= 4:
            cand = w[:-len(suf)]
            return SYNONYM_MAP.get(cand, cand)
    return w


def tokenize_with_offsets(text: str) -> List[Tuple[str, int, int]]:
    return [(m.group(0).lower(), m.start(), m.end()) for m in WORD_RE.finditer(text)]


def is_meaningful(word: str) -> bool:
    if len(word) < 2 or word.isdigit() or word in STOP_WORDS:
        return False
    return any(c.isalpha() for c in word)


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
        while e > s and text[e - 1].isspace():
            e -= 1
        if e - s < 35:
            return
        if bib_start >= 0 and bib_end > bib_start and s >= bib_start and s < bib_end:
            return
        raw = text[s:e]
        # Skip table rows / numeric dumps / citation lines
        toks = tokenize_with_offsets(raw)
        if len(toks) < 9:
            return
        alpha_toks = [t[0] for t in toks if any(c.isalpha() for c in t[0])]
        if len(alpha_toks) < 8 or (len(alpha_toks) / max(1, len(toks))) < 0.60:
            return
        # Skip raw reference entries if bib detection missed any
        if re.match(r"^\s*\[\d+\]\s+[A-Z]\.", raw):
            return
        content = [t[0] for t in toks if is_meaningful(t[0])]
        if len(content) < 5:
            return
        stems = [light_stem(w) for w in content]
        clean = re.sub(r"-\s*\n\s*", "", raw)
        clean = re.sub(r"\s+", " ", clean).strip()
        sentences.append({
            "char_start": s,
            "char_end": e,
            "page_start": find_page_for_offset(s, page_spans),
            "page_end": find_page_for_offset(max(s, e - 1), page_spans),
            "text": clean,
            "raw_excerpt": raw.strip(),
            "tokens": [t[0] for t in toks],
            "tok_offsets": [(s + t[1], s + t[2]) for t in toks],
            "content": content,
            "stems": stems,
            "stem_set": set(stems),
        })

    i = 0
    while i < n:
        c = text[i]
        # Split on double newlines or form feed
        if c == "\f" or (c == "\n" and i + 1 < n and text[i + 1] == "\n"):
            flush(start, i)
            i += 1
            while i < n and text[i] in "\r\n\f ":
                i += 1
            start = i
            continue
        if c in ".!?":
            # Skip decimal numbers like 99.46
            if c == "." and i > 0 and i + 1 < n and text[i - 1].isdigit() and text[i + 1].isdigit():
                i += 1
                continue
            # Skip abbreviations like Fig. / et al. / J.
            prefix = text[max(start, i - 14):i + 1]
            if c == "." and (ABBREV_RE.search(prefix) or (i >= 2 and text[i - 1].isalpha() and not text[i - 2].isalpha())):
                i += 1
                continue
            j = i + 1
            while j < n and text[j] in "\"')]":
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


def is_boilerplate_text(tokens: List[str], specific_stems: int) -> bool:
    if len(tokens) >= 18:
        return False
    joined = " ".join(tokens)
    for bp in BOILERPLATE_PHRASES:
        if bp in joined and specific_stems <= 2:
            return True
    if len(tokens) <= 10 and specific_stems == 0:
        return True
    return False


def range_overlap_ratio(a_s: int, a_e: int, ranges: List[Tuple[int, int]]) -> float:
    span = max(1, a_e - a_s)
    covered = 0
    for r_s, r_e in ranges:
        ov_s = max(a_s, r_s)
        ov_e = min(a_e, r_e)
        if ov_e > ov_s:
            covered += ov_e - ov_s
    return min(1.0, covered / span)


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
    min_pos = int(n * 0.30)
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
    priority_doc_ids: List[str],
    query_top_terms: List[str],
    max_total_candidates: int = 36,
) -> List[Dict[str, Any]]:
    """Load priority papers + top BM25/keyword local papers from SQLite."""
    cur = conn.cursor()
    selected_ids: List[str] = []
    seen = set()
    for did in priority_doc_ids:
        if did and did not in seen:
            selected_ids.append(did)
            seen.add(did)

    # Rank remaining local papers by title + abstract + sampled body term overlap
    if len(selected_ids) < max_total_candidates and query_top_terms:
        rows = cur.execute("SELECT id, title, abstract, authors_json, year, doi, source_url, source_type FROM papers WHERE indexed = 1").fetchall()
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
        f"SELECT id, title, authors_json, year, doi, source_url, source_type, full_text, page_spans_json "
        f"FROM papers WHERE id IN ({placeholders}) AND indexed = 1"
    )
    by_id = {}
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
        by_id[row[0]] = {
            "doc_id": row[0],
            "title": row[1] or row[0],
            "authors": authors,
            "year": row[3],
            "doi": row[4],
            "source_url": row[5],
            "source_type": row[6] or "uploaded_reference",
            "full_text": row[7] or "",
            "page_spans": spans_raw,
            "is_priority": row[0] in set(priority_doc_ids),
        }

    for did in selected_ids:
        if did in by_id:
            papers.append(by_id[did])
    return papers


def load_embedding_backend():
    """Load the best locally hosted dense embedding model (FastEmbed ONNX or Sentence-Transformers)."""
    # 1. FastEmbed (ONNX Runtime — lightweight, fast on CPU, no PyTorch needed)
    try:
        from fastembed import TextEmbedding  # type: ignore
        model_name = os.environ.get("SCHOLARTRACE_EMBED_MODEL", "BAAI/bge-small-en-v1.5")
        cache_dir = os.environ.get("SCHOLARTRACE_MODEL_CACHE", os.path.expanduser("~/.cache/scholartrace_models"))
        os.makedirs(cache_dir, exist_ok=True)
        model = TextEmbedding(model_name=model_name, cache_dir=cache_dir)

        def encode_fn(texts: List[str]):
            import numpy as np  # type: ignore
            vecs = list(model.embed(texts, batch_size=64))
            arr = np.asarray(vecs, dtype=np.float32)
            norms = np.linalg.norm(arr, axis=1, keepdims=True)
            norms[norms == 0] = 1.0
            return arr / norms

        return f"fastembed:{model_name}", encode_fn, True
    except Exception:
        pass

    # 2. Sentence-Transformers
    try:
        from sentence_transformers import SentenceTransformer  # type: ignore
        model_name = os.environ.get("SCHOLARTRACE_EMBED_MODEL", "all-MiniLM-L6-v2")
        model = SentenceTransformer(model_name)

        def encode_fn(texts: List[str]):
            import numpy as np  # type: ignore
            arr = model.encode(texts, batch_size=64, normalize_embeddings=True, show_progress_bar=False)
            return np.asarray(arr, dtype=np.float32)

        return f"sentence_transformers:{model_name}", encode_fn, True
    except Exception:
        pass

    return "tfidf_concept_fallback", None, False


def build_tfidf_vectors(q_texts: List[str], s_texts: List[str]) -> Tuple[List[Dict[str, float]], List[Dict[str, float]]]:
    """Pure-Python IDF-weighted stemmed unigram + light-bigram concept vectors (zero ML deps)."""
    all_texts = q_texts + s_texts
    docs_feats: List[Counter] = []
    df: Counter = Counter()
    for idx, txt in enumerate(all_texts):
        toks = [t[0] for t in tokenize_with_offsets(txt) if is_meaningful(t[0])]
        stems = [light_stem(w) for w in toks]
        c: Counter = Counter()
        for st in stems:
            weight = 1.6 if st not in GENERIC_ACADEMIC_WORDS else 0.60
            c[f"u:{st}"] += weight
        for a, b in zip(stems, stems[1:]):
            if a != b:
                c[f"b:{a}_{b}"] += 0.55
        docs_feats.append(c)
        # Compute document frequency primarily on source sentences when corpus is large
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


def run_hybrid_nlp(payload: Dict[str, Any]) -> Dict[str, Any]:
    sub_text = payload.get("submitted_text") or ""
    page_spans = payload.get("page_spans") or [{"page": 1, "char_start": 0, "char_end": len(sub_text)}]
    bib_span = payload.get("bib_span") or {}
    bib_start = int(bib_span.get("start", -1)) if bib_span else -1
    bib_end = int(bib_span.get("end", -1)) if bib_span else -1
    existing_ranges = [
        (int(r[0]), int(r[1]))
        for r in (payload.get("existing_lexical_ranges") or [])
        if isinstance(r, list) and len(r) >= 2
    ]
    priority_doc_ids = [str(x) for x in (payload.get("priority_doc_ids") or []) if x]
    db_path = payload.get("db_path") or ""
    enable_semantic = bool(payload.get("enable_semantic", True))
    max_candidates = int(payload.get("max_candidates", 36))

    q_sents = segment_sentences(sub_text, page_spans, bib_start, bib_end)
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
            },
        }

    # Compute top informative query terms for candidate selection
    q_term_freq: Counter = Counter()
    for qs in q_sents:
        for w in qs["content"]:
            if len(w) >= 4 and w not in GENERIC_ACADEMIC_WORDS:
                q_term_freq[w] += 1
    top_terms = [w for w, _ in q_term_freq.most_common(30)]

    conn = sqlite3.connect(f"file:{db_path}?mode=ro", uri=True)
    try:
        candidates = select_candidate_papers(conn, priority_doc_ids, top_terms, max_candidates)
    finally:
        conn.close()

    # Segment all candidate papers (excluding each source paper's own bibliography too!)
    src_sents: List[Dict[str, Any]] = []
    stem_to_src_indices: Dict[str, List[int]] = defaultdict(list)

    for paper in candidates:
        ft = paper["full_text"]
        sb_s, sb_e = detect_bib_span_py(ft)
        psents = segment_sentences(ft, paper["page_spans"], sb_s, sb_e)
        # Cap extremely huge books/theses at 450 sentences to keep runtime snappy
        if len(psents) > 450:
            psents = psents[:450]
        for ps in psents:
            idx = len(src_sents)
            ps["doc_id"] = paper["doc_id"]
            ps["paper_title"] = paper["title"]
            ps["authors"] = paper["authors"]
            ps["year"] = paper["year"]
            ps["doi"] = paper["doi"]
            ps["source_url"] = paper["source_url"]
            ps["source_type"] = paper["source_type"]
            src_sents.append(ps)
            for st in ps["stem_set"]:
                if len(stem_to_src_indices[st]) < 600:
                    stem_to_src_indices[st].append(idx)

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

        # Fast candidate sentence voting via inverted stem index
        votes: Counter = Counter()
        for st in q_stems:
            postings = stem_to_src_indices.get(st)
            if not postings:
                continue
            w_boost = 1.5 if st not in GENERIC_ACADEMIC_WORDS else 0.7
            for sidx in postings:
                votes[sidx] += w_boost

        if not votes:
            continue

        best_mod = None
        for sidx, _ in votes.most_common(6):
            ss = src_sents[sidx]
            shared = q_stems & ss["stem_set"]
            if len(shared) < 5:
                continue
            specific_shared = sum(1 for st in shared if st not in GENERIC_ACADEMIC_WORDS)
            if specific_shared < 3:
                continue

            # Run stem-level DP LCS on truncated sentence tokens (max 90 tokens)
            qa_stems = [light_stem(t) for t in qs["tokens"][:90]]
            sb_stems = [light_stem(t) for t in ss["tokens"][:90]]
            lcs_len, al_a, al_b = token_stem_lcs(qa_stems, sb_stems)
            if lcs_len < 10:
                continue

            q_span_toks = al_a[-1] - al_a[0] + 1
            s_span_toks = al_b[-1] - al_b[0] + 1
            denom = max(q_span_toks, s_span_toks, 1)
            align_ratio = lcs_len / denom

            # Count distinct meaningful & domain-specific aligned stems
            aligned_q_words = [qs["tokens"][idx] for idx in al_a]
            meaningful_aligned = [w for w in aligned_q_words if is_meaningful(w)]
            distinct_meaningful = len({light_stem(w) for w in meaningful_aligned})
            specific_aligned = len({light_stem(w) for w in meaningful_aligned if w not in GENERIC_ACADEMIC_WORDS})

            if distinct_meaningful < 6 or specific_aligned < 3:
                continue
            if align_ratio < 0.56:
                continue
            # Require local density (no massive gaps inside aligned sequence)
            max_gap = max(
                max((al_a[k] - al_a[k - 1] for k in range(1, len(al_a))), default=1),
                max((al_b[k] - al_b[k - 1] for k in range(1, len(al_b))), default=1),
            )
            if max_gap > 6:
                continue
            if is_boilerplate_text(aligned_q_words, specific_aligned):
                continue

            # Compute exact char offsets of the aligned subregion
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
    # Stage 2: Semantic Embedding Comparison (Separate Review Metric)
    # =========================================================================
    semantic_matches: List[Dict[str, Any]] = []
    backend_name = "disabled"
    dense_active = False
    reviewed_units = 0

    if enable_semantic and src_sents:
        # Select eligible query sentences not already covered by exact/modified lexical matches
        q_sem_units: List[Dict[str, Any]] = []
        for qs in q_sents:
            if len(qs["content"]) < 7:
                continue
            if range_overlap_ratio(qs["char_start"], qs["char_end"], mod_covered_ranges) >= 0.55:
                continue
            q_sem_units.append(qs)

        reviewed_units = len(q_sem_units)

        if q_sem_units:
            backend_name, encode_fn, dense_active = load_embedding_backend()

            # Pre-filter candidate source sentences to keep embedding matrix fast and high-precision:
            # Keep sentences that share >= 2 meaningful stems with ANY query unit, plus top sentences from priority papers
            cand_src_indices = set()
            for qs in q_sem_units:
                votes: Counter = Counter()
                for st in qs["stem_set"]:
                    for sidx in stem_to_src_indices.get(st, ()):
                        votes[sidx] += 1.4 if st not in GENERIC_ACADEMIC_WORDS else 0.6
                for sidx, sc in votes.most_common(12):
                    if sc >= 1.8:
                        cand_src_indices.add(sidx)

            # Also include up to 40 representative sentences per priority paper for pure synonym paraphrases
            if dense_active:
                per_doc_cnt: Counter = Counter()
                for idx, ss in enumerate(src_sents):
                    if len(ss["content"]) >= 8 and ss["doc_id"] in set(priority_doc_ids):
                        if per_doc_cnt[ss["doc_id"]] < 45:
                            cand_src_indices.add(idx)
                            per_doc_cnt[ss["doc_id"]] += 1

            # Bound total embedded source sentences to 1800 for fast CPU execution
            cand_src_list = sorted(cand_src_indices)[:1800]

            if cand_src_list:
                q_texts = [u["text"] for u in q_sem_units]
                s_texts = [src_sents[i]["text"] for i in cand_src_list]

                raw_hits: List[Dict[str, Any]] = []
                if dense_active and encode_fn is not None:
                    import numpy as np  # type: ignore
                    q_vecs = encode_fn(q_texts)
                    s_vecs = encode_fn(s_texts)
                    sim_mat = np.matmul(q_vecs, s_vecs.T)

                    for qi, qs in enumerate(q_sem_units):
                        row = sim_mat[qi]
                        best_j = int(np.argmax(row))
                        best_cos = float(row[best_j])
                        # Threshold for BGE-small / MiniLM: >= 0.78 semantic, >= 0.84 strong paraphrase
                        if best_cos < 0.78:
                            continue
                        ss = src_sents[cand_src_list[best_j]]
                        # Guard against trivial topic-only overlap & extreme length mismatch
                        len_ratio = len(qs["tokens"]) / max(1, len(ss["tokens"]))
                        if len_ratio < 0.35 or len_ratio > 2.8:
                            continue
                        shared_stems = qs["stem_set"] & ss["stem_set"]
                        specific_shared = sum(1 for st in shared_stems if st not in GENERIC_ACADEMIC_WORDS)
                        # Pure subject-matter guard: below 0.84 require >= 3 shared concepts OR >= 0.84 dense paraphrase
                        if best_cos < 0.84 and len(shared_stems) < 3:
                            continue
                        if is_boilerplate_text(qs["tokens"], max(specific_shared, 1)):
                            continue
                        cat = "paraphrase_candidate" if best_cos >= 0.84 else "semantic_related"
                        raw_hits.append({
                            "doc_id": ss["doc_id"],
                            "paper_title": ss["paper_title"],
                            "authors": ss["authors"],
                            "year": ss["year"],
                            "doi": ss["doi"],
                            "source_url": ss["source_url"],
                            "source_type": ss["source_type"],
                            "category": cat,
                            "cosine_similarity": round(best_cos, 4),
                            "query_char_start": qs["char_start"],
                            "query_char_end": qs["char_end"],
                            "source_char_start": ss["char_start"],
                            "source_char_end": ss["char_end"],
                            "query_page_start": qs["page_start"],
                            "query_page_end": qs["page_end"],
                            "source_page_start": ss["page_start"],
                            "source_page_end": ss["page_end"],
                            "word_count": len(qs["tokens"]),
                            "query_excerpt": qs["raw_excerpt"],
                            "source_excerpt": ss["raw_excerpt"],
                        })
                else:
                    # Pure-Python concept TF-IDF cosine similarity fallback
                    q_vecs, s_vecs = build_tfidf_vectors(q_texts, s_texts)
                    for qi, qs in enumerate(q_sem_units):
                        best_cos = 0.0
                        best_j = -1
                        qv = q_vecs[qi]
                        for sj, sv in enumerate(s_vecs):
                            c = sparse_cosine(qv, sv)
                            if c > best_cos:
                                best_cos = c
                                best_j = sj
                        if best_j < 0 or best_cos < 0.42:
                            continue
                        ss = src_sents[cand_src_list[best_j]]
                        len_ratio = len(qs["tokens"]) / max(1, len(ss["tokens"]))
                        if len_ratio < 0.35 or len_ratio > 2.8:
                            continue
                        shared_stems = qs["stem_set"] & ss["stem_set"]
                        specific_shared = sum(1 for st in shared_stems if st not in GENERIC_ACADEMIC_WORDS)
                        if len(shared_stems) < 5 or specific_shared < 4:
                            continue
                        if is_boilerplate_text(qs["tokens"], specific_shared):
                            continue
                        cat = "paraphrase_candidate" if best_cos >= 0.50 else "semantic_related"
                        raw_hits.append({
                            "doc_id": ss["doc_id"],
                            "paper_title": ss["paper_title"],
                            "authors": ss["authors"],
                            "year": ss["year"],
                            "doi": ss["doi"],
                            "source_url": ss["source_url"],
                            "source_type": ss["source_type"],
                            "category": cat,
                            "cosine_similarity": round(best_cos, 4),
                            "query_char_start": qs["char_start"],
                            "query_char_end": qs["char_end"],
                            "source_char_start": ss["char_start"],
                            "source_char_end": ss["char_end"],
                            "query_page_start": qs["page_start"],
                            "query_page_end": qs["page_end"],
                            "source_page_start": ss["page_start"],
                            "source_page_end": ss["page_end"],
                            "word_count": len(qs["tokens"]),
                            "query_excerpt": qs["raw_excerpt"],
                            "source_excerpt": ss["raw_excerpt"],
                        })

                # Deduplicate overlapping query regions and keep top 25 highest-scoring semantic passages
                raw_hits.sort(key=lambda h: (-h["cosine_similarity"], h["query_char_start"]))
                accepted_spans: List[Tuple[int, int]] = []
                for h in raw_hits:
                    if range_overlap_ratio(h["query_char_start"], h["query_char_end"], accepted_spans) >= 0.50:
                        continue
                    accepted_spans.append((h["query_char_start"], h["query_char_end"]))
                    semantic_matches.append(h)
                    if len(semantic_matches) >= 25:
                        break
                semantic_matches.sort(key=lambda h: h["query_char_start"])
                for idx, h in enumerate(semantic_matches, 1):
                    h["semantic_id"] = f"sem_{idx}"

    total_eligible_words = sum(len(qs["tokens"]) for qs in q_sents)
    sem_words = sum(h["word_count"] for h in semantic_matches)
    sem_pct = round(min(100.0, (sem_words / max(1, total_eligible_words)) * 100.0), 2) if semantic_matches else 0.0
    max_cos = round(max((h["cosine_similarity"] for h in semantic_matches), default=0.0), 4)
    avg_cos = round(sum(h["cosine_similarity"] for h in semantic_matches) / len(semantic_matches), 4) if semantic_matches else 0.0
    para_cnt = sum(1 for h in semantic_matches if h["category"] == "paraphrase_candidate")
    rel_cnt = len(semantic_matches) - para_cnt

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
            "review_note": (
                "Semantic relatedness is reported separately from lexical textual similarity for "
                "human academic review. Shared subject matter or domain vocabulary alone does not "
                "indicate plagiarism."
            ),
        },
    }


def main() -> int:
    parser = argparse.ArgumentParser(description="ScholarTrace Hybrid NLP Engine")
    parser.add_argument("--input", required=True, help="Path to JSON input payload")
    parser.add_argument("--output", required=True, help="Path to JSON output result")
    args = parser.parse_args()

    with open(args.input, "r", encoding="utf-8") as fp:
        payload = json.load(fp)
    result = run_hybrid_nlp(payload)
    with open(args.output, "w", encoding="utf-8") as fp:
        json.dump(result, fp, ensure_ascii=False)
    return 0


if __name__ == "__main__":
    sys.exit(main())
