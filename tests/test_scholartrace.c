#define _POSIX_C_SOURCE 200809L

#include "st_academic_search.h"
#include "st_analytics.h"
#include "st_bulk_importer.h"
#include "st_doc_parser.h"
#include "st_fulltext_retriever.h"
#include "st_http_client.h"
#include "st_intervals.h"
#include "st_inverted_index.h"
#include "st_lcs.h"
#include "st_merge_sort.h"
#include "st_online_analysis.h"
#include "st_passage_matcher.h"
#include "st_platform.h"
#include "st_reference_extractor.h"
#include "st_report.h"
#include "st_repository.h"
#include "st_rolling_hash.h"
#include "st_similarity.h"
#include "st_tokenizer.h"
#include "st_winnowing.h"
#include "miniz.h"
#include "sqlite3.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int make_temp_db_paths(const char *tag, char *db_path, size_t db_sz, char *papers_dir, size_t p_sz) {
    if (st_create_temp_file(tag, db_path, db_sz) != 0) return -1;
    st_unlink_file(db_path);
    snprintf(papers_dir, p_sz, "%s_papers", db_path);
    return 0;
}

static void st_test_setenv(const char *k, const char *v) {
#ifdef _WIN32
    _putenv_s(k, v ? v : "");
#else
    if (v) setenv(k, v, 1);
    else unsetenv(k);
#endif
}

static int g_passed = 0;
static int g_failed = 0;

#define ASSERT_TRUE(cond, msg)                                                           \
    do {                                                                                 \
        if (!(cond)) {                                                                   \
            fprintf(stderr, "  [FAIL] %s:%d: %s\n", __FILE__, __LINE__, (msg));          \
            return 1;                                                                    \
        }                                                                                \
    } while (0)

