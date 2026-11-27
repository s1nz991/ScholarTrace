#define _POSIX_C_SOURCE 200809L

#include "st_intervals.h"
#include "st_inverted_index.h"
#include "st_rolling_hash.h"
#include "st_similarity.h"
#include "st_tokenizer.h"
#include "st_winnowing.h"
#include "cJSON.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define NUM_REF_DOCS 40
#define WORDS_PER_REF 600
#define NUM_QUERIES 12
#define MIN_PASSAGE_LEN 8

static double now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

static uint64_t g_rng = 2026;
static uint32_t rng_next(void) {
    g_rng = g_rng * UINT64_C(6364136223846793005) + UINT64_C(1442695040888963407);
    return (uint32_t)(g_rng >> 33);
}

static const char *DOMAINS[4][24] = {
    {"tensor","gradient","manifold","eigenvalue","kernel","bayesian","posterior","variational",
     "stochastic","convergence","regularization","convex","optimization","backpropagation","embedding","attention",
     "spectral","laplacian","simplex","entropy","hessian","jacobian","projection","subspace"},
    {"protocol","quorum","consensus","replication","partition","latency","throughput","byzantine",
     "asynchronous","snapshot","linearizable","serializable","sharding","epoch","raft","paxos",
     "gossip","membership","heartbeat","failover","durability","checkpoint","commit","proposal"},
    {"genome","transcript","protein","folding","ribosome","codon","nucleotide","chromatin",
     "methylation","promoter","enhancer","splice","exon","intron","pathway","metabolic",
     "enzyme","catalyst","substrate","binding","affinity","receptor","ligand","membrane"},
    {"compiler","bytecode","register","allocation","liveness","dominator","inlining","vectorization",
     "unrolling","prefetch","cache","associativity","branch","predictor","pipeline","superscalar",
     "speculative","reorder","buffer","instruction","decoder","bandwidth","coherence","allocator"}
};

static char *gen_doc_text(int domain_idx, int word_count, const char *tag) {
    size_t cap = (size_t)word_count * 24 + 64;
    char *buf = (char *)malloc(cap);
    size_t len = 0;
    for (int i = 0; i < word_count; i++) {
        if (i > 0) buf[len++] = ' ';
        if (i % 4 == 0) {
            len += (size_t)snprintf(buf + len, cap - len, "%sterm%d", tag, i / 4);
        } else {
            const char *w = DOMAINS[domain_idx % 4][rng_next() % 24];
            len += (size_t)snprintf(buf + len, cap - len, "%s", w);
        }
        if ((i + 1) % 16 == 0) buf[len++] = '.';
    }
    buf[len] = '\0';
    return buf;
}

typedef struct {
    StTokenizedDoc docs[NUM_REF_DOCS];
} BenchCorpus;

static const StTokenizedDoc *bench_lookup(const char *doc_id, void *ctx) {
    const BenchCorpus *bc = (const BenchCorpus *)ctx;
    for (int i = 0; i < NUM_REF_DOCS; i++) {
        if (strcmp(bc->docs[i].doc_id, doc_id) == 0) return &bc->docs[i];
    }
    return NULL;
}

/* Brute-force pairwise exact-matching baseline scanning ALL reference docs */
static void brute_force_exact(
    const StTokenizedDoc *query_doc,
    const BenchCorpus *corpus,
    size_t min_len,
    StInterval **out_merged,
    size_t *out_cnt
) {
    size_t nq = query_doc->token_count;
    StInterval *raw = (StInterval *)malloc((nq + 1) * sizeof(StInterval));
    size_t rcnt = 0;

    for (int d = 0; d < NUM_REF_DOCS; d++) {
        const StTokenizedDoc *ref = &corpus->docs[d];
        size_t ns = ref->token_count;
        size_t i = 0;
        while (i + min_len <= nq) {
            const char *qf = query_doc->tokens[i].normalized;
            const char *ql = query_doc->tokens[i + min_len - 1].normalized;
            size_t best = 0;
            for (size_t j = 0; j + min_len <= ns; j++) {
                if (strcmp(ref->tokens[j].normalized, qf) != 0) continue;
                if (strcmp(ref->tokens[j + min_len - 1].normalized, ql) != 0) continue;
                size_t l = 1;
                while (i + l < nq && j + l < ns &&
                       strcmp(query_doc->tokens[i + l].normalized, ref->tokens[j + l].normalized) == 0) {
                    l++;
                }
                if (l >= min_len && l > best) best = l;
            }
            if (best >= min_len) {
                raw[rcnt].start = i;
                raw[rcnt].end = i + best;
                rcnt++;
                i += best;
            } else {
                i++;
            }
        }
    }
    st_merge_intervals(raw, rcnt, out_merged, out_cnt);
    free(raw);
}

