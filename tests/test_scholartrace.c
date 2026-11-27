#define _POSIX_C_SOURCE 200809L

#include "st_doc_parser.h"
#include "st_intervals.h"
#include "st_inverted_index.h"
#include "st_lcs.h"
#include "st_merge_sort.h"
#include "st_passage_matcher.h"
#include "st_report.h"
#include "st_repository.h"
#include "st_rolling_hash.h"
#include "st_similarity.h"
#include "st_tokenizer.h"
#include "st_winnowing.h"
#include "miniz.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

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
    char db_path[] = "/tmp/st_test_db_XXXXXX";
    int fd = mkstemp(db_path);
    ASSERT_TRUE(fd >= 0, "temp db created");
    close(fd);
    unlink(db_path);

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
    StRepository *repo1 = st_repo_open(db_path, "/tmp/st_test_papers", 5, 4, err, sizeof(err));
    ASSERT_TRUE(repo1 != NULL, err);
    char paper_id[64] = {0};
    ASSERT_TRUE(st_repo_add_paper(repo1, &parsed_ref, "Multipage PDF Ref", "Alice, Bob", 1, 2024,
                                  "10.1000/test.2024", "https://arxiv.org/abs/1706.03762", "CC BY 4.0",
                                  "uploaded_reference", "multipage.pdf", NULL, NULL,
                                  paper_id, sizeof(paper_id), err, sizeof(err)) == 0, err);
    st_parsed_doc_free(&parsed_ref);
    st_repo_close(repo1);

    /* Lifecycle #2 (simulated restart): reopen brand new repository from same SQLite DB */
    StRepository *repo2 = st_repo_open(db_path, "/tmp/st_test_papers", 5, 4, err, sizeof(err));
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
    unlink(db_path);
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

    printf("------------------------------------------------\n");
    printf("C17 Test Results: %d passed, %d failed (total %d)\n", g_passed, g_failed, g_passed + g_failed);
    return g_failed == 0 ? 0 : 1;
}