#define RUN_TEST(fn)                                                                     \
    do {                                                                                 \
        printf("Running %-62s ", #fn);                                                   \
        fflush(stdout);                                                                  \
        if ((fn)() == 0) {                                                               \
            printf("[PASS]\n");                                                          \
            g_passed++;                                                                  \
        } else {                                                                         \
            printf("[FAIL]\n");                                                          \
            g_failed++;                                                                  \
        }                                                                                \
    } while (0)

/* In-memory corpus helper for pure DSA unit tests */
typedef struct {
    StTokenizedDoc docs[8];
    size_t count;
    StInvertedIndex *idx;
} MemCorpus;

static const StTokenizedDoc *mem_lookup(const char *doc_id, void *ctx) {
    const MemCorpus *mc = (const MemCorpus *)ctx;
    for (size_t i = 0; i < mc->count; i++) {
        if (strcmp(mc->docs[i].doc_id, doc_id) == 0) return &mc->docs[i];
    }
    return NULL;
}

static void mem_corpus_init(MemCorpus *mc) {
    memset(mc, 0, sizeof(*mc));
    mc->idx = st_index_create(256);
}

static void mem_corpus_add(MemCorpus *mc, const char *doc_id, const char *text) {
    StTokenizedDoc *td = &mc->docs[mc->count++];
    st_tokenize_text(text, doc_id, false, false, td);
    StKGramHash *kg = NULL;
    size_t kcnt = 0;
    st_compute_rolling_hashes(td->tokens, td->token_count, ST_DEFAULT_K, true, &kg, &kcnt);
    StFingerprint *fps = NULL;
    size_t fcnt = 0;
    st_winnow(kg, kcnt, ST_DEFAULT_W, &fps, &fcnt);
    free(kg);
    st_index_insert_document(mc->idx, doc_id, fps, fcnt, NULL);
    free(fps);
}

static void mem_corpus_free(MemCorpus *mc) {
    for (size_t i = 0; i < mc->count; i++) st_tokenized_doc_free(&mc->docs[i]);
    st_index_destroy(mc->idx);
}

/* Test 1: Identical documents -> 100% similarity */
static int test_01_identical_documents(void) {
    const char *text =
        "Transformer architectures rely entirely on self-attention mechanisms to model global "
        "dependencies between input and output sequences without recurrence or convolution layers. "
        "Multi-head attention projects queries, keys, and values into distinct representation subspaces "
        "so the model can jointly attend to information at different positions.";

    MemCorpus mc;
    mem_corpus_init(&mc);
    mem_corpus_add(&mc, "ref_1", text);

    StTokenizedDoc q;
    st_tokenize_text(text, "query", false, false, &q);
    StSimilarityResult res;
    int rc = st_analyze_document(&q, mc.idx, mem_lookup, &mc, NULL, &res);

    ASSERT_TRUE(rc == 0, "analysis succeeded");
    ASSERT_TRUE(res.overall_similarity_percent == 100.0, "overall == 100.0");
    ASSERT_TRUE(res.exact_similarity_percent == 100.0, "exact == 100.0");
    ASSERT_TRUE(res.additional_approx_similarity_percent == 0.0, "approx == 0.0");
    ASSERT_TRUE(res.ranked_source_count == 1, "1 source");
    ASSERT_TRUE(res.unique_exact_matched_tokens == res.eligible_query_tokens, "all tokens matched");

    st_similarity_result_free(&res);
    st_tokenized_doc_free(&q);
    mem_corpus_free(&mc);
    return 0;
}

/* Test 2: Unrelated documents -> 0% similarity */
static int test_02_unrelated_documents(void) {
    MemCorpus mc;
    mem_corpus_init(&mc);
    mem_corpus_add(&mc, "bio_1",
                   "Photosynthetic cyanobacteria convert solar radiation into chemical energy inside "
                   "aquatic ecosystems by splitting water molecules and fixing atmospheric carbon dioxide.");

    StTokenizedDoc q;
    st_tokenize_text(
        "Distributed consensus protocols tolerate Byzantine hardware faults through cryptographic "
        "quorum certificates and deterministic state machine replication across asynchronous networks.",
        "query", false, false, &q);

    StSimilarityResult res;
    ASSERT_TRUE(st_analyze_document(&q, mc.idx, mem_lookup, &mc, NULL, &res) == 0, "ok");
    ASSERT_TRUE(res.overall_similarity_percent == 0.0, "overall == 0");
    ASSERT_TRUE(res.ranked_source_count == 0, "0 sources");
    ASSERT_TRUE(res.all_passage_count == 0, "0 passages");

    st_similarity_result_free(&res);
    st_tokenized_doc_free(&q);
    mem_corpus_free(&mc);
    return 0;
}

/* Test 3: Partial copied paragraph */
static int test_03_partial_copied_paragraph(void) {
    const char *copied =
        "Dynamic programming solves overlapping subproblems by tabulating intermediate optimal "
        "solutions so each subproblem is evaluated exactly once during execution.";
    char ref[512], qry[512];
    snprintf(ref, sizeof(ref), "Graph traversal explores vertices with queues. %s Complexity bounds formalize growth.", copied);
    snprintf(qry, sizeof(qry), "Our empirical investigation studies memory latency across caches. %s Benchmarks ran locally.", copied);

    MemCorpus mc;
    mem_corpus_init(&mc);
    mem_corpus_add(&mc, "alg_ref", ref);

    StTokenizedDoc q;
    st_tokenize_text(qry, "query", false, false, &q);
    StSimilarityResult res;
    ASSERT_TRUE(st_analyze_document(&q, mc.idx, mem_lookup, &mc, NULL, &res) == 0, "ok");
    ASSERT_TRUE(res.exact_similarity_percent > 30.0 && res.exact_similarity_percent < 85.0, "partial match %");
    ASSERT_TRUE(res.ranked_source_count == 1, "1 source");
    ASSERT_TRUE(res.all_passage_count >= 1 && res.all_passages[0].matched_token_count >= 18, "copied span >= 18 words");

    st_similarity_result_free(&res);
    st_tokenized_doc_free(&q);
    mem_corpus_free(&mc);
    return 0;
}

/* Test 4: Multiple passages copied from different papers */
static int test_04_multiple_passages_different_papers(void) {
    const char *p1 = "Polynomial rolling hash functions update sliding window signatures in constant modular arithmetic time.";
    const char *p2 = "Winnowing guarantees that any shared substring exceeding the noise threshold produces an identical fingerprint.";
    char r1[300], r2[300], qry[512];
    snprintf(r1, sizeof(r1), "Intro to hashing methods. %s Closing notes one.", p1);
    snprintf(r2, sizeof(r2), "Document fingerprinting foundations. %s Closing notes two.", p2);
    snprintf(qry, sizeof(qry), "Original opening text here. %s Bridging prose sentence. %s", p1, p2);

    MemCorpus mc;
    mem_corpus_init(&mc);
    mem_corpus_add(&mc, "paper_a", r1);
    mem_corpus_add(&mc, "paper_b", r2);

    StTokenizedDoc q;
    st_tokenize_text(qry, "query", false, false, &q);
    StSimilarityResult res;
    ASSERT_TRUE(st_analyze_document(&q, mc.idx, mem_lookup, &mc, NULL, &res) == 0, "ok");
    ASSERT_TRUE(res.ranked_source_count == 2, "2 distinct sources");
    ASSERT_TRUE(res.unique_exact_matched_tokens ==
                res.ranked_sources[0].exact_matched_tokens + res.ranked_sources[1].exact_matched_tokens,
                "disjoint sum equals global union");

    st_similarity_result_free(&res);
    st_tokenized_doc_free(&q);
    mem_corpus_free(&mc);
    return 0;
}

/* Test 5: Repeated matching passages */
static int test_05_repeated_matching_passages(void) {
    const char *phrase = "Invertible hash tables accelerate candidate document retrieval without brute force pairwise scans.";
    char ref[400], qry[400];
    snprintf(ref, sizeof(ref), "Section one: %s Section two: %s", phrase, phrase);
    snprintf(qry, sizeof(qry), "First: %s Unique middle section. Second: %s", phrase, phrase);

    MemCorpus mc;
    mem_corpus_init(&mc);
    mem_corpus_add(&mc, "ref_rep", ref);

    StTokenizedDoc q;
    st_tokenize_text(qry, "query", false, false, &q);
    StSimilarityResult res;
    ASSERT_TRUE(st_analyze_document(&q, mc.idx, mem_lookup, &mc, NULL, &res) == 0, "ok");
    ASSERT_TRUE(res.overall_similarity_percent > 60.0 && res.overall_similarity_percent <= 100.0, "bounded repeated match");
    ASSERT_TRUE(res.unique_total_matched_tokens <= res.eligible_query_tokens, "no overflow");

    st_similarity_result_free(&res);
    st_tokenized_doc_free(&q);
    mem_corpus_free(&mc);
    return 0;
}

/* Test 6: Overlapping matches & interval merging (zero double-counting) */
static int test_06_overlapping_matches_interval_merging(void) {
    StInterval raw[5] = { {10, 25}, {0, 12}, {20, 30}, {40, 50}, {42, 48} };
    StInterval *merged = NULL;
    size_t mcnt = 0;
    ASSERT_TRUE(st_merge_intervals(raw, 5, &merged, &mcnt) == 0, "merge ok");
    ASSERT_TRUE(mcnt == 2, "2 disjoint intervals");
    ASSERT_TRUE(merged[0].start == 0 && merged[0].end == 30, "[0,30)");
    ASSERT_TRUE(merged[1].start == 40 && merged[1].end == 50, "[40,50)");
    ASSERT_TRUE(st_count_merged_tokens(merged, mcnt) == 40, "40 tokens");
    free(merged);

    MemCorpus mc;
    mem_corpus_init(&mc);
    mem_corpus_add(&mc, "cnn_1",
                   "Convolutional neural networks extract hierarchical spatial features through weight "
                   "sharing and local receptive fields across image channels.");
    mem_corpus_add(&mc, "cnn_2",
                   "through weight sharing and local receptive fields across image channels while reducing "
                   "parameter counts compared to fully connected architectures.");

    StTokenizedDoc q;
    st_tokenize_text(
        "Convolutional neural networks extract hierarchical spatial features through weight sharing "
        "and local receptive fields across image channels while reducing parameter counts compared "
        "to fully connected architectures.",
        "query", false, false, &q);

    StSimilarityResult res;
    ASSERT_TRUE(st_analyze_document(&q, mc.idx, mem_lookup, &mc, NULL, &res) == 0, "ok");
    ASSERT_TRUE(res.overall_similarity_percent == 100.0, "exact 100%, not >100%");
    ASSERT_TRUE(res.ranked_source_count == 2, "2 overlapping sources");
    size_t per_src_sum = res.ranked_sources[0].exact_matched_tokens + res.ranked_sources[1].exact_matched_tokens;
    ASSERT_TRUE(per_src_sum > res.eligible_query_tokens, "per-source sum overlaps while global union does not");

    st_similarity_result_free(&res);
    st_tokenized_doc_free(&q);
    mem_corpus_free(&mc);
    return 0;
}

/* Test 7: One passage appearing in multiple sources + deterministic Merge Sort tie-breaking */
static int test_07_one_passage_multiple_sources_tie_break(void) {
    const char *shared =
        "Stochastic gradient descent updates model parameters iteratively using mini batch estimates "
        "of the empirical loss gradient over training examples.";
    char a[300], b[300], g[300], qry[300];
    snprintf(a, sizeof(a), "Alpha context. %s Alpha end.", shared);
    snprintf(b, sizeof(b), "Beta context. %s Beta end.", shared);
    snprintf(g, sizeof(g), "Gamma context. %s Gamma end.", shared);
    snprintf(qry, sizeof(qry), "Independent framing before match. %s Independent closing.", shared);

    MemCorpus mc;
    mem_corpus_init(&mc);
    /* Insert out of alphabetical order to verify Merge Sort deterministic doc_id tie-breaking */
    mem_corpus_add(&mc, "src_gamma", g);
    mem_corpus_add(&mc, "src_alpha", a);
    mem_corpus_add(&mc, "src_beta", b);

    StTokenizedDoc q;
    st_tokenize_text(qry, "query", false, false, &q);
    StSimilarityResult res;
    ASSERT_TRUE(st_analyze_document(&q, mc.idx, mem_lookup, &mc, NULL, &res) == 0, "ok");
    ASSERT_TRUE(res.ranked_source_count == 3, "3 sources");
    ASSERT_TRUE(strcmp(res.ranked_sources[0].doc_id, "src_alpha") == 0, "rank 1 alpha");
    ASSERT_TRUE(strcmp(res.ranked_sources[1].doc_id, "src_beta") == 0, "rank 2 beta");
    ASSERT_TRUE(strcmp(res.ranked_sources[2].doc_id, "src_gamma") == 0, "rank 3 gamma");
    ASSERT_TRUE(res.unique_exact_matched_tokens == res.ranked_sources[0].exact_matched_tokens, "no 3x inflation");

    st_similarity_result_free(&res);
    st_tokenized_doc_free(&q);
    mem_corpus_free(&mc);
    return 0;
}

/* Test 8: Case, punctuation, UTF-8 ligatures, line-break hyphenation & inline hyphen normalization */
static int test_08_normalization_and_pdf_artifacts(void) {
    const char *ref =
        "Efficient algorithmic workflows unify fingerprinting, verification, and interval merging "
        "for academic similarity evaluation across scientific corpora.";
    const char *noisy =
        "EFFICIENT algo-\nrithmic work\xef\xac\x82ows: unify \xef\xac\x81ngerprinting; verification, "
        "AND interval-merging for (academic) similarity evaluation across scientific corpora!!!";

    MemCorpus mc;
    mem_corpus_init(&mc);
    mem_corpus_add(&mc, "ref_norm", ref);

    StTokenizedDoc q;
    st_tokenize_text(noisy, "query", false, false, &q);
    ASSERT_TRUE(strcmp(q.tokens[1].normalized, "algorithmic") == 0, "line-break hyphen joined");
    ASSERT_TRUE(strcmp(q.tokens[1].original, "algo-\nrithmic") == 0, "original char span preserved");
    ASSERT_TRUE(strcmp(q.tokens[2].normalized, "workflows") == 0, "fl ligature expanded");
    ASSERT_TRUE(strcmp(q.tokens[4].normalized, "fingerprinting") == 0, "fi ligature expanded");

    StSimilarityResult res;
    ASSERT_TRUE(st_analyze_document(&q, mc.idx, mem_lookup, &mc, NULL, &res) == 0, "ok");
    ASSERT_TRUE(res.overall_similarity_percent == 100.0, "normalized 100% exact match");

    st_similarity_result_free(&res);
    st_tokenized_doc_free(&q);
    mem_corpus_free(&mc);
    return 0;
}

/* Test 9 & 10: Small insertions/deletions & lightly modified passages via bounded LCS */
static int test_09_10_insertions_deletions_and_bounded_lcs(void) {
    const char *ref =
        "Recurrent neural networks process sequential observations step by step while maintaining "
        "hidden state vectors that summarize historical context across arbitrary temporal horizons "
        "during language modeling and acoustic speech recognition tasks.";
    /* Substitutions every ~6 words so 5-gram anchors survive while no 8-word exact span survives */
    const char *mod =
        "Recurrent neural networks process sequential inputs step by step while preserving "
        "hidden state vectors that summarize prior context across arbitrary temporal horizons "
        "during language modeling and spoken speech recognition benchmarks.";

    MemCorpus mc;
    mem_corpus_init(&mc);
    mem_corpus_add(&mc, "rnn_ref", ref);

    StTokenizedDoc q;
    st_tokenize_text(mod, "query", false, false, &q);
    StSimilarityResult res;
    ASSERT_TRUE(st_analyze_document(&q, mc.idx, mem_lookup, &mc, NULL, &res) == 0, "ok");
    ASSERT_TRUE(res.additional_approx_similarity_percent > 50.0, "bounded LCS detected modified passage");
    ASSERT_TRUE(res.all_passage_count >= 1, "at least 1 modified passage");

    bool found_mod = false;
    for (size_t i = 0; i < res.all_passage_count; i++) {
        if (res.all_passages[i].match_type == ST_MATCH_MODIFIED) {
            found_mod = true;
            size_t span = res.all_passages[i].query_end_token - res.all_passages[i].query_start_token;
            ASSERT_TRUE(res.all_passages[i].matched_token_count < span, "counts ONLY aligned tokens, not full span");
        }
    }
    ASSERT_TRUE(found_mod, "classified as potential_modified");

    st_similarity_result_free(&res);
    st_tokenized_doc_free(&q);
    mem_corpus_free(&mc);
    return 0;
}

/* Test 11: Hash collision rejection */
static int test_11_hash_collision_rejection(void) {
    StTokenizedDoc q, s;
    st_tokenize_text("alpha beta gamma delta epsilon zeta eta theta iota kappa", "q", false, false, &q);
    st_tokenize_text("one two three four five six seven eight nine ten", "s", false, false, &s);

    StAnchorMatch forged[2] = {
        { "s", 0, 0, UINT64_C(123456789) },
        { "s", 2, 2, UINT64_C(987654321) }
    };
    StSourceMatchOutcome out;
    ASSERT_TRUE(st_match_exact_passages_for_source("s", &q, &s, forged, 2, 5, 8, &out) == 0, "ok");
    ASSERT_TRUE(out.rejected_collisions == 2, "both collisions rejected");
    ASSERT_TRUE(out.verified_anchor_count == 0, "0 verified");
    ASSERT_TRUE(out.passage_count == 0, "0 passages");

    st_source_match_outcome_free(&out);
    st_tokenized_doc_free(&q);
    st_tokenized_doc_free(&s);
    return 0;
}

/* Test 12 & 13: Empty & very short documents */
static int test_12_13_empty_and_short_documents(void) {
    MemCorpus mc;
    mem_corpus_init(&mc);
    mem_corpus_add(&mc, "ref", "Attention is all you need for sequence transduction in neural translation.");

    StTokenizedDoc empty_q;
    st_tokenize_text("   ... !!! \n\t ", "empty", false, false, &empty_q);
    StSimilarityResult r1;
    ASSERT_TRUE(st_analyze_document(&empty_q, mc.idx, mem_lookup, &mc, NULL, &r1) == -2, "empty returns -2");
    st_tokenized_doc_free(&empty_q);

    StTokenizedDoc short_q;
    st_tokenize_text("Attention is all", "short", false, false, &short_q);
    StSimilarityResult r2;
    ASSERT_TRUE(st_analyze_document(&short_q, mc.idx, mem_lookup, &mc, NULL, &r2) == 0, "short ok");
    ASSERT_TRUE(r2.overall_similarity_percent == 0.0 && r2.query_fingerprint_count == 0, "short yields 0%");

    st_similarity_result_free(&r2);
    st_tokenized_doc_free(&short_q);
    mem_corpus_free(&mc);
    return 0;
}

/* Helper: build a minimal valid 3-page PDF 1.4 in memory for Test 14 (no external library required) */
static size_t build_minimal_3page_pdf(char *buf, size_t cap, const char *p1, const char *p2, const char *p3) {
    size_t offsets[10];
    size_t len = 0;
    const char *pages[3] = { p1, p2, p3 };

    len += (size_t)snprintf(buf + len, cap - len, "%%PDF-1.4\n");
    offsets[1] = len;
    len += (size_t)snprintf(buf + len, cap - len, "1 0 obj\n<< /Type /Catalog /Pages 2 0 R >>\nendobj\n");
    offsets[2] = len;
    len += (size_t)snprintf(buf + len, cap - len, "2 0 obj\n<< /Type /Pages /Kids [3 0 R 4 0 R 5 0 R] /Count 3 >>\nendobj\n");

    for (int i = 0; i < 3; i++) {
        int page_obj = 3 + i;
        int cont_obj = 6 + i;
        offsets[page_obj] = len;
        len += (size_t)snprintf(buf + len, cap - len,
            "%d 0 obj\n<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Contents %d 0 R "
            "/Resources << /Font << /F1 9 0 R >> >> >>\nendobj\n",
            page_obj, cont_obj);
    }
    for (int i = 0; i < 3; i++) {
        int cont_obj = 6 + i;
        char stream[512];
        int slen = snprintf(stream, sizeof(stream), "BT /F1 11 Tf 50 720 Td (%s) Tj ET\n", pages[i]);
        offsets[cont_obj] = len;
        len += (size_t)snprintf(buf + len, cap - len,
            "%d 0 obj\n<< /Length %d >>\nstream\n%s\nendstream\nendobj\n",
            cont_obj, slen, stream);
    }
    offsets[9] = len;
    len += (size_t)snprintf(buf + len, cap - len,
        "9 0 obj\n<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>\nendobj\n");

    size_t xref_off = len;
    len += (size_t)snprintf(buf + len, cap - len, "xref\n0 10\n0000000000 65535 f \n");
    for (int i = 1; i <= 9; i++) {
        len += (size_t)snprintf(buf + len, cap - len, "%010zu 00000 n \n", offsets[i]);
    }
    len += (size_t)snprintf(buf + len, cap - len,
        "trailer\n<< /Size 10 /Root 1 0 R >>\nstartxref\n%zu\n%%%%EOF\n", xref_off);
    return len;
}

/* Test 14, 15, 16: Multi-page PDF parsing, SQLite insert/delete, and persistence recovery across restart */
static int test_14_15_16_pdf_pages_sqlite_and_restart_recovery(void) {
    char db_path[512], papers_dir[540];
    ASSERT_TRUE(make_temp_db_paths("std", db_path, sizeof(db_path), papers_dir, sizeof(papers_dir)) == 0, "temp db created");

    char pdf_buf[8192];
    const char *p1 = "Page one introduces foundational graph algorithms and breadth first traversal.";
    const char *p2 = "Page two presents polynomial rolling hash fingerprinting with Winnowing selection for fast retrieval.";
    const char *p3 = "Page three summarizes experimental throughput measurements and concludes the manuscript.";
    size_t pdf_len = build_minimal_3page_pdf(pdf_buf, sizeof(pdf_buf), p1, p2, p3);

    char err[256] = {0};
    StParsedDoc parsed_ref;
    ASSERT_TRUE(st_parse_uploaded_bytes("multipage.pdf", (const unsigned char *)pdf_buf, pdf_len, &parsed_ref, err, sizeof(err)) == 0, err);
    ASSERT_TRUE(parsed_ref.page_count == 3, "3 PDF pages extracted via pdftotext");

    /* Lifecycle #1: open SQLite repo, add PDF paper, close repo */
    StRepository *repo1 = st_repo_open(db_path, papers_dir, 5, 4, err, sizeof(err));
    ASSERT_TRUE(repo1 != NULL, err);
    char paper_id[64] = {0};
    ASSERT_TRUE(st_repo_add_paper(repo1, &parsed_ref, "Multipage PDF Ref", "Alice, Bob", 1, 2024,
                                  "10.1000/test.2024", "https://arxiv.org/abs/1706.03762", "CC BY 4.0",
                                  "uploaded_reference", "multipage.pdf", NULL, NULL,
                                  paper_id, sizeof(paper_id), err, sizeof(err)) == 0, err);
    st_parsed_doc_free(&parsed_ref);
    st_repo_close(repo1);

    /* Lifecycle #2 (simulated restart): reopen brand new repository from same SQLite DB */
    StRepository *repo2 = st_repo_open(db_path, papers_dir, 5, 4, err, sizeof(err));
    ASSERT_TRUE(repo2 != NULL, "reopened after restart");
    ASSERT_TRUE(st_index_document_count(st_repo_get_index(repo2)) == 1, "1 paper recovered");
    ASSERT_TRUE(st_index_unique_fingerprint_count(st_repo_get_index(repo2)) > 0, "fingerprints recovered");

    /* Analyze query matching page 2 */
    StTokenizedDoc q;
    st_tokenize_text(p2, "sub_q", false, false, &q);
    StSimilarityResult res;
    ASSERT_TRUE(st_analyze_document(&q, st_repo_get_index(repo2), st_repo_doc_lookup_cb, repo2, NULL, &res) == 0, "post-restart match ok");
    ASSERT_TRUE(res.overall_similarity_percent == 100.0, "100% match after restart");
    ASSERT_TRUE(res.all_passage_count == 1 && res.all_passages[0].source_page_start == 2, "matched source page == 2");
    ASSERT_TRUE(strncmp(q.full_text + res.all_passages[0].query_char_start,
                        res.all_passages[0].query_excerpt,
                        res.all_passages[0].query_char_end - res.all_passages[0].query_char_start) == 0,
                "char offsets match excerpt");
    st_similarity_result_free(&res);

    /* Test 15: Delete paper and confirm index entries are purged */
    ASSERT_TRUE(st_repo_remove_paper(repo2, paper_id) == true, "paper removed");
    ASSERT_TRUE(st_index_document_count(st_repo_get_index(repo2)) == 0, "index empty after delete");
    StSimilarityResult res2;
    ASSERT_TRUE(st_analyze_document(&q, st_repo_get_index(repo2), st_repo_doc_lookup_cb, repo2, NULL, &res2) == 0, "ok");
    ASSERT_TRUE(res2.overall_similarity_percent == 0.0, "0% after delete");

    st_similarity_result_free(&res2);
    st_tokenized_doc_free(&q);
    st_repo_close(repo2);
    st_unlink_file(db_path);
    return 0;
}

/* Test 17: Monotonic deque Winnowing matches naive O(n*w) reference on all edge cases */
static int test_17_monotonic_deque_winnowing_correctness(void) {
    const uint64_t ties[] = { 5, 2, 2, 7, 2, 2, 2, 1, 1, 9, 3, 3 };
    const uint64_t all_eq[] = { 7, 7, 7, 7, 7, 7, 7, 7, 7, 7 };
    uint64_t rand_seq[120];
    uint64_t rng = 42;
    for (size_t i = 0; i < 120; i++) {
        rng = rng * UINT64_C(6364136223846793005) + 1;
        rand_seq[i] = (rng >> 33) % 9;
    }

    const uint64_t *seqs[3] = { ties, all_eq, rand_seq };
    const size_t lens[3] = { 12, 10, 120 };
    const size_t ws[3] = { 2, 4, 7 };

    for (size_t wi = 0; wi < 3; wi++) {
        size_t w = ws[wi];
        for (size_t si = 0; si < 3; si++) {
            size_t n = lens[si];
            StKGramHash *kg = (StKGramHash *)malloc(n * sizeof(StKGramHash));
            for (size_t i = 0; i < n; i++) {
                kg[i].position = i;
                kg[i].hash_value = seqs[si][i];
            }

            StFingerprint *fast = NULL;
            size_t fast_cnt = 0;
            ASSERT_TRUE(st_winnow(kg, n, w, &fast, &fast_cnt) == 0, "winnow ok");

            /* Naive O(n*w) reference with rightmost-minimum tie-breaking */
            StFingerprint *naive = (StFingerprint *)malloc(n * sizeof(StFingerprint));
            size_t naive_cnt = 0;
            bool has_last = false;
            size_t last_pos = 0;
            for (size_t start = 0; start + w <= n; start++) {
                size_t best = start;
                for (size_t j = start + 1; j < start + w; j++) {
                    if (kg[j].hash_value <= kg[best].hash_value) best = j;
                }
                if (!has_last || kg[best].position != last_pos) {
                    naive[naive_cnt].hash_value = kg[best].hash_value;
                    naive[naive_cnt].position = kg[best].position;
                    naive_cnt++;
                    last_pos = kg[best].position;
                    has_last = true;
                }
            }

            ASSERT_TRUE(fast_cnt == naive_cnt, "fingerprint count matches naive");
            for (size_t i = 0; i < fast_cnt; i++) {
                ASSERT_TRUE(fast[i].hash_value == naive[i].hash_value && fast[i].position == naive[i].position,
                            "fingerprint (hash, pos) matches naive rightmost minimum");
            }
            free(kg);
            free(fast);
            free(naive);
        }
    }
    return 0;
}

/* Test 18: Rolling hash exact equivalence to full O(k) recomputation */
static int test_18_rolling_hash_equals_direct_recomputation(void) {
    StTokenizedDoc doc;
    st_tokenize_text(
        "Schleimer Wilkerson and Aiken introduced the Winnowing local document fingerprinting "
        "algorithm to guarantee detection of all copied substrings exceeding a configurable noise "
        "threshold while keeping index sizes compact across massive scientific collections.",
        "hash_doc", false, false, &doc);

    const size_t ks[3] = { 3, 5, 8 };
    for (size_t ki = 0; ki < 3; ki++) {
        size_t k = ks[ki];
        StKGramHash *rolling = NULL;
        size_t rcnt = 0;
        ASSERT_TRUE(st_compute_rolling_hashes(doc.tokens, doc.token_count, k, true, &rolling, &rcnt) == 0, "rolling ok");
        ASSERT_TRUE(rcnt == doc.token_count - k + 1, "expected kgram count");
        for (size_t i = 0; i < rcnt; i++) {
            uint64_t direct = st_compute_kgram_hash_direct(doc.tokens, rolling[i].position, k);
            ASSERT_TRUE(rolling[i].hash_value == direct, "rolling hash equals direct recomputation");
        }
        free(rolling);
    }
    st_tokenized_doc_free(&doc);
    return 0;
}

/* Test 19: Pure-C DOCX extraction, SSRF protection, filename sanitization, exclusions, Merge Sort stability */
typedef struct { char tag; int key; } PairItem;
static int cmp_pair(const void *a, const void *b, void *ctx) {
    (void)ctx;
    int ka = ((const PairItem *)a)->key;
    int kb = ((const PairItem *)b)->key;
    return (ka < kb) ? -1 : (ka > kb ? 1 : 0);
}

static int test_19_docx_ssrf_security_exclusions_and_mergesort(void) {
    /* 1. Build a real minimal DOCX ZIP archive in memory via miniz and parse it */
    const char *xml =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
        "<w:document xmlns:w=\"http://schemas.openxmlformats.org/wordprocessingml/2006/main\">"
        "<w:body><w:p><w:r><w:t>Spectral graph theory relates eigenvalues of the Laplacian matrix to graph cuts.</w:t></w:r></w:p></w:body>"
        "</w:document>";
    mz_zip_archive zip;
    memset(&zip, 0, sizeof(zip));
    ASSERT_TRUE(mz_zip_writer_init_heap(&zip, 0, 0), "zip init");
    ASSERT_TRUE(mz_zip_writer_add_mem(&zip, "word/document.xml", xml, strlen(xml), MZ_DEFAULT_COMPRESSION), "add xml");
    void *docx_buf = NULL;
    size_t docx_len = 0;
    ASSERT_TRUE(mz_zip_writer_finalize_heap_archive(&zip, &docx_buf, &docx_len), "finalize docx");
    mz_zip_writer_end(&zip);

    char err[256] = {0};
    StParsedDoc pdoc;
    ASSERT_TRUE(st_parse_uploaded_bytes("spectral.docx", (const unsigned char *)docx_buf, docx_len, &pdoc, err, sizeof(err)) == 0, err);
    ASSERT_TRUE(strcmp(pdoc.file_format, "docx") == 0, "detected docx");
    ASSERT_TRUE(strstr(pdoc.page_texts[0], "Spectral graph theory") != NULL, "extracted docx text");
    st_parsed_doc_free(&pdoc);
    mz_free(docx_buf);

    /* 2. Reject unsupported extension & malformed PDF */
    ASSERT_TRUE(st_parse_uploaded_bytes("bad.exe", (const unsigned char *)"MZ\x90", 3, &pdoc, err, sizeof(err)) != 0, "reject .exe");
    ASSERT_TRUE(st_parse_uploaded_bytes("bad.pdf", (const unsigned char *)"not a pdf", 9, &pdoc, err, sizeof(err)) != 0, "reject bad pdf");

    /* 3. Filename traversal sanitization */
    char safe[128];
    st_sanitize_filename("../../etc/passwd.pdf", safe, sizeof(safe));
    ASSERT_TRUE(strcmp(safe, "passwd.pdf") == 0, "path traversal stripped");

    /* 4. SSRF protection on arXiv importer */
    char aid[64];
    ASSERT_TRUE(st_validate_arxiv_input("1706.03762", aid, sizeof(aid), err, sizeof(err)) == 0 && strcmp(aid, "1706.03762") == 0, "valid bare id");
    ASSERT_TRUE(st_validate_arxiv_input("https://arxiv.org/abs/1706.03762", aid, sizeof(aid), err, sizeof(err)) == 0, "valid arxiv abs");
    ASSERT_TRUE(st_validate_arxiv_input("http://127.0.0.1:8080/api/health", aid, sizeof(aid), err, sizeof(err)) != 0, "block loopback");
    ASSERT_TRUE(st_validate_arxiv_input("http://localhost/etc/passwd", aid, sizeof(aid), err, sizeof(err)) != 0, "block localhost");
    ASSERT_TRUE(st_validate_arxiv_input("https://example.com/evil.pdf", aid, sizeof(aid), err, sizeof(err)) != 0, "block arbitrary host");
    ASSERT_TRUE(st_validate_arxiv_input("file:///etc/passwd", aid, sizeof(aid), err, sizeof(err)) != 0, "block file://");

    /* 5. Optional bibliography & quote exclusions */
    const char *shared_q = "Attention mechanisms align source and target representations dynamically across long sequences.";
    const char *shared_b = "Vaswani Ashish Shazeer Noam Attention Is All You Need NeurIPS 2017.";
    char ref_txt[512], qry_txt[512];
    snprintf(ref_txt, sizeof(ref_txt), "Main theory: %s\n\nReferences\n%s", shared_q, shared_b);
    snprintf(qry_txt, sizeof(qry_txt),
             "Our review examines sequence models and quotes: \"%s\" Original empirical analysis follows.\n\nReferences\n%s",
             shared_q, shared_b);

    MemCorpus mc;
    mem_corpus_init(&mc);
    mem_corpus_add(&mc, "ref_ex", ref_txt);
    StTokenizedDoc q_def, q_exc;
    st_tokenize_text(qry_txt, "qd", false, false, &q_def);
    st_tokenize_text(qry_txt, "qe", true, true, &q_exc);

    StSimilarityResult r_def, r_exc;
    StAnalysisConfig cfg_exc = st_default_config();
    cfg_exc.exclude_bibliography = true;
    cfg_exc.exclude_quotes = true;
    st_analyze_document(&q_def, mc.idx, mem_lookup, &mc, NULL, &r_def);
    st_analyze_document(&q_exc, mc.idx, mem_lookup, &mc, &cfg_exc, &r_exc);
    ASSERT_TRUE(r_def.overall_similarity_percent > 30.0, "default matches quote+bib");
    ASSERT_TRUE(q_exc.excluded_quote_count > 0 && q_exc.excluded_bib_count > 0, "exclusions counted");
    ASSERT_TRUE(r_exc.overall_similarity_percent == 0.0, "exclusions suppress quote+bib match");
    st_similarity_result_free(&r_def);
    st_similarity_result_free(&r_exc);
    st_tokenized_doc_free(&q_def);
    st_tokenized_doc_free(&q_exc);
    mem_corpus_free(&mc);

    /* 6. Explicit Merge Sort stability */
    PairItem arr[5] = { {'b', 2}, {'a', 1}, {'c', 2}, {'d', 1}, {'e', 3} };
    ASSERT_TRUE(st_merge_sort(arr, 5, sizeof(PairItem), cmp_pair, NULL) == 0, "merge sort ok");
    ASSERT_TRUE(arr[0].tag == 'a' && arr[1].tag == 'd' && arr[2].tag == 'b' && arr[3].tag == 'c' && arr[4].tag == 'e',
                "merge sort preserves stability");

    /* 7. Explicit LCS DP & traceback */
    const char *la[8] = {"the", "quick", "brown", "fox", "jumps", "over", "lazy", "dog"};
    const char *lb[9] = {"the", "fast", "brown", "fox", "leaps", "over", "very", "lazy", "dog"};
    StLCSResult lcs;
    ASSERT_TRUE(st_compute_token_lcs(la, 8, lb, 9, &lcs) == 0, "lcs ok");
    ASSERT_TRUE(lcs.length == 6, "lcs length == 6");
    st_lcs_result_free(&lcs);

    return 0;
}

/* Test 20: Analytics calculation accuracy — empty, 0%, 100%, distribution = 100%, hydration */
static int test_20_analytics_accuracy_and_distribution(void) {
    char db_path[512], papers_dir[540];
    ASSERT_TRUE(make_temp_db_paths("sm1", db_path, sizeof(db_path), papers_dir, sizeof(papers_dir)) == 0, "temp db");

    char err[256] = {0};
    StRepository *repo = st_repo_open(db_path, papers_dir, 5, 4, err, sizeof(err));
    ASSERT_TRUE(repo != NULL, err);

    const char *ref_text =
        "Polynomial rolling hash algorithms compute sliding window signatures over normalized "
        "academic text tokens in constant amortized time per step. Winnowing selects the rightmost "
        "minimum fingerprint across each window using a monotonic deque.";
    StParsedDoc p_ref;
    ASSERT_TRUE(st_parse_plain_text(ref_text, strlen(ref_text), &p_ref, err, sizeof(err)) == 0, "parse ref");
    char pid[64] = {0};
    ASSERT_TRUE(st_repo_add_paper(repo, &p_ref, "Rolling Hash Foundations", "A. Researcher", 1, 2024,
                                  "10.1000/rh.2024", NULL, NULL, "uploaded_reference", "ref.txt", NULL, NULL,
                                  pid, sizeof(pid), err, sizeof(err)) == 0, "add ref");
    st_parsed_doc_free(&p_ref);

    /* Case A: 100% similarity */
    StTokenizedDoc q100;
    st_tokenize_text(ref_text, "q100", false, false, &q100);
    StSimilarityResult r100;
    ASSERT_TRUE(st_analyze_document(&q100, st_repo_get_index(repo), st_repo_doc_lookup_cb, repo, NULL, &r100) == 0, "analyze 100%");
    cJSON *rep100 = st_create_and_save_report(repo, "Exact Copy Test", "txt", &q100, &r100);
    ASSERT_TRUE(rep100 != NULL, "rep100 created");
    const cJSON *a100 = cJSON_GetObjectItemCaseSensitive(rep100, "analytics");
    const cJSON *d100 = cJSON_GetObjectItemCaseSensitive(a100, "similarity_distribution");
    const cJSON *doc100 = cJSON_GetObjectItemCaseSensitive(a100, "document_analytics");
    ASSERT_TRUE(fabs(cJSON_GetObjectItemCaseSensitive(d100, "exact_percent")->valuedouble - 100.0) < 0.01, "100% exact");
    ASSERT_TRUE(fabs(cJSON_GetObjectItemCaseSensitive(d100, "modified_percent")->valuedouble - 0.0) < 0.01, "0% mod");
    ASSERT_TRUE(fabs(cJSON_GetObjectItemCaseSensitive(d100, "unmatched_percent")->valuedouble - 0.0) < 0.01, "0% unmatched");
    ASSERT_TRUE(fabs(cJSON_GetObjectItemCaseSensitive(d100, "total_percent")->valuedouble - 100.0) < 0.01, "sum == 100%");
    ASSERT_TRUE(cJSON_GetObjectItemCaseSensitive(doc100, "sentence_count")->valueint == 2, "2 sentences");
    ASSERT_TRUE(cJSON_GetObjectItemCaseSensitive(doc100, "paragraph_count")->valueint == 1, "1 paragraph");
    ASSERT_TRUE(cJSON_GetObjectItemCaseSensitive(doc100, "unique_word_count")->valueint > 20, "unique words counted");
    ASSERT_TRUE(cJSON_GetObjectItemCaseSensitive(doc100, "longest_verified_passage")->type == cJSON_Object, "longest passage present");

    /* Verify legacy hydration produces matching analytics when analytics field is stripped */
    cJSON *legacy = cJSON_Duplicate(rep100, true);
    cJSON_DeleteItemFromObjectCaseSensitive(legacy, "analytics");
    cJSON *hydrated = st_build_analytics_from_saved_report(legacy);
    ASSERT_TRUE(hydrated != NULL, "legacy hydration ok");
    const cJSON *hd = cJSON_GetObjectItemCaseSensitive(hydrated, "similarity_distribution");
    ASSERT_TRUE(fabs(cJSON_GetObjectItemCaseSensitive(hd, "exact_percent")->valuedouble - 100.0) < 0.01, "hydrated exact == 100%");
    cJSON_Delete(hydrated);
    cJSON_Delete(legacy);
    cJSON_Delete(rep100);
    st_similarity_result_free(&r100);
    st_tokenized_doc_free(&q100);

    /* Case B: 0% similarity */
    const char *zero_text = "Marine microbiology investigates deep ocean hydrothermal ecosystems and benthic mineral cycling.";
    StTokenizedDoc q0;
    st_tokenize_text(zero_text, "q0", false, false, &q0);
    StSimilarityResult r0;
    ASSERT_TRUE(st_analyze_document(&q0, st_repo_get_index(repo), st_repo_doc_lookup_cb, repo, NULL, &r0) == 0, "analyze 0%");
    cJSON *rep0 = st_create_and_save_report(repo, "Zero Sim Test", "txt", &q0, &r0);
    const cJSON *d0 = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(rep0, "analytics"), "similarity_distribution");
    ASSERT_TRUE(fabs(cJSON_GetObjectItemCaseSensitive(d0, "exact_percent")->valuedouble) < 0.01, "0% exact");
    ASSERT_TRUE(fabs(cJSON_GetObjectItemCaseSensitive(d0, "unmatched_percent")->valuedouble - 100.0) < 0.01, "100% unmatched");
    ASSERT_TRUE(strstr(cJSON_GetObjectItemCaseSensitive(d0, "unmatched_note")->valuestring, "does not prove originality") != NULL,
                "unmatched does not claim originality");
    cJSON_Delete(rep0);
    st_similarity_result_free(&r0);
    st_tokenized_doc_free(&q0);

    /* Case C: Empty document analytics safety */
    StTokenizedDoc qempty;
    st_tokenize_text("   \n\t  ", "empty", false, false, &qempty);
    StSimilarityResult rempty;
    memset(&rempty, 0, sizeof(rempty));
    cJSON *aempty = st_build_report_analytics_json(&qempty, &rempty, NULL, NULL);
    ASSERT_TRUE(aempty != NULL, "empty analytics object returned safely");
    const cJSON *de = cJSON_GetObjectItemCaseSensitive(aempty, "similarity_distribution");
    ASSERT_TRUE(cJSON_GetObjectItemCaseSensitive(de, "eligible_tokens")->valueint == 0, "0 eligible tokens");
    ASSERT_TRUE(cJSON_GetObjectItemCaseSensitive(de, "total_percent")->valuedouble == 0.0, "0 total percent on empty");
    cJSON_Delete(aempty);
    st_tokenized_doc_free(&qempty);

    st_repo_close(repo);
    st_unlink_file(db_path);
    return 0;
}