typedef struct {
    char source_doc_id[32];
    size_t start_tok;
    size_t end_tok;
} GroundTruth;

static double span_iou(size_t as, size_t ae, size_t bs, size_t be) {
    size_t is = (as > bs) ? as : bs;
    size_t ie = (ae < be) ? ae : be;
    size_t inter = (ie > is) ? (ie - is) : 0;
    size_t us = (as < bs) ? as : bs;
    size_t ue = (ae > be) ? ae : be;
    size_t uni = (ue > us) ? (ue - us) : 0;
    return uni > 0 ? ((double)inter / (double)uni) : 0.0;
}

int main(void) {
    char *raw_texts[NUM_REF_DOCS];
    for (int d = 0; d < NUM_REF_DOCS; d++) {
        char tag[16];
        snprintf(tag, sizeof(tag), "r%d", d);
        raw_texts[d] = gen_doc_text(d, WORDS_PER_REF, tag);
    }

    /* 1. Measure pure-C index construction time */
    BenchCorpus *corpus = (BenchCorpus *)calloc(1, sizeof(BenchCorpus));
    StInvertedIndex *index = st_index_create(16384);
    size_t total_ref_tokens = 0;

    double t_idx_start = now_ms();
    for (int d = 0; d < NUM_REF_DOCS; d++) {
        char doc_id[32];
        snprintf(doc_id, sizeof(doc_id), "synth_ref_%03d", d);
        st_tokenize_text(raw_texts[d], doc_id, false, false, &corpus->docs[d]);
        total_ref_tokens += corpus->docs[d].token_count;

        StKGramHash *kg = NULL;
        size_t kcnt = 0;
        st_compute_rolling_hashes(corpus->docs[d].tokens, corpus->docs[d].token_count, ST_DEFAULT_K, true, &kg, &kcnt);
        StFingerprint *fps = NULL;
        size_t fcnt = 0;
        st_winnow(kg, kcnt, ST_DEFAULT_W, &fps, &fcnt);
        free(kg);
        st_index_insert_document(index, doc_id, fps, fcnt, NULL);
        free(fps);
    }
    double index_build_ms = now_ms() - t_idx_start;

    /* 2. Run 12 deterministic benchmark queries (8 exact-2-src, 2 exact+modified, 2 unrelated) */
    int tp = 0, fp = 0, fn = 0;
    double sum_idx_ms = 0.0, sum_bf_ms = 0.0;
    size_t sum_candidates = 0;
    int agreement_cnt = 0;

    for (int qi = 0; qi < NUM_QUERIES; qi++) {
        GroundTruth gts[4];
        int gt_cnt = 0;
        char qbuf[16384];
        size_t qlen = 0;
        size_t cur_toks = 0;

        char tag_a[16], tag_b[16], tag_c[16];
        snprintf(tag_a, sizeof(tag_a), "q%da", qi);
        snprintf(tag_b, sizeof(tag_b), "q%db", qi);
        snprintf(tag_c, sizeof(tag_c), "q%dc", qi);

        if (qi < 10) {
            /* Original prefix */
            char *s1 = gen_doc_text(qi + 1, 60, tag_a);
            StTokenizedDoc tmp;
            st_tokenize_text(s1, "t", false, false, &tmp);
            qlen += (size_t)snprintf(qbuf + qlen, sizeof(qbuf) - qlen, "%s ", s1);
            cur_toks += tmp.token_count;
            st_tokenized_doc_free(&tmp);
            free(s1);

            /* Passage 1: exact from ref r1 */
            int r1 = (qi * 3) % NUM_REF_DOCS;
            size_t span1 = 24;
            size_t pos1 = 30 + (rng_next() % 400);
            gts[gt_cnt].start_tok = cur_toks;
            snprintf(gts[gt_cnt].source_doc_id, sizeof(gts[gt_cnt].source_doc_id), "%s", corpus->docs[r1].doc_id);
            for (size_t t = 0; t < span1; t++) {
                qlen += (size_t)snprintf(qbuf + qlen, sizeof(qbuf) - qlen, "%s ", corpus->docs[r1].tokens[pos1 + t].normalized);
            }
            cur_toks += span1;
            gts[gt_cnt].end_tok = cur_toks;
            gt_cnt++;

            /* Middle original */
            char *s2 = gen_doc_text(qi + 2, 55, tag_b);
            st_tokenize_text(s2, "t", false, false, &tmp);
            qlen += (size_t)snprintf(qbuf + qlen, sizeof(qbuf) - qlen, "%s ", s2);
            cur_toks += tmp.token_count;
            st_tokenized_doc_free(&tmp);
            free(s2);

            /* Passage 2: exact (qi < 8) or lightly modified with 2 word edits (qi == 8, 9) */
            int r2 = (qi * 3 + 5) % NUM_REF_DOCS;
            size_t span2 = 26;
            size_t pos2 = 40 + (rng_next() % 400);
            gts[gt_cnt].start_tok = cur_toks;
            snprintf(gts[gt_cnt].source_doc_id, sizeof(gts[gt_cnt].source_doc_id), "%s", corpus->docs[r2].doc_id);
            for (size_t t = 0; t < span2; t++) {
                if (qi >= 8 && (t == 7 || t == 15)) {
                    qlen += (size_t)snprintf(qbuf + qlen, sizeof(qbuf) - qlen, "modword%d_%zu ", qi, t);
                } else {
                    qlen += (size_t)snprintf(qbuf + qlen, sizeof(qbuf) - qlen, "%s ", corpus->docs[r2].tokens[pos2 + t].normalized);
                }
            }
            cur_toks += span2;
            gts[gt_cnt].end_tok = cur_toks;
            gt_cnt++;

            /* Original suffix */
            char *s3 = gen_doc_text(qi + 3, 45, tag_c);
            qlen += (size_t)snprintf(qbuf + qlen, sizeof(qbuf) - qlen, "%s", s3);
            free(s3);
        } else {
            /* Unrelated document */
            char *u = gen_doc_text(qi + 1, 220, tag_a);
            snprintf(qbuf, sizeof(qbuf), "%s", u);
            free(u);
        }

        StTokenizedDoc qdoc;
        st_tokenize_text(qbuf, "bench_q", false, false, &qdoc);

        /* Full C17 analysis (exact + bounded LCS) for precision/recall/F1 */
        StAnalysisConfig cfg_full = st_default_config();
        StSimilarityResult res_full;
        st_analyze_document(&qdoc, index, bench_lookup, corpus, &cfg_full, &res_full);

        /* Exact-only indexed vs exact-only brute-force timing */
        StAnalysisConfig cfg_exact = st_default_config();
        cfg_exact.enable_lcs = false;
        double t0 = now_ms();
        StSimilarityResult res_exact;
        st_analyze_document(&qdoc, index, bench_lookup, corpus, &cfg_exact, &res_exact);
        double idx_ms = now_ms() - t0;
        sum_idx_ms += idx_ms;
        sum_candidates += res_exact.candidate_doc_count;

        double t1 = now_ms();
        StInterval *bf_ivs = NULL;
        size_t bf_cnt = 0;
        brute_force_exact(&qdoc, corpus, MIN_PASSAGE_LEN, &bf_ivs, &bf_cnt);
        double bf_ms = now_ms() - t1;
        sum_bf_ms += bf_ms;

        bool agrees = (bf_cnt == res_exact.merged_exact_count);
        for (size_t i = 0; agrees && i < bf_cnt; i++) {
            if (bf_ivs[i].start != res_exact.merged_exact_intervals[i].start ||
                bf_ivs[i].end != res_exact.merged_exact_intervals[i].end) {
                agrees = false;
            }
        }
        if (agrees) agreement_cnt++;
        free(bf_ivs);

        /* Evaluate passage-level TP/FP/FN using merged spans per source */
        bool gt_matched[4] = {false, false, false, false};
        for (size_t s = 0; s < res_full.ranked_source_count; s++) {
            const char *sid = res_full.ranked_sources[s].doc_id;
            StInterval raw_p[64];
            size_t rp_cnt = 0;
            for (size_t p = 0; p < res_full.all_passage_count && rp_cnt < 64; p++) {
                if (strcmp(res_full.all_passages[p].doc_id, sid) == 0) {
                    raw_p[rp_cnt].start = res_full.all_passages[p].query_start_token;
                    raw_p[rp_cnt].end = res_full.all_passages[p].query_end_token;
                    rp_cnt++;
                }
            }
            StInterval *mp = NULL;
            size_t mp_cnt = 0;
            st_merge_intervals(raw_p, rp_cnt, &mp, &mp_cnt);
            for (size_t m = 0; m < mp_cnt; m++) {
                bool hit = false;
                for (int g = 0; g < gt_cnt; g++) {
                    if (!gt_matched[g] && strcmp(sid, gts[g].source_doc_id) == 0 &&
                        span_iou(mp[m].start, mp[m].end, gts[g].start_tok, gts[g].end_tok) >= 0.50) {
                        gt_matched[g] = true;
                        hit = true;
                        break;
                    }
                }
                if (hit) tp++; else fp++;
            }
            free(mp);
        }
        for (int g = 0; g < gt_cnt; g++) {
            if (!gt_matched[g]) fn++;
        }

        st_similarity_result_free(&res_full);
        st_similarity_result_free(&res_exact);
        st_tokenized_doc_free(&qdoc);
    }

    double precision = (tp + fp > 0) ? ((double)tp / (double)(tp + fp)) : 1.0;
    double recall = (tp + fn > 0) ? ((double)tp / (double)(tp + fn)) : 1.0;
    double f1 = (precision + recall > 0.0) ? (2.0 * precision * recall / (precision + recall)) : 0.0;
    double avg_idx_ms = sum_idx_ms / (double)NUM_QUERIES;
    double avg_bf_ms = sum_bf_ms / (double)NUM_QUERIES;
    double speedup = (avg_idx_ms > 0.0) ? (avg_bf_ms / avg_idx_ms) : 0.0;

    printf("=== ScholarTrace ISO C17 Deterministic Synthetic Benchmark ===\n");
    printf("Reference Corpus            : %d docs (%zu tokens)\n", NUM_REF_DOCS, total_ref_tokens);
    printf("Indexed Fingerprints        : %zu unique (%zu postings)\n",
           st_index_unique_fingerprint_count(index), st_index_total_posting_count(index));
    printf("Index Construction Time     : %.3f ms\n", index_build_ms);
    printf("Passage Detection Accuracy  : Precision=%.4f, Recall=%.4f, F1=%.4f (TP=%d, FP=%d, FN=%d)\n",
           precision, recall, f1, tp, fp, fn);
    printf("Avg Query Time (C17 Index)  : %.3f ms (avg %.2f candidates)\n",
           avg_idx_ms, (double)sum_candidates / (double)NUM_QUERIES);
    printf("Avg Query Time (Brute-Force): %.3f ms (%d docs scanned)\n", avg_bf_ms, NUM_REF_DOCS);
    printf("Measured Speedup            : %.2fx | Exact-interval agreement: %d/%d\n",
           speedup, agreement_cnt, NUM_QUERIES);

    /* Save verified C17 benchmark JSON */
    cJSON *out = cJSON_CreateObject();
    cJSON_AddStringToObject(out, "implementation", "ISO C17");
    cJSON_AddNumberToObject(out, "reference_corpus_size", NUM_REF_DOCS);
    cJSON_AddNumberToObject(out, "total_reference_tokens", (double)total_ref_tokens);
    cJSON_AddNumberToObject(out, "unique_fingerprints_indexed", (double)st_index_unique_fingerprint_count(index));
    cJSON_AddNumberToObject(out, "total_fingerprint_postings", (double)st_index_total_posting_count(index));
    cJSON_AddNumberToObject(out, "index_construction_time_ms", index_build_ms);
    cJSON_AddNumberToObject(out, "true_positives", tp);
    cJSON_AddNumberToObject(out, "false_positives", fp);
    cJSON_AddNumberToObject(out, "false_negatives", fn);
    cJSON_AddNumberToObject(out, "precision", precision);
    cJSON_AddNumberToObject(out, "recall", recall);
    cJSON_AddNumberToObject(out, "f1_score", f1);
    cJSON_AddNumberToObject(out, "avg_indexed_analysis_ms", avg_idx_ms);
    cJSON_AddNumberToObject(out, "avg_brute_force_analysis_ms", avg_bf_ms);
    cJSON_AddNumberToObject(out, "speedup_factor", speedup);
    cJSON_AddNumberToObject(out, "avg_candidates_retrieved", (double)sum_candidates / (double)NUM_QUERIES);
    cJSON_AddNumberToObject(out, "exact_interval_agreement", agreement_cnt);
    cJSON_AddNumberToObject(out, "num_queries", NUM_QUERIES);

    char *pretty = cJSON_Print(out);
    FILE *jf = fopen("data/metadata/benchmark_c_results.json", "wb");
    if (jf && pretty) {
        fputs(pretty, jf);
        fclose(jf);
        printf("Saved verified C17 benchmark JSON to data/metadata/benchmark_c_results.json\n");
    }
    free(pretty);
    cJSON_Delete(out);

    for (int d = 0; d < NUM_REF_DOCS; d++) {
        st_tokenized_doc_free(&corpus->docs[d]);
        free(raw_texts[d]);
    }
    free(corpus);
    st_index_destroy(index);
    return 0;
}