/* Test 21: Overlapping sources non-additive accounting + exact paragraph boundary percentages */
static int test_21_overlapping_sources_and_paragraph_boundaries(void) {
    char db_path[512], papers_dir[540];
    ASSERT_TRUE(make_temp_db_paths("sov", db_path, sizeof(db_path), papers_dir, sizeof(papers_dir)) == 0, "temp db");

    char err[256] = {0};
    StRepository *repo = st_repo_open(db_path, papers_dir, 5, 4, err, sizeof(err));
    ASSERT_TRUE(repo != NULL, err);

    const char *shared_para =
        "Convolutional neural networks learn hierarchical spatial feature representations from raw image pixels "
        "through stacked local receptive fields and pooling operations across multiple layers.";

    char s1_txt[512], s2_txt[512];
    snprintf(s1_txt, sizeof(s1_txt), "Primary vision survey. %s Alpha conclusion notes.", shared_para);
    snprintf(s2_txt, sizeof(s2_txt), "Secondary benchmark review. %s Beta commentary follows.", shared_para);

    StParsedDoc p1, p2;
    st_parse_plain_text(s1_txt, strlen(s1_txt), &p1, err, sizeof(err));
    st_parse_plain_text(s2_txt, strlen(s2_txt), &p2, err, sizeof(err));
    char id1[64], id2[64];
    ASSERT_TRUE(st_repo_add_paper(repo, &p1, "Vision Paper Alpha", "Author A", 1, 2021, NULL, NULL, NULL,
                                  "uploaded_reference", "a.txt", NULL, NULL, id1, sizeof(id1), err, sizeof(err)) == 0, "add p1");
    ASSERT_TRUE(st_repo_add_paper(repo, &p2, "Vision Paper Beta", "Author B", 1, 2022, NULL, NULL, NULL,
                                  "uploaded_reference", "b.txt", NULL, NULL, id2, sizeof(id2), err, sizeof(err)) == 0, "add p2");
    st_parsed_doc_free(&p1);
    st_parsed_doc_free(&p2);

    char sub_txt[1024];
    snprintf(sub_txt, sizeof(sub_txt),
             "Introduction about renewable grid storage and solid state lithium electrolyte kinetics.\n\n"
             "%s\n\n"
             "Concluding remarks regarding agricultural hydrology and seasonal watershed dynamics.",
             shared_para);

    StTokenizedDoc q;
    st_tokenize_text(sub_txt, "q_ov", false, false, &q);
    StSimilarityResult res;
    ASSERT_TRUE(st_analyze_document(&q, st_repo_get_index(repo), st_repo_doc_lookup_cb, repo, NULL, &res) == 0, "analyze ov");
    cJSON *rep = st_create_and_save_report(repo, "Overlap & Paragraph Test", "txt", &q, &res);
    const cJSON *ana = cJSON_GetObjectItemCaseSensitive(rep, "analytics");
    const cJSON *sc = cJSON_GetObjectItemCaseSensitive(ana, "source_contributions");
    ASSERT_TRUE(cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(sc, "has_overlap")), "overlap flag true");
    ASSERT_TRUE(cJSON_GetObjectItemCaseSensitive(sc, "overlapping_words")->valueint >= 20, "overlapping words counted");
    double sum_src = cJSON_GetObjectItemCaseSensitive(sc, "sum_of_source_percentages")->valuedouble;
    double dedup = cJSON_GetObjectItemCaseSensitive(sc, "overall_deduplicated_percent")->valuedouble;
    ASSERT_TRUE(sum_src > dedup + 10.0, "sum of source percentages exceeds deduplicated overall");

    const cJSON *paras = cJSON_GetObjectItemCaseSensitive(ana, "paragraphs");
    ASSERT_TRUE(cJSON_GetArraySize(paras) == 3, "exactly 3 paragraphs detected");
    double p1_pct = cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(paras, 0), "similarity_percent")->valuedouble;
    double p2_pct = cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(paras, 1), "similarity_percent")->valuedouble;
    double p3_pct = cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(paras, 2), "similarity_percent")->valuedouble;
    ASSERT_TRUE(p1_pct == 0.0, "paragraph 1 == 0%");
    ASSERT_TRUE(p2_pct == 100.0, "paragraph 2 == 100%");
    ASSERT_TRUE(p3_pct == 0.0, "paragraph 3 == 0%");

    cJSON_Delete(rep);
    st_similarity_result_free(&res);
    st_tokenized_doc_free(&q);
    st_repo_close(repo);
    st_unlink_file(db_path);
    return 0;
}

/* Test 22: Keyword frequency counting (C hash table + Merge Sort) and distinctive query generation */
static int test_22_keyword_frequency_and_query_generation(void) {
    const char *txt =
        "Transformer attention architecture enables parallel sequence modeling. "
        "Attention mechanisms compute scaled dot product attention across transformer layers. "
        "In this manuscript, transformer self-attention and quantization accelerate inference latency "
        "while preserving perplexity across long multilingual benchmarks and retrieval augmented pipelines.";
    StTokenizedDoc doc;
    st_tokenize_text(txt, "kw_doc", false, false, &doc);

    StWordFreqEntry *kws = NULL;
    size_t kw_cnt = 0, unique_kw = 0;
    ASSERT_TRUE(st_count_word_frequencies(doc.tokens, doc.token_count, true, 3, 10, &kws, &kw_cnt, &unique_kw) == 0, "freq ok");
    ASSERT_TRUE(kw_cnt >= 5, "extracted top keywords");
    /* "attention" appears 4 times (including self-attention -> self, attention), "transformer" appears 3 times */
    ASSERT_TRUE(strcmp(kws[0].word, "attention") == 0 && kws[0].count == 4, "top keyword is attention (count 4)");
    ASSERT_TRUE(strcmp(kws[1].word, "transformer") == 0 && kws[1].count == 3, "second keyword is transformer (count 3)");
    for (size_t i = 0; i < kw_cnt; i++) {
        ASSERT_TRUE(!st_is_stop_word(kws[i].word), "stop words excluded");
    }
    st_word_freq_free(kws, kw_cnt);

    char **queries = NULL;
    size_t qcnt = 0;
    ASSERT_TRUE(st_generate_search_queries(&doc, 4, &queries, &qcnt) == 0, "query gen ok");
    ASSERT_TRUE(qcnt >= 2 && qcnt <= 4, "bounded 2..4 queries generated");
    for (size_t i = 0; i < qcnt; i++) {
        ASSERT_TRUE(strlen(queries[i]) > 10 && strlen(queries[i]) < 120, "each query is short and bounded (never full doc)");
    }
    st_free_search_queries(queries, qcnt);
    st_tokenized_doc_free(&doc);
    return 0;
}

/* Test 23: API response parsing across OpenAlex, Crossref, arXiv, Semantic Scholar, and Unpaywall */
static int test_23_api_response_parsing_all_providers(void) {
    /* 1. OpenAlex with abstract_inverted_index & best_oa_location */
    const char *oa_json =
        "{\"meta\":{\"count\":42},\"results\":[{"
        "\"id\":\"https://openalex.org/W4221142207\","
        "\"display_name\":\"FlashAttention: Fast and Memory-Efficient Exact Attention with IO-Awareness\","
        "\"doi\":\"https://doi.org/10.48550/arXiv.2205.14135\","
        "\"publication_year\":2022,"
        "\"relevance_score\":95.5,"
        "\"authorships\":[{\"author\":{\"display_name\":\"Tri Dao\"}},{\"author\":{\"display_name\":\"Daniel Y. Fu\"}}],"
        "\"open_access\":{\"is_oa\":true,\"oa_status\":\"green\",\"oa_url\":\"https://arxiv.org/pdf/2205.14135.pdf\"},"
        "\"best_oa_location\":{\"pdf_url\":\"https://arxiv.org/pdf/2205.14135.pdf\",\"license\":\"cc-by\"},"
        "\"primary_location\":{\"source\":{\"display_name\":\"NeurIPS\"},\"landing_page_url\":\"https://arxiv.org/abs/2205.14135\"},"
        "\"abstract_inverted_index\":{\"Transformers\":[0],\"are\":[1],\"slow\":[2],\"on\":[3],\"long\":[4],\"sequences.\":[5]}"
        "}]}";
    StDiscoveredPaper *oa_list = NULL;
    size_t oa_cnt = 0, oa_est = 0;
    ASSERT_TRUE(st_parse_openalex_works_json(oa_json, &oa_list, &oa_cnt, &oa_est) == 0 && oa_cnt == 1, "openalex parsed");
    ASSERT_TRUE(oa_est == 42, "openalex count");
    ASSERT_TRUE(strcmp(oa_list[0].openalex_id, "W4221142207") == 0, "openalex id extracted");
    ASSERT_TRUE(strcmp(oa_list[0].doi, "10.48550/arxiv.2205.14135") == 0, "doi normalized");
    ASSERT_TRUE(oa_list[0].arxiv_id && strcmp(oa_list[0].arxiv_id, "2205.14135") == 0, "arxiv id inferred");
    ASSERT_TRUE(oa_list[0].abstract_text && strcmp(oa_list[0].abstract_text, "Transformers are slow on long sequences.") == 0,
                "inverted index abstract reconstructed in order");
    ASSERT_TRUE(oa_list[0].full_text_available && oa_list[0].open_access, "oa full text detected");
    st_discovered_paper_free(&oa_list[0]);
    free(oa_list);

    /* 2. Crossref with JATS abstract */
    const char *cr_json =
        "{\"status\":\"ok\",\"message\":{\"total-results\":1,\"items\":[{"
        "\"DOI\":\"10.1145/3580305\",\"title\":[\"IO-Aware Exact Attention\"],"
        "\"author\":[{\"given\":\"Tri\",\"family\":\"Dao\"}],"
        "\"issued\":{\"date-parts\":[[2023]]},"
        "\"container-title\":[\"Journal of Systems\"],"
        "\"abstract\":\"<jats:p>Exact <b>attention</b> with tiling.</jats:p>\","
        "\"URL\":\"https://doi.org/10.1145/3580305\"}]}}";
    StDiscoveredPaper *cr_list = NULL;
    size_t cr_cnt = 0, cr_est = 0;
    ASSERT_TRUE(st_parse_crossref_works_json(cr_json, &cr_list, &cr_cnt, &cr_est) == 0 && cr_cnt == 1, "crossref parsed");
    ASSERT_TRUE(cr_list[0].year == 2023 && strcmp(cr_list[0].doi, "10.1145/3580305") == 0, "crossref metadata");
    ASSERT_TRUE(cr_list[0].abstract_text && strcmp(cr_list[0].abstract_text, "Exact attention with tiling.") == 0, "jats stripped");
    ASSERT_TRUE(strcmp(cr_list[0].indexing_status, "metadata_only") == 0, "non-OA crossref is metadata_only");
    st_discovered_paper_free(&cr_list[0]);
    free(cr_list);

    /* 3. arXiv Atom XML */
    const char *ax_xml =
        "<feed><opensearch:totalResults>5</opensearch:totalResults><entry>"
        "<id>http://arxiv.org/abs/2205.14135v2</id>"
        "<published>2022-05-27T17:59:00Z</published>"
        "<title>FlashAttention: Fast and Memory-Efficient Exact Attention</title>"
        "<summary>We propose FlashAttention.</summary>"
        "<author><name>Tri Dao</name></author>"
        "</entry></feed>";
    StDiscoveredPaper *ax_list = NULL;
    size_t ax_cnt = 0, ax_est = 0;
    ASSERT_TRUE(st_parse_arxiv_atom_xml(ax_xml, &ax_list, &ax_cnt, &ax_est) == 0 && ax_cnt == 1, "arxiv parsed");
    ASSERT_TRUE(ax_list[0].arxiv_id && strcmp(ax_list[0].arxiv_id, "2205.14135v2") == 0, "arxiv id");
    ASSERT_TRUE(ax_list[0].pdf_url && strstr(ax_list[0].pdf_url, "https://arxiv.org/pdf/2205.14135v2.pdf") != NULL, "arxiv pdf url");
    st_discovered_paper_free(&ax_list[0]);
    free(ax_list);

    /* 4. Semantic Scholar JSON */
    const char *s2_json =
        "{\"total\":1,\"data\":[{\"paperId\":\"abc123\",\"title\":\"Sparse Attention\",\"year\":2021,"
        "\"venue\":\"ICML\",\"authors\":[{\"name\":\"Jane Doe\"}],"
        "\"externalIds\":{\"DOI\":\"10.1000/s2.1\",\"ArXiv\":\"2101.12345\"},"
        "\"openAccessPdf\":{\"url\":\"https://arxiv.org/pdf/2101.12345.pdf\",\"status\":\"GREEN\"}}]}";
    StDiscoveredPaper *s2_list = NULL;
    size_t s2_cnt = 0, s2_est = 0;
    ASSERT_TRUE(st_parse_semantic_scholar_json(s2_json, &s2_list, &s2_cnt, &s2_est) == 0 && s2_cnt == 1, "s2 parsed");
    ASSERT_TRUE(s2_list[0].open_access && s2_list[0].pdf_url != NULL, "s2 oa pdf");
    st_discovered_paper_free(&s2_list[0]);
    free(s2_list);

    /* 5. Unpaywall JSON */
    const char *up_json =
        "{\"is_oa\":true,\"oa_status\":\"gold\",\"best_oa_location\":{"
        "\"url_for_pdf\":\"https://example.org/paper.pdf\",\"license\":\"cc-by\"}}";
    char up_pdf[256], up_lic[64], up_st[32];
    ASSERT_TRUE(st_parse_unpaywall_json(up_json, up_pdf, sizeof(up_pdf), up_lic, sizeof(up_lic), up_st, sizeof(up_st)) == 0,
                "unpaywall parsed");
    ASSERT_TRUE(strcmp(up_pdf, "https://example.org/paper.pdf") == 0 && strcmp(up_lic, "cc-by") == 0, "unpaywall fields");
    return 0;
}

/* Test 24: DOI/ID/title+year candidate deduplication + duplicate local paper import idempotency */
static int test_24_deduplication_and_duplicate_imports(void) {
    /* Candidate deduplication across 3 providers representing the SAME paper */
    StDiscoveredPaper cands[3];
    memset(cands, 0, sizeof(cands));

    cands[0].title = st_strdup("FlashAttention: Fast and Memory-Efficient Exact Attention");
    cands[0].doi = st_strdup("10.48550/arxiv.2205.14135");
    cands[0].provider = st_strdup("crossref");
    cands[0].has_year = 1; cands[0].year = 2022;
    cands[0].indexing_status = st_strdup("metadata_only");

    /* Same DOI (different case) from OpenAlex with OA PDF */
    cands[1].title = st_strdup("FlashAttention: Fast and Memory-Efficient Exact Attention");
    cands[1].doi = st_strdup("https://doi.org/10.48550/arXiv.2205.14135");
    cands[1].openalex_id = st_strdup("W4221142207");
    cands[1].pdf_url = st_strdup("https://arxiv.org/pdf/2205.14135.pdf");
    cands[1].open_access = true;
    cands[1].full_text_available = true;
    cands[1].provider = st_strdup("openalex");
    cands[1].has_year = 1; cands[1].year = 2022;
    cands[1].indexing_status = st_strdup("full_text_available");

    /* Same title+year from arXiv without DOI */
    cands[2].title = st_strdup("FlashAttention: Fast and Memory-Efficient Exact Attention!");
    cands[2].arxiv_id = st_strdup("2205.14135v2");
    cands[2].abstract_text = st_strdup("IO-aware exact attention algorithm.");
    cands[2].provider = st_strdup("arxiv");
    cands[2].has_year = 1; cands[2].year = 2022;
    cands[2].indexing_status = st_strdup("full_text_available");

    size_t uniq = st_deduplicate_candidates(cands, 3);
    ASSERT_TRUE(uniq == 1, "3 duplicates across providers merged into 1");
    ASSERT_TRUE(cands[0].openalex_id && cands[0].arxiv_id && cands[0].pdf_url && cands[0].abstract_text,
                "metadata merged cleanly across providers");
    st_discovered_paper_free(&cands[0]);

    /* Local repository duplicate import deduplication (DOI + content checksum) */
    char db_path[512], papers_dir[540];
    ASSERT_TRUE(make_temp_db_paths("sdp", db_path, sizeof(db_path), papers_dir, sizeof(papers_dir)) == 0, "temp db");

    char err[256] = {0};
    StRepository *repo = st_repo_open(db_path, papers_dir, 5, 4, err, sizeof(err));
    ASSERT_TRUE(repo != NULL, err);

    const char *body = "Gradient checkpointing reduces peak activation memory during neural network backpropagation.";
    StParsedDoc p1, p2;
    st_parse_plain_text(body, strlen(body), &p1, err, sizeof(err));
    st_parse_plain_text(body, strlen(body), &p2, err, sizeof(err));

    StPaperAddParams ap;
    memset(&ap, 0, sizeof(ap));
    ap.title = "Checkpointing Paper";
    ap.doi = "https://doi.org/10.1234/CHK.2024";
    ap.provider = "openalex";
    ap.open_access = true;
    ap.indexing_status = "indexed";

    bool was_dup1 = false, was_dup2 = false;
    char id1[64] = {0}, id2[64] = {0};
    ASSERT_TRUE(st_repo_add_paper_v2(repo, &p1, &ap, &was_dup1, id1, sizeof(id1), err, sizeof(err)) == 0, "first add ok");
    ASSERT_TRUE(!was_dup1, "first add not duplicate");

    /* Re-import same content with different DOI (caught by SHA-256 content_checksum!) */
    ap.doi = NULL;
    ASSERT_TRUE(st_repo_add_paper_v2(repo, &p2, &ap, &was_dup2, id2, sizeof(id2), err, sizeof(err)) == 0, "second add deduplicated");
    ASSERT_TRUE(was_dup2 && strcmp(id1, id2) == 0, "duplicate import returns existing id without duplicating");

    StRepoStats st;
    st_repo_get_stats(repo, &st);
    ASSERT_TRUE(st.total_papers == 1, "still exactly 1 paper in repo");

    st_parsed_doc_free(&p1);
    st_parsed_doc_free(&p2);
    st_repo_close(repo);
    st_unlink_file(db_path);
    return 0;
}

/* Test 25: SSRF URL validation, MIME/magic-byte paywall rejection, unavailable full text */
static int test_25_security_ssrf_mime_and_unavailable_fulltext(void) {
    char err[256] = {0};
    /* SSRF & injection blocks (no DNS needed for syntax/IP blocks) */
    ASSERT_TRUE(st_validate_external_url("https://api.openalex.org/works?search=test", false, err, sizeof(err)) == 0, "valid https");
    ASSERT_TRUE(st_validate_external_url("http://api.openalex.org/works", false, err, sizeof(err)) != 0, "reject http");
    ASSERT_TRUE(st_validate_external_url("file:///etc/passwd", false, err, sizeof(err)) != 0, "reject file");
    ASSERT_TRUE(st_validate_external_url("https://localhost/admin", false, err, sizeof(err)) != 0, "reject localhost");
    ASSERT_TRUE(st_validate_external_url("https://127.0.0.1/secret", false, err, sizeof(err)) != 0, "reject loopback v4");
    ASSERT_TRUE(st_validate_external_url("https://169.254.169.254/latest/meta-data", false, err, sizeof(err)) != 0, "reject metadata IP");
    ASSERT_TRUE(st_validate_external_url("https://10.0.0.5/internal", false, err, sizeof(err)) != 0, "reject RFC1918 10/8");
    ASSERT_TRUE(st_validate_external_url("https://192.168.1.1/router", false, err, sizeof(err)) != 0, "reject RFC1918 192.168");
    ASSERT_TRUE(st_validate_external_url("https://[::1]/secret", false, err, sizeof(err)) != 0, "reject IPv6 ::1");
    ASSERT_TRUE(st_validate_external_url("https://user:pass@arxiv.org/pdf/1706.03762.pdf", false, err, sizeof(err)) != 0, "reject userinfo");
    ASSERT_TRUE(st_validate_external_url("https://arxiv.org:8443/pdf/1706.03762.pdf", false, err, sizeof(err)) != 0, "reject non-443 port");
    ASSERT_TRUE(st_validate_external_url("https://arxiv.org/pdf/1706.03762.pdf; rm -rf /", false, err, sizeof(err)) != 0, "reject spaces/injection");

    /* MIME & magic-byte validation (reject HTML paywalls, accept %PDF-) */
    const unsigned char pdf_hdr[] = "%PDF-1.7\n1 0 obj << >> endobj";
    const unsigned char html_paywall[] = "<!DOCTYPE html><html><body>Please sign in to access this article.</body></html>";
    ASSERT_TRUE(strcmp(st_detect_valid_fulltext_format(pdf_hdr, sizeof(pdf_hdr) - 1, "application/pdf"), "pdf") == 0, "accept valid PDF");
    ASSERT_TRUE(st_detect_valid_fulltext_format(html_paywall, sizeof(html_paywall) - 1, "text/html") == NULL, "reject HTML paywall");
    ASSERT_TRUE(st_detect_valid_fulltext_format(html_paywall, sizeof(html_paywall) - 1, "application/pdf") == NULL, "reject mislabeled HTML");

    /* Unavailable full text returns full_text_unavailable and does NOT index abstract */
    char db_path[512], papers_dir[540];
    ASSERT_TRUE(make_temp_db_paths("sun", db_path, sizeof(db_path), papers_dir, sizeof(papers_dir)) == 0, "temp db");
    StRepository *repo = st_repo_open(db_path, papers_dir, 5, 4, err, sizeof(err));
    ASSERT_TRUE(repo != NULL, err);

    StDiscoveredPaper closed;
    memset(&closed, 0, sizeof(closed));
    closed.title = st_strdup("Closed Paywalled Monograph");
    closed.abstract_text = st_strdup("Long abstract that must NEVER be indexed as full-text plagiarism evidence.");
    closed.open_access = false;
    closed.full_text_available = false;

    StRetrieveOutcome ro;
    ASSERT_TRUE(st_retrieve_and_index_paper(repo, &closed, 5, NULL, &ro) != 0, "closed paper fails retrieval");
    ASSERT_TRUE(ro.full_text_unavailable && strcmp(ro.indexing_status, "full_text_unavailable") == 0, "status == full_text_unavailable");
    StRepoStats st;
    st_repo_get_stats(repo, &st);
    ASSERT_TRUE(st.total_papers == 0, "abstract NOT indexed into local repo");

    st_discovered_paper_free(&closed);
    st_repo_close(repo);
    st_unlink_file(db_path);
    return 0;
}

/* Test 26: V1 -> V2 SQLite migration preservation + History Analytics (empty, single, multi) */
static int test_26_database_v1_to_v2_migration_and_history_analytics(void) {
    char db_path[512], papers_dir[540];
    ASSERT_TRUE(make_temp_db_paths("smg", db_path, sizeof(db_path), papers_dir, sizeof(papers_dir)) == 0, "temp db");

    /* Create an authentic V1 schema DB manually (NO V2 columns!) */
    sqlite3 *raw = NULL;
    ASSERT_TRUE(sqlite3_open(db_path, &raw) == SQLITE_OK, "open raw v1 db");
    const char *v1_sql =
        "CREATE TABLE papers ("
        "  id TEXT PRIMARY KEY, title TEXT NOT NULL, authors_json TEXT NOT NULL, year INTEGER,"
        "  doi TEXT, source_url TEXT, license TEXT, source_type TEXT NOT NULL DEFAULT 'uploaded_reference',"
        "  file_format TEXT NOT NULL, original_filename TEXT, stored_file_path TEXT,"
        "  page_count INTEGER NOT NULL DEFAULT 1, token_count INTEGER NOT NULL DEFAULT 0,"
        "  fingerprint_count INTEGER NOT NULL DEFAULT 0, full_text TEXT NOT NULL,"
        "  page_spans_json TEXT NOT NULL, indexed INTEGER NOT NULL DEFAULT 1, created_at TEXT NOT NULL);"
        "CREATE TABLE fingerprints (fingerprint_hash INTEGER NOT NULL, doc_id TEXT NOT NULL, token_position INTEGER NOT NULL);"
        "CREATE TABLE reports (id TEXT PRIMARY KEY, submission_title TEXT NOT NULL, submission_format TEXT NOT NULL,"
        "  overall_similarity REAL NOT NULL, exact_similarity REAL NOT NULL, additional_approx_similarity REAL NOT NULL,"
        "  source_count INTEGER NOT NULL, created_at TEXT NOT NULL, report_json TEXT NOT NULL);"
        "INSERT INTO papers VALUES ('paper_v1', 'Legacy arXiv Paper', '[\"A. Author\"]', 2019, NULL,"
        "  'https://arxiv.org/abs/1901.00001', 'arXiv', 'arxiv_open_access', 'pdf', 'a.pdf', NULL, 1, 12, 0,"
        "  'Distributed consensus protocols ensure fault tolerant replication across asynchronous cluster nodes.',"
        "  '[[1,0,94]]', 1, '2025-01-01T00:00:00Z');";
    ASSERT_TRUE(sqlite3_exec(raw, v1_sql, NULL, NULL, NULL) == SQLITE_OK, "seed v1 db");
    sqlite3_close(raw);

    /* Open with V2 engine — must auto-migrate safely and preserve paper_v1 */
    char err[256] = {0};
    StRepository *repo = st_repo_open(db_path, papers_dir, 5, 4, err, sizeof(err));
    ASSERT_TRUE(repo != NULL, err);
    const StPaperRecord *rec = st_repo_find_paper(repo, "paper_v1");
    ASSERT_TRUE(rec != NULL, "legacy paper preserved");
    ASSERT_TRUE(rec->arxiv_id && strcmp(rec->arxiv_id, "1901.00001") == 0, "arxiv_id backfilled");
    ASSERT_TRUE(rec->content_checksum && strlen(rec->content_checksum) == 64, "SHA-256 checksum backfilled");
    ASSERT_TRUE(rec->open_access && rec->provider && strcmp(rec->provider, "arxiv") == 0, "provider backfilled");

    /* Persistent search_cache round-trip */
    ASSERT_TRUE(st_repo_cache_put(repo, "k1", "openalex", "{\"ok\":true}", 600) == 0, "cache put");
    char *cached = st_repo_cache_get(repo, "k1");
    ASSERT_TRUE(cached && strcmp(cached, "{\"ok\":true}") == 0, "cache get hit");
    free(cached);

    /* History analytics: 0 reports (empty history) */
    cJSON *ha0 = st_repo_get_history_analytics_json(repo);
    ASSERT_TRUE(cJSON_GetObjectItemCaseSensitive(ha0, "total_reports")->valueint == 0, "empty history total=0");
    ASSERT_TRUE(cJSON_IsNull(cJSON_GetObjectItemCaseSensitive(ha0, "highest_similarity")), "empty history hi=null");
    cJSON_Delete(ha0);

    /* History analytics: 1 report (single report) */
    st_repo_save_report(repo, "rep_1", "Doc One", "txt", 25.0, 20.0, 5.0, 1, "2026-01-01T10:00:00Z",
                        "{\"ranked_sources\":[{\"doc_id\":\"paper_v1\",\"title\":\"Legacy arXiv Paper\",\"total_matched_tokens\":20,\"total_similarity_percent\":25.0}]}");
    cJSON *ha1 = st_repo_get_history_analytics_json(repo);
    ASSERT_TRUE(cJSON_GetObjectItemCaseSensitive(ha1, "total_reports")->valueint == 1, "single report total=1");
    ASSERT_TRUE(fabs(cJSON_GetObjectItemCaseSensitive(ha1, "average_similarity_percent")->valuedouble - 25.0) < 0.01, "single avg=25%");
    cJSON_Delete(ha1);

    /* History analytics: 2 reports + frequently matched source aggregation */
    st_repo_save_report(repo, "rep_2", "Doc Two", "pdf", 75.0, 75.0, 0.0, 1, "2026-01-02T10:00:00Z",
                        "{\"ranked_sources\":[{\"doc_id\":\"paper_v1\",\"title\":\"Legacy arXiv Paper\",\"total_matched_tokens\":60,\"total_similarity_percent\":75.0}]}");
    cJSON *ha2 = st_repo_get_history_analytics_json(repo);
    ASSERT_TRUE(cJSON_GetObjectItemCaseSensitive(ha2, "total_reports")->valueint == 2, "multi total=2");
    ASSERT_TRUE(fabs(cJSON_GetObjectItemCaseSensitive(ha2, "average_similarity_percent")->valuedouble - 50.0) < 0.01, "multi avg=50%");
    const cJSON *fms = cJSON_GetObjectItemCaseSensitive(ha2, "frequently_matched_sources");
    ASSERT_TRUE(cJSON_GetArraySize(fms) == 1, "1 frequently matched source");
    ASSERT_TRUE(cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(fms, 0), "matched_report_count")->valueint == 2, "matched in 2 reports");
    cJSON_Delete(ha2);

    st_repo_close(repo);
    st_unlink_file(db_path);
    return 0;
}

/* Test 27: Consent enforcement, cooperative cancellation, and local-only baseline regression */
static int test_27_online_consent_cancellation_and_offline_regression(void) {
    char db_path[512], papers_dir[540];
    ASSERT_TRUE(make_temp_db_paths("son", db_path, sizeof(db_path), papers_dir, sizeof(papers_dir)) == 0, "temp db");

    char err[256] = {0};
    StRepository *repo = st_repo_open(db_path, papers_dir, 5, 4, err, sizeof(err));
    ASSERT_TRUE(repo != NULL, err);

    const char *sample = "Scaled dot product attention computes weighted averages of value vectors across sequence positions.";
    StParsedDoc p;
    st_parse_plain_text(sample, strlen(sample), &p, err, sizeof(err));

    /* 1. Reject online analysis without explicit user consent */
    StOnlineAnalysisOptions opts;
    memset(&opts, 0, sizeof(opts));
    opts.consent_external_search = false;
    cJSON *no_consent = st_run_online_analysis_sync(repo, &p, "No Consent", NULL, &opts, NULL, err, sizeof(err));
    ASSERT_TRUE(no_consent == NULL && strstr(err, "consent") != NULL, "online analysis requires explicit consent");

    /* 2. Cooperative cancellation aborts immediately without network calls */
    opts.consent_external_search = true;
    volatile int cancel_flag = 1;
    cJSON *cancelled = st_run_online_analysis_sync(repo, &p, "Cancelled", NULL, &opts, &cancel_flag, err, sizeof(err));
    ASSERT_TRUE(cancelled == NULL, "pre-cancelled online job aborts cleanly");

    st_parsed_doc_free(&p);
    st_repo_close(repo);
    st_unlink_file(db_path);

    /* 3. Offline local baseline regression check against real local DB if present */
    if (access("data/scholartrace.db", R_OK) == 0 && access("data/fixtures/synthetic_demo_submission.txt", R_OK) == 0) {
        StRepository *live_repo = st_repo_open("data/scholartrace.db", "data/papers", 5, 4, err, sizeof(err));
        ASSERT_TRUE(live_repo != NULL, "open live repo");
        StParsedDoc demo_p;
        ASSERT_TRUE(st_parse_file("data/fixtures/synthetic_demo_submission.txt", &demo_p, err, sizeof(err)) == 0, "parse demo");
        StTokenizedDoc demo_q;
        ASSERT_TRUE(st_tokenize_parsed_doc(&demo_p, "demo_reg", false, false, &demo_q) == 0, "tokenize demo");
        StSimilarityResult reg;
        ASSERT_TRUE(st_analyze_document(&demo_q, st_repo_get_index(live_repo), st_repo_doc_lookup_cb, live_repo, NULL, &reg) == 0, "analyze demo");
        StRepoStats lstats;
        st_repo_get_stats(live_repo, &lstats);
        if (lstats.total_papers == 15) {
            ASSERT_TRUE(fabs(reg.overall_similarity_percent - 37.41) < 0.05, "baseline regression overall == 37.41%");
            ASSERT_TRUE(fabs(reg.exact_similarity_percent - 30.07) < 0.05, "baseline regression exact == 30.07%");
            ASSERT_TRUE(fabs(reg.additional_approx_similarity_percent - 7.34) < 0.05, "baseline regression LCS == 7.34%");
        } else {
            /* With expanded local corpus, matched coverage of baseline demo submission must be preserved (>= baseline) */
            ASSERT_TRUE(reg.overall_similarity_percent >= 37.35, "expanded corpus preserves >= 37.41% overall similarity");
            ASSERT_TRUE(reg.exact_similarity_percent >= 30.00, "expanded corpus preserves >= 30.07% exact similarity");
        }
        st_similarity_result_free(&reg);
        st_tokenized_doc_free(&demo_q);
        st_parsed_doc_free(&demo_p);
        st_repo_close(live_repo);
    }
    return 0;
}

/* Test 28: CORE API v3, Europe PMC REST JSON, and pure-C JATS XML full-text extraction */
static int test_28_core_and_europe_pmc_parsers_and_jats_xml(void) {
    /* 1. CORE v3 JSON parser */
    const char *core_json =
        "{\"totalHits\": 4200, \"results\": [{"
        "  \"id\": 12345678,"
        "  \"title\": \"Scalable Inverted Index Architectures for Academic Corpora\","
        "  \"authors\": [{\"name\": \"Ada Lovelace\"}, {\"name\": \"Alan Turing\"}],"
        "  \"yearPublished\": 2023,"
        "  \"doi\": \"10.5555/core.2023.001\","
        "  \"abstract\": \"We evaluate rolling hash winnowing across multidisciplinary open-access papers.\","
        "  \"downloadUrl\": \"https://core.ac.uk/download/pdf/12345678.pdf\","
        "  \"journals\": [{\"title\": \"Journal of Information Retrieval\"}],"
        "  \"fullText\": \"\""
        "}]}";
    StDiscoveredPaper *core_items = NULL;
    size_t core_count = 0, core_est = 0;
    ASSERT_TRUE(st_parse_core_works_json(core_json, &core_items, &core_count, &core_est) == 0, "parse CORE v3 JSON");
    ASSERT_TRUE(core_count == 1 && core_est == 4200, "CORE count and totalHits");
    ASSERT_TRUE(core_items[0].core_id && strcmp(core_items[0].core_id, "12345678") == 0, "CORE id");
    ASSERT_TRUE(core_items[0].doi && strcmp(core_items[0].doi, "10.5555/core.2023.001") == 0, "CORE DOI");
    ASSERT_TRUE(core_items[0].pdf_url && strstr(core_items[0].pdf_url, "12345678.pdf") != NULL, "CORE downloadUrl");
    ASSERT_TRUE(core_items[0].open_access && core_items[0].full_text_available, "CORE OA full-text flag");
    st_discovered_paper_free(&core_items[0]);
    free(core_items);

    /* 2. Europe PMC REST JSON parser */
    const char *epmc_json =
        "{\"hitCount\": 950, \"resultList\": {\"result\": [{"
        "  \"title\": \"CRISPR-Cas9 Genome Engineering in Mammalian Cells\","
        "  \"authorString\": \"Jennifer Doudna, Emmanuelle Charpentier\","
        "  \"pubYear\": \"2021\","
        "  \"doi\": \"10.1038/s41586-021-00001-x\","
        "  \"pmcid\": \"PMC8123456\","
        "  \"journalTitle\": \"Nature\","
        "  \"isOpenAccess\": \"Y\","
        "  \"inPMC\": \"Y\","
        "  \"abstractText\": \"Targeted double-strand cleavage enables precision editing.\""
        "}]}}";
    StDiscoveredPaper *epmc_items = NULL;
    size_t epmc_count = 0, epmc_est = 0;
    ASSERT_TRUE(st_parse_europe_pmc_json(epmc_json, &epmc_items, &epmc_count, &epmc_est) == 0, "parse Europe PMC JSON");
    ASSERT_TRUE(epmc_count == 1 && epmc_est == 950, "Europe PMC count and hitCount");
    ASSERT_TRUE(epmc_items[0].pmcid && strcmp(epmc_items[0].pmcid, "PMC8123456") == 0, "Europe PMC PMCID");
    ASSERT_TRUE(epmc_items[0].fulltext_xml_url && strstr(epmc_items[0].fulltext_xml_url, "PMC8123456/fullTextXML") != NULL,
                "Europe PMC JATS XML URL constructed");
    ASSERT_TRUE(epmc_items[0].open_access && epmc_items[0].full_text_available, "Europe PMC OA flag");
    st_discovered_paper_free(&epmc_items[0]);
    free(epmc_items);

    /* 3. JATS XML full-text extraction & metadata-only rejection */
    const char *jats_xml =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
        "<article><front><article-meta><article-title>Sample Biomedical Study</article-title></article-meta></front>"
        "<body><sec><title>Introduction</title>"
        "<p>Mitochondrial DNA &amp; oxidative phosphorylation regulate cellular bioenergetics in eukaryotic tissues.</p>"
        "<p>Quantitative proteomics demonstrates reproducible metabolic shifts across experimental cohorts.</p>"
        "</sec></body>"
        "<back><ref-list><ref>Reference Entry Should Be Excluded From Body</ref></ref-list></back>"
        "</article>";
    ASSERT_TRUE(strcmp(st_detect_valid_fulltext_format((const unsigned char *)jats_xml, strlen(jats_xml), "application/xml"), "xml") == 0,
                "detect valid JATS XML");

    size_t out_len = 0;
    char *extracted = st_extract_jats_xml_text(jats_xml, strlen(jats_xml), &out_len);
    ASSERT_TRUE(extracted != NULL && out_len > 20, "extract JATS XML body");
    ASSERT_TRUE(strstr(extracted, "Mitochondrial DNA & oxidative phosphorylation") != NULL, "decoded XML entity & body text");
    ASSERT_TRUE(strstr(extracted, "Reference Entry Should Be Excluded") == NULL, "skipped ref-list outside body");
    free(extracted);

    const char *meta_only_xml = "<?xml version=\"1.0\"?><article><front><article-title>Abstract Only</article-title></front></article>";
    ASSERT_TRUE(st_extract_jats_xml_text(meta_only_xml, strlen(meta_only_xml), NULL) == NULL, "reject metadata-only XML without body");

    return 0;
}

typedef struct {
    StRepository *repo;
    int errors;
} StConcurrentCtx;

static void *concurrent_analyzer_thread(void *arg) {
    StConcurrentCtx *ctx = (StConcurrentCtx *)arg;
    const char *qtext =
        "Synthetic discipline test corpus document number 3 evaluating rolling hash winnowing fingerprints "
        "and interval merging stability under concurrent SQLite writes and bounded LRU cache eviction.";
    StTokenizedDoc qdoc;
    if (st_tokenize_text(qtext, "conc_q", false, false, &qdoc) != 0) {
        ctx->errors++;
        return NULL;
    }
    for (int i = 0; i < 12; i++) {
        st_repo_lock(ctx->repo);
        StSimilarityResult res;
        int rc = st_analyze_document(&qdoc, st_repo_get_index(ctx->repo), st_repo_doc_lookup_cb, ctx->repo, NULL, &res);
        st_repo_unlock(ctx->repo);
        if (rc != 0 || res.overall_similarity_percent < 80.0) {
            ctx->errors++;
        }
        st_similarity_result_free(&res);
    }
    st_tokenized_doc_free(&qdoc);
    return NULL;
}

/* Test 29: Bounded LRU tokenized cache, V2.1 bulk checkpoints, crash recovery, and thread safety */
static int test_29_lru_bounded_cache_checkpoints_and_thread_safety(void) {
    char db_path[512], papers_dir[540];
    ASSERT_TRUE(make_temp_db_paths("sv2", db_path, sizeof(db_path), papers_dir, sizeof(papers_dir)) == 0, "temp db");

    st_test_setenv("SCHOLARTRACE_DOC_LRU_CAP", "8");

    char err[256] = {0};
    StRepository *repo = st_repo_open(db_path, papers_dir, 5, 4, err, sizeof(err));
    ASSERT_TRUE(repo != NULL, err);

    /* Insert 24 distinct papers (3x LRU cap of 8) */
    for (int i = 0; i < 24; i++) {
        char body[512];
        snprintf(body, sizeof(body),
                 "Synthetic discipline test corpus document number %d evaluating rolling hash winnowing fingerprints "
                 "and interval merging stability under concurrent SQLite writes and bounded LRU cache eviction. "
                 "Distinctive marker token alpha_%d beta_%d gamma_%d delta_%d epsilon_%d.",
                 i, i * 3 + 1, i * 3 + 2, i * 5 + 3, i * 7 + 4, i * 11 + 5);
        StParsedDoc pd;
        ASSERT_TRUE(st_parse_plain_text(body, strlen(body), &pd, err, sizeof(err)) == 0, "parse synthetic doc");
        StPaperAddParams ap;
        memset(&ap, 0, sizeof(ap));
        char title[96];
        snprintf(title, sizeof(title), "Synthetic Scale Paper %d", i);
        ap.title = title;
        ap.provider = (i % 2 == 0) ? "core" : "europe_pmc";
        ap.subject = (i % 2 == 0) ? "computer_science" : "biology";
        ap.open_access = true;
        ap.indexing_status = "indexed";
        char pid[64] = {0};
        bool dup = false;
        ASSERT_TRUE(st_repo_add_paper_v2(repo, &pd, &ap, &dup, pid, sizeof(pid), err, sizeof(err)) == 0, "add paper v2");
        st_parsed_doc_free(&pd);
    }

    /* Check LRU cache remained bounded <= 8 */
    StStorageStats ss;
    ASSERT_TRUE(st_repo_get_storage_stats(repo, &ss) == 0, "storage stats");
    ASSERT_TRUE(ss.lru_cap == 8, "lru_cap == 8");
    ASSERT_TRUE(ss.lru_cached_docs <= 8, "lru_cached_docs <= 8 after 24 inserts");

    /* Verify paginated & subject-filtered reference listing */
    cJSON *pg = st_repo_list_papers_paginated_json(repo, NULL, "biology", 5, 0);
    ASSERT_TRUE(cJSON_GetObjectItemCaseSensitive(pg, "total")->valueint == 12, "12 biology papers");
    ASSERT_TRUE(cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(pg, "papers")) == 5, "page limit=5");
    cJSON_Delete(pg);

    /* Query paper #0 (evicted from LRU long ago!) — must lazily reload from SQLite and match ~100% */
    const char *q0 =
        "Synthetic discipline test corpus document number 0 evaluating rolling hash winnowing fingerprints "
        "and interval merging stability under concurrent SQLite writes and bounded LRU cache eviction.";
    StTokenizedDoc qdoc;
    ASSERT_TRUE(st_tokenize_text(q0, "q0", false, false, &qdoc) == 0, "tokenize q0");
    StSimilarityResult r0;
    ASSERT_TRUE(st_analyze_document(&qdoc, st_repo_get_index(repo), st_repo_doc_lookup_cb, repo, NULL, &r0) == 0, "analyze evicted doc");
    ASSERT_TRUE(r0.overall_similarity_percent > 90.0, "evicted doc lazily reloaded and matched >90%");
    st_similarity_result_free(&r0);
    st_tokenized_doc_free(&qdoc);

    st_repo_get_storage_stats(repo, &ss);
    ASSERT_TRUE(ss.lru_cached_docs <= 8, "lru_cached_docs still <= 8 after lazy reload");

    /* Thread safety: run concurrent analyzer while main thread inserts 6 more papers */
    StConcurrentCtx cctx = { repo, 0 };
    st_thread_t tid;
    ASSERT_TRUE(st_thread_create(&tid, concurrent_analyzer_thread, &cctx) == 0, "spawn analyzer thread");
    for (int i = 24; i < 30; i++) {
        char body[384];
        snprintf(body, sizeof(body),
                 "Concurrent background bulk import paper number %d verifying lock granularity between SQLite commits "
                 "and read-only inverted index queries during live similarity analysis token_%d.", i, i * 13);
        StParsedDoc pd;
        st_parse_plain_text(body, strlen(body), &pd, err, sizeof(err));
        StPaperAddParams ap;
        memset(&ap, 0, sizeof(ap));
        char title[96];
        snprintf(title, sizeof(title), "Concurrent Paper %d", i);
        ap.title = title;
        ap.provider = "arxiv";
        ap.subject = "physics";
        ap.open_access = true;
        ap.indexing_status = "indexed";
        char pid[64] = {0};
        bool dup = false;
        ASSERT_TRUE(st_repo_add_paper_v2(repo, &pd, &ap, &dup, pid, sizeof(pid), err, sizeof(err)) == 0, "concurrent insert ok");
        st_parsed_doc_free(&pd);
    }
    st_thread_join(tid);
    ASSERT_TRUE(cctx.errors == 0, "zero errors during concurrent analysis + indexing");

    /* Bulk checkpoint + seen ledger + crash recovery ("running" -> "interrupted" on reopen) */
    ASSERT_TRUE(!st_repo_bulk_seen_exists(repo, "hash_abc123"), "seen key absent initially");
    ASSERT_TRUE(st_repo_bulk_seen_mark(repo, "hash_abc123", "arxiv", "indexed") == 0, "mark seen key");
    ASSERT_TRUE(st_repo_bulk_seen_exists(repo, "hash_abc123"), "seen key persisted");

    ASSERT_TRUE(st_repo_bulk_job_save(
        repo, "bulk_crash_test", "running", 1000,
        "[\"computer_science\",\"physics\"]", "[\"arxiv\",\"openalex\"]",
        250, 120, 115, 10, 5, "{\"computer_science:arxiv\":{\"q\":2,\"p\":3,\"e\":false}}",
        "2026-12-01T10:00:00Z", "2026-12-01T10:05:00Z", 300000, NULL
    ) == 0, "save running bulk job");

    st_repo_close(repo);

    /* Re-open DB: stale 'running' job MUST automatically recover to 'interrupted' */
    repo = st_repo_open(db_path, papers_dir, 5, 4, err, sizeof(err));
    ASSERT_TRUE(repo != NULL, "reopen v21 repo");
    cJSON *job = st_repo_bulk_job_load_json(repo, "bulk_crash_test");
    ASSERT_TRUE(job != NULL, "loaded recovered job");
    ASSERT_TRUE(strcmp(cJSON_GetObjectItemCaseSensitive(job, "status")->valuestring, "interrupted") == 0,
                "stale running job auto-recovered to interrupted");
    ASSERT_TRUE(cJSON_GetObjectItemCaseSensitive(job, "indexed_count")->valueint == 115, "indexed_count preserved");
    cJSON_Delete(job);

    /* Verify meta JSON exposes all 10 disciplines and 5 preset targets */
    cJSON *meta = st_bulk_import_meta_json(repo);
    ASSERT_TRUE(cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(meta, "subjects")) == 10, "10 academic disciplines");
    ASSERT_TRUE(cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(meta, "preset_targets")) == 5, "5 target presets");
    cJSON_Delete(meta);

    st_repo_close(repo);
    st_test_setenv("SCHOLARTRACE_DOC_LRU_CAP", NULL);
    st_unlink_file(db_path);
    return 0;
}

/* Test 30: False-positive prevention regression suite (stop words, academic boilerplate, scattered LCS, highlights/analytics agreement) */
static int test_30_false_positive_stopword_and_coherence_regressions(void) {
    /* 1. Case-insensitive stop-word recognition & meaningful-word classification */
    ASSERT_TRUE(st_is_stop_word("the") && st_is_stop_word("The") && st_is_stop_word("THE"), "case-insensitive 'the'");
    ASSERT_TRUE(st_is_stop_word("a") && st_is_stop_word("A") && st_is_stop_word("An") && st_is_stop_word("AN"), "case-insensitive a/an");
    ASSERT_TRUE(st_is_stop_word("Is") && st_is_stop_word("ARE") && st_is_stop_word("Where"), "case-insensitive is/are/where");
    ASSERT_TRUE(st_is_stop_word("AND") && st_is_stop_word("Of") && st_is_stop_word("IN") && st_is_stop_word("To"), "case-insensitive and/of/in/to");
    ASSERT_TRUE(!st_is_stop_word("Transformer") && !st_is_stop_word("gradient"), "content words are not stop words");
    ASSERT_TRUE(!st_is_meaningful_word("The") && !st_is_meaningful_word("0.25") && !st_is_meaningful_word("2024") && !st_is_meaningful_word("x"),
                "stop words, numbers, and single chars are not meaningful");
    ASSERT_TRUE(st_is_meaningful_word("Transformer") && st_is_meaningful_word("algorithmic"), "real terms are meaningful");

    /* 2. Documents sharing ONLY stop words -> 0% verified similarity */
    {
        MemCorpus mc;
        mem_corpus_init(&mc);
        mem_corpus_add(
            &mc,
            "sw_ref",
            "The a an is are where and of in to that for with this it on from as by be or "
            "the a an is are where and of in to which are not only in the of and to a."
        );
        StTokenizedDoc q;
        st_tokenize_text(
            "The a an is are where and of in to that for with this it on from as by be or "
            "the a an is are where and of in to which are not only in the of and to a.",
            "sw_query", false, false, &q
        );
        StSimilarityResult res;
        ASSERT_TRUE(st_analyze_document(&q, mc.idx, mem_lookup, &mc, NULL, &res) == 0, "stopword analysis ok");
        ASSERT_TRUE(res.overall_similarity_percent == 0.0, "stop-word-only docs produce 0% similarity");
        ASSERT_TRUE(res.all_passage_count == 0, "stop-word-only docs produce 0 passages");
        ASSERT_TRUE(res.ranked_source_count == 0, "stop-word-only docs produce 0 ranked sources");
        st_similarity_result_free(&res);
        st_tokenized_doc_free(&q);
        mem_corpus_free(&mc);
    }

    /* 3. Unrelated documents with common academic boilerplate & numeric tables -> 0% similarity */
    {
        MemCorpus mc;
        mem_corpus_init(&mc);
        mem_corpus_add(
            &mc,
            "acad_ref",
            "In this paper we show that the gradient of the loss with respect to the input "
            "is evaluated across 0.00 0.25 0.50 0.75 1.00 where n is the number of samples in the table "
            "and figure for oceanic salinity transport and coral reef calcification kinetics."
        );
        StTokenizedDoc q;
        st_tokenize_text(
            "In this paper we show that the gradient of the loss with respect to the "
            "parameters is reported at 0.00 0.25 0.50 0.75 1.00 where n is the number of samples in the table "
            "and figure for aerospace turbine blade metallurgy and supersonic nozzle acoustics.",
            "acad_q", false, false, &q
        );
        StSimilarityResult res;
        ASSERT_TRUE(st_analyze_document(&q, mc.idx, mem_lookup, &mc, NULL, &res) == 0, "acad analysis ok");
        ASSERT_TRUE(res.overall_similarity_percent == 0.0, "unrelated docs with academic boilerplate produce 0%");
        ASSERT_TRUE(res.all_passage_count == 0, "no insignificant boilerplate highlights");
        st_similarity_result_free(&res);
        st_tokenized_doc_free(&q);
        mem_corpus_free(&mc);
    }

    /* 4. Scattered common words across unrelated sentences must NOT be accepted by LCS */
    {
        MemCorpus mc;
        mem_corpus_init(&mc);
        mem_corpus_add(
            &mc,
            "scat_ref",
            "The volcanic basalt is formed in a deep magma chamber where the pressure and heat of the crust are high. "
            "In this paper we introduce a new parameterization of the tectonic plates to study seismic waves. "
            "Where an ocean trench is near a ridge, the flow of sediment in the basin is slow and steady."
        );
        StTokenizedDoc q;
        st_tokenize_text(
            "The monetary policy is adjusted in a central bank committee where the inflation and growth of the economy are weak. "
            "In this paper we introduce a new parameterization of the fiscal budget to forecast bond yields. "
            "Where an equity market is near a peak, the flow of capital in the sector is slow and volatile.",
            "scat_q", false, false, &q
        );
        StSimilarityResult res;
        ASSERT_TRUE(st_analyze_document(&q, mc.idx, mem_lookup, &mc, NULL, &res) == 0, "scattered analysis ok");
        ASSERT_TRUE(res.overall_similarity_percent == 0.0, "scattered common words across unrelated sentences yield 0%");
        ASSERT_TRUE(res.all_passage_count == 0, "LCS rejects scattered common words");
        st_similarity_result_free(&res);
        st_tokenized_doc_free(&q);
        mem_corpus_free(&mc);
    }

    /* 5. Identical research paper retains 100% similarity AND preserves stop words & offsets */
    {
        const char *paper =
            "Abstract\n\n"
            "Modern distributed databases rely on consensus protocols and deterministic write-ahead logging "
            "to guarantee linearizable durability across geographically replicated storage nodes.\n\n"
            "Methodology\n\n"
            "We formulate a quorum-based replication protocol in which every state mutation is committed "
            "after receiving cryptographic acknowledgments from a majority of active replicas in the cluster. "
            "The protocol preserves stop words such as the, of, in, and, to inside verified passages without "
            "altering original character offsets or document structure.\n\n"
            "Experiments\n\n"
            "Benchmarks across twelve availability zones demonstrate sub-millisecond median commit latency "
            "and sustained throughput exceeding eighty thousand transactions per second under network partitions.";

        MemCorpus mc;
        mem_corpus_init(&mc);
        mem_corpus_add(&mc, "full_paper", paper);

        StTokenizedDoc q;
        st_tokenize_text(paper, "full_paper_q", false, false, &q);
        StSimilarityResult res;
        ASSERT_TRUE(st_analyze_document(&q, mc.idx, mem_lookup, &mc, NULL, &res) == 0, "full paper ok");
        ASSERT_TRUE(res.overall_similarity_percent == 100.0, "identical paper retains 100% similarity");
        ASSERT_TRUE(res.exact_similarity_percent == 100.0, "identical paper retains 100% exact");
        ASSERT_TRUE(res.all_passage_count >= 1, "verified passage present");
        ASSERT_TRUE(strstr(res.all_passages[0].query_excerpt, " in the cluster.") != NULL,
                    "stop words preserved inside verified copied passage");
        ASSERT_TRUE(strncmp(q.full_text + res.all_passages[0].query_char_start,
                            res.all_passages[0].query_excerpt,
                            res.all_passages[0].query_char_end - res.all_passages[0].query_char_start) == 0,
                    "original character offsets preserved");
        st_similarity_result_free(&res);
        st_tokenized_doc_free(&q);
        mem_corpus_free(&mc);
    }

    /* 6. Report highlights, source percentages, paragraph analytics, and heatmaps must agree
     *    across exact copy, lightly modified copy, and original boilerplate paragraph */
    {
        char db_path[512], papers_dir[540];
        ASSERT_TRUE(make_temp_db_paths("sfp", db_path, sizeof(db_path), papers_dir, sizeof(papers_dir)) == 0, "temp db");

        char err[256] = {0};
        StRepository *repo = st_repo_open(db_path, papers_dir, 5, 4, err, sizeof(err));
        ASSERT_TRUE(repo != NULL, err);

        const char *ref_doc =
            "Quantum error correction codes encode logical qubits into entangled physical states so that "
            "syndromes can identify local bit-flip and phase-flip noise without collapsing encoded information.\n\n"
            "Surface code architectures arrange superconducting transmon qubits on a planar two-dimensional "
            "lattice where stabilizer measurements detect parity violations across adjacent plaquettes during "
            "each fault-tolerant cycle.\n\n"
            "In this paper we show that the value of the number of samples in the table is 0.00 0.25 0.50 0.75.";

        StParsedDoc pref;
        ASSERT_TRUE(st_parse_plain_text(ref_doc, strlen(ref_doc), &pref, err, sizeof(err)) == 0, "parse ref");
        char pid[64] = {0};
        ASSERT_TRUE(st_repo_add_paper(repo, &pref, "Quantum Codes Reference", "Q. Physicist", 1, 2025,
                                      NULL, NULL, NULL, "uploaded_reference", "qec.txt", NULL, NULL,
                                      pid, sizeof(pid), err, sizeof(err)) == 0, "add ref");
        st_parsed_doc_free(&pref);

        const char *submission =
            /* Para 1: identical meaningful copied paragraph */
            "Quantum error correction codes encode logical qubits into entangled physical states so that "
            "syndromes can identify local bit-flip and phase-flip noise without collapsing encoded information.\n\n"
            /* Para 2: lightly modified copied paragraph (>= 12 aligned words, >= 80% ratio, no 8-word exact run) */
            "Surface code architectures arrange cryogenic transmon qubits on a planar two-dimensional "
            "grid where stabilizer measurements detect parity errors across neighboring plaquettes during "
            "each fault-tolerant cycle.\n\n"
            /* Para 3: original paragraph with shared stop words + numeric boilerplate only */
            "Marine phytoplankton communities regulate coastal carbon sequestration across seasonal upwelling zones. "
            "In this paper we show that the value of the number of samples in the table is 0.00 0.25 0.50 0.75.";

        StTokenizedDoc qdoc;
        st_tokenize_text(submission, "sub_agree", false, false, &qdoc);
        StSimilarityResult analysis;
        ASSERT_TRUE(st_analyze_document(&qdoc, st_repo_get_index(repo), st_repo_doc_lookup_cb, repo, NULL, &analysis) == 0, "analyze ok");
        ASSERT_TRUE(analysis.exact_similarity_percent > 20.0, "identical paragraph detected as exact");
        ASSERT_TRUE(analysis.additional_approx_similarity_percent > 15.0, "lightly modified paragraph detected via LCS");

        cJSON *rep = st_create_and_save_report(repo, "Agreement Verification", "txt", &qdoc, &analysis);
        ASSERT_TRUE(rep != NULL, "report created");

        const cJSON *sum = cJSON_GetObjectItemCaseSensitive(rep, "summary");
        const cJSON *ana = cJSON_GetObjectItemCaseSensitive(rep, "analytics");
        const cJSON *dist = cJSON_GetObjectItemCaseSensitive(ana, "similarity_distribution");
        const cJSON *sc = cJSON_GetObjectItemCaseSensitive(ana, "source_contributions");
        const cJSON *paras = cJSON_GetObjectItemCaseSensitive(ana, "paragraphs");
        const cJSON *hmap = cJSON_GetObjectItemCaseSensitive(ana, "heatmap_segments");
        const cJSON *segs = cJSON_GetObjectItemCaseSensitive(rep, "highlight_segments");

        double overall = cJSON_GetObjectItemCaseSensitive(sum, "overall_similarity_percent")->valuedouble;
        size_t total_matched = (size_t)cJSON_GetObjectItemCaseSensitive(sum, "unique_total_matched_tokens")->valuedouble;
        size_t exact_matched = (size_t)cJSON_GetObjectItemCaseSensitive(sum, "unique_exact_matched_tokens")->valuedouble;
        size_t mod_matched = (size_t)cJSON_GetObjectItemCaseSensitive(sum, "unique_additional_approx_tokens")->valuedouble;

        ASSERT_TRUE(fabs(overall - cJSON_GetObjectItemCaseSensitive(sc, "overall_deduplicated_percent")->valuedouble) < 0.01,
                    "source_contributions deduplicated % matches summary overall %");
        ASSERT_TRUE((size_t)cJSON_GetObjectItemCaseSensitive(dist, "exact_tokens")->valuedouble == exact_matched,
                    "distribution exact_tokens agrees with summary");
        ASSERT_TRUE((size_t)cJSON_GetObjectItemCaseSensitive(dist, "modified_tokens")->valuedouble == mod_matched,
                    "distribution modified_tokens agrees with summary");

        /* Sum of heatmap matched_words must equal summary unique_total_matched_tokens */
        size_t hmap_sum = 0;
        int hn = cJSON_GetArraySize(hmap);
        for (int i = 0; i < hn; i++) {
            hmap_sum += (size_t)cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(hmap, i), "matched_words")->valuedouble;
        }
        ASSERT_TRUE(hmap_sum == total_matched, "heatmap matched_words sum equals summary total matched");

        /* Paragraph analytics must agree: P1 == 100%, P2 > 75%, P3 == 0%, and sum == total_matched */
        ASSERT_TRUE(cJSON_GetArraySize(paras) == 3, "3 paragraphs detected");
        const cJSON *p1 = cJSON_GetArrayItem(paras, 0);
        const cJSON *p2 = cJSON_GetArrayItem(paras, 1);
        const cJSON *p3 = cJSON_GetArrayItem(paras, 2);
        ASSERT_TRUE(fabs(cJSON_GetObjectItemCaseSensitive(p1, "similarity_percent")->valuedouble - 100.0) < 0.01, "P1 == 100%");
        ASSERT_TRUE(cJSON_GetObjectItemCaseSensitive(p2, "similarity_percent")->valuedouble >= 75.0, "P2 >= 75% (modified)");
        ASSERT_TRUE(cJSON_GetObjectItemCaseSensitive(p3, "similarity_percent")->valuedouble == 0.0, "P3 == 0% (boilerplate ignored)");
        ASSERT_TRUE(cJSON_IsNull(cJSON_GetObjectItemCaseSensitive(p3, "primary_passage_id")), "P3 has null primary_passage_id");

        size_t para_sum = 0;
        for (int i = 0; i < 3; i++) {
            para_sum += (size_t)cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(paras, i), "matched_words")->valuedouble;
        }
        ASSERT_TRUE(para_sum == total_matched, "paragraph matched_words sum equals summary total matched");

        /* No highlighted segment may overlap Paragraph 3 (char_start .. char_end) */
        size_t p3_cs = (size_t)cJSON_GetObjectItemCaseSensitive(p3, "char_start")->valuedouble;
        int sn = cJSON_GetArraySize(segs);
        for (int i = 0; i < sn; i++) {
            const cJSON *seg = cJSON_GetArrayItem(segs, i);
            const cJSON *prim = cJSON_GetObjectItemCaseSensitive(seg, "primary_passage_id");
            if (cJSON_IsString(prim)) {
                size_t se = (size_t)cJSON_GetObjectItemCaseSensitive(seg, "end")->valuedouble;
                ASSERT_TRUE(se <= p3_cs, "no highlight overlaps original/boilerplate paragraph 3");
            }
        }

        cJSON_Delete(rep);
        st_similarity_result_free(&analysis);
        st_tokenized_doc_free(&qdoc);
        st_repo_close(repo);
        st_unlink_file(db_path);
    }

    return 0;
}

/* Test 31: IEEE/numbered reference extraction, bibliography exclusion with Appendix preservation, and citation detection */
static int test_31_reference_extraction_appendix_and_citation_attribution(void) {
    const char *doc =
        "I. INTRODUCTION\n"
        "Electronic noses exhibit long-term drift as reported by Vergara et al. [1] and analyzed in [2]-[4].\n"
        "Another study by Pedregosa (2011) proposed scikit-learn for reproducible pipelines.\n\n"
        "VI. REFERENCES\n"
        "[1] A. Vergara, S. Vembu, T. Ayhan, M. A. Ryan, M. L. Homer, and R. Huerta, "
        "\"Chemical gas sensor drift compensation using classifier ensembles,\" Sensors and Actuators B, vol. 166, pp. 320-329, 2012. doi:10.1016/j.snb.2012.01.074\n"
        "[2] I. Guyon and A. Elisseeff, \"An introduction to variable and feature selection,\" JMLR, vol. 3, pp. 1157-1182, 2003.\n"
        "[3] F. Pedregosa et al., \"Scikit-learn: Machine learning in Python,\" JMLR, vol. 12, pp. 2825-2830, 2011. arXiv:1201.0490\n\n"
        "APPENDIX A: SUPPLEMENTARY DERIVATION\n"
        "This appendix contains substantive mathematical proofs that must remain eligible for similarity detection.\n";

    /* 1. Bibliography span excludes VI. REFERENCES but stops before APPENDIX A */
    size_t bs = 0, be = 0;
    ASSERT_TRUE(st_detect_bibliography_span(doc, strlen(doc), &bs, &be), "bib span detected");
    const char *app_ptr = strstr(doc, "APPENDIX A");
    ASSERT_TRUE(app_ptr != NULL, "appendix present");
    ASSERT_TRUE(be <= (size_t)(app_ptr - doc), "bib span ends before Appendix");

    StTokenizedDoc td;
    ASSERT_TRUE(st_tokenize_text(doc, "ref_test", true, false, &td) == 0, "tokenize with bib exclusion");
    ASSERT_TRUE(td.excluded_bib_count >= 30, "bibliography tokens excluded");
    bool appendix_tok_eligible = false;
    for (size_t i = 0; i < td.token_count; i++) {
        if (strcmp(td.tokens[i].normalized, "substantive") == 0 && td.tokens[i].eligible) {
            appendix_tok_eligible = true;
            break;
        }
    }
    ASSERT_TRUE(appendix_tok_eligible, "appendix token remains eligible");
    st_tokenized_doc_free(&td);

    /* 2. Reference extractor parses all 3 IEEE references accurately */
    StExtractedRef *refs = NULL;
    size_t ref_count = 0;
    ASSERT_TRUE(st_extract_references(doc, strlen(doc), &refs, &ref_count) == 0, "extract references");
    ASSERT_TRUE(ref_count == 3, "extracted 3 IEEE references");
    ASSERT_TRUE(refs[0].has_year && refs[0].year == 2012, "ref 1 year == 2012");
    ASSERT_TRUE(refs[0].doi && strstr(refs[0].doi, "10.1016/j.snb.2012.01.074") != NULL, "ref 1 DOI extracted");
    ASSERT_TRUE(refs[0].title && strstr(refs[0].title, "Chemical gas sensor drift compensation") != NULL, "ref 1 title extracted");
    ASSERT_TRUE(refs[1].has_year && refs[1].year == 2003, "ref 2 year == 2003");
    ASSERT_TRUE(refs[2].arxiv_id && strstr(refs[2].arxiv_id, "1201.0490") != NULL, "ref 3 arXiv ID extracted");

    /* 3. Reference match confidence rejects bogus matches & accepts true match */
    double conf_good = st_reference_match_confidence(
        &refs[0],
        "Chemical gas sensor drift compensation using classifier ensembles",
        "Alexander Vergara, Shankar Vembu",
        1, 2012
    );
    double conf_bad = st_reference_match_confidence(
        &refs[0],
        "Medieval European Architecture and Cathedral Vaults",
        "John Smith",
        1, 1998
    );
    ASSERT_TRUE(conf_good >= 0.85, "true reference match has high confidence");
    ASSERT_TRUE(conf_bad < 0.25, "unrelated paper has low confidence");

    /* 4. Citation attribution detects numeric bracket and author-year citations */
    const char *p1 = strstr(doc, "Electronic noses exhibit");
    const char *p2 = strstr(doc, "Another study by Pedregosa");
    const char *p3 = strstr(doc, "This appendix contains");
    char marker[64] = {0};
    ASSERT_TRUE(st_detect_passage_citation(doc, strlen(doc), (size_t)(p1 - doc), (size_t)(p1 - doc) + 60,
                                           1, "Vergara", 2012, marker, sizeof(marker)),
                "detects numeric [1] citation");
    ASSERT_TRUE(st_detect_passage_citation(doc, strlen(doc), (size_t)(p2 - doc), (size_t)(p2 - doc) + 60,
                                           0, "Pedregosa", 2011, marker, sizeof(marker)),
                "detects author-year citation");
    ASSERT_TRUE(!st_detect_passage_citation(doc, strlen(doc), (size_t)(p3 - doc), (size_t)(p3 - doc) + 60,
                                            1, "Vergara", 2012, marker, sizeof(marker)),
                "uncited passage returns false");

    st_extracted_refs_free(refs, ref_count);
    return 0;
}

/* Test 32: Windows CRLF line endings, Roman-numbered bibliography exclusion, and body-only search queries */
static int test_32_windows_crlf_bibliography_and_reference_dois(void) {
    const char *body =
        "Electronic chemosensor arrays quantify volatile molecular responses across experimental "
        "conditions. Calibrated microscopy measurements characterize thermal diffusion and "
        "independent sampling under controlled laboratory environments. "
        "Cross validation assesses descriptor stability and classification accuracy.\r\n\r\n"
        "VII. REFERENCES\r\n"
        "[1] Genetic Algorithms in Search, Optimization, and Machine Learning. DOI: 10.1234/example.2024.\r\n"
        "[2] Bibliographyonly Bibliographyonly Bibliographyonly Bibliographyonly 10.1234/example.2024.\r\n"
        "[3] Another citation DOI: 10.5678/sample-2025.\r\n";
    StTokenizedDoc td;
    StAnalysisConfig cfg = st_default_config();
    ASSERT_TRUE(cfg.exclude_bibliography, "bibliography excluded by default");
    ASSERT_TRUE(st_tokenize_text(body, "windows-ref", cfg.exclude_bibliography, false, &td) == 0,
                "Windows-style text tokenized");
    ASSERT_TRUE(td.excluded_bib_count > 10, "Roman-numbered CRLF bibliography excluded");

    /* Body search queries must exclude reference-only words */
    char **queries = NULL;
    size_t count = 0;
    ASSERT_TRUE(st_generate_search_queries(&td, 4, &queries, &count) == 0, "query generation");
    ASSERT_TRUE(count > 0 && count <= 4, "query budget preserved");
    for (size_t i = 0; i < count; i++) {
        ASSERT_TRUE(strstr(queries[i], "bibliographyonly") == NULL, "reference words excluded from keyword search");
    }
    st_free_search_queries(queries, count);

    /* Dedicated reference extractor extracts all CRLF references and DOIs */
    StExtractedRef *refs = NULL;
    size_t rcnt = 0;
    ASSERT_TRUE(st_extract_references(body, strlen(body), &refs, &rcnt) == 0, "extract CRLF refs");
    ASSERT_TRUE(rcnt == 3, "all 3 CRLF references extracted");
    ASSERT_TRUE(refs[0].doi && strcmp(refs[0].doi, "10.1234/example.2024") == 0, "ref 1 DOI clean");
    ASSERT_TRUE(refs[2].doi && strcmp(refs[2].doi, "10.5678/sample-2025") == 0, "ref 3 DOI clean");
    st_extracted_refs_free(refs, rcnt);
    st_tokenized_doc_free(&td);
    return 0;
}

int main(void) {
    printf("=== ScholarTrace ISO C17 Automated Test Suite ===\n");
    RUN_TEST(test_01_identical_documents);
    RUN_TEST(test_02_unrelated_documents);
    RUN_TEST(test_03_partial_copied_paragraph);
    RUN_TEST(test_04_multiple_passages_different_papers);
    RUN_TEST(test_05_repeated_matching_passages);
    RUN_TEST(test_06_overlapping_matches_interval_merging);
    RUN_TEST(test_07_one_passage_multiple_sources_tie_break);
    RUN_TEST(test_08_normalization_and_pdf_artifacts);
    RUN_TEST(test_09_10_insertions_deletions_and_bounded_lcs);
    RUN_TEST(test_11_hash_collision_rejection);
    RUN_TEST(test_12_13_empty_and_short_documents);
    RUN_TEST(test_14_15_16_pdf_pages_sqlite_and_restart_recovery);
    RUN_TEST(test_17_monotonic_deque_winnowing_correctness);
    RUN_TEST(test_18_rolling_hash_equals_direct_recomputation);
    RUN_TEST(test_19_docx_ssrf_security_exclusions_and_mergesort);
    RUN_TEST(test_20_analytics_accuracy_and_distribution);
    RUN_TEST(test_21_overlapping_sources_and_paragraph_boundaries);
    RUN_TEST(test_22_keyword_frequency_and_query_generation);
    RUN_TEST(test_23_api_response_parsing_all_providers);
    RUN_TEST(test_24_deduplication_and_duplicate_imports);
    RUN_TEST(test_25_security_ssrf_mime_and_unavailable_fulltext);
    RUN_TEST(test_26_database_v1_to_v2_migration_and_history_analytics);
    RUN_TEST(test_27_online_consent_cancellation_and_offline_regression);
    RUN_TEST(test_28_core_and_europe_pmc_parsers_and_jats_xml);
    RUN_TEST(test_29_lru_bounded_cache_checkpoints_and_thread_safety);
    RUN_TEST(test_30_false_positive_stopword_and_coherence_regressions);
    RUN_TEST(test_31_reference_extraction_appendix_and_citation_attribution);
    RUN_TEST(test_32_windows_crlf_bibliography_and_reference_dois);

    printf("------------------------------------------------\n");
    printf("C17 Test Results: %d passed, %d failed (total %d)\n", g_passed, g_failed, g_passed + g_failed);
    return g_failed == 0 ? 0 : 1;
}
