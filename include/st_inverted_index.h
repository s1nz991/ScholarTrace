#ifndef ST_INVERTED_INDEX_H
#define ST_INVERTED_INDEX_H

#include "st_types.h"

typedef struct {
    char *doc_id;
    size_t position;
} StPosting;

typedef struct {
    char *doc_id;
    size_t query_pos;
    size_t source_pos;
    uint64_t hash_value;
} StAnchorMatch;

typedef struct {
    char *doc_id;
    StAnchorMatch *anchors;
    size_t count;
    size_t capacity;
} StCandidateDoc;

typedef struct {
    size_t query_pos;
    uint64_t hash_value;
    size_t hit_count;
    bool filtered;
    StPosting *hits; /* up to 10 sample hits */
} StLookupTraceEntry;

typedef struct {
    StCandidateDoc *candidates;
    size_t candidate_count;
    size_t total_query_fingerprints;
    size_t matched_query_fingerprints;
    size_t filtered_noisy_fingerprints;
    size_t total_candidate_anchors;
    size_t total_indexed_docs;
    StLookupTraceEntry *trace_entries;
    size_t trace_count;
} StCandidateRetrievalResult;

/* Opaque custom separate-chaining hash table inverted index */
typedef struct StInvertedIndex StInvertedIndex;

StInvertedIndex *st_index_create(size_t initial_buckets);
void st_index_destroy(StInvertedIndex *idx);
void st_index_clear(StInvertedIndex *idx);

int st_index_insert_document(
    StInvertedIndex *idx,
    const char *doc_id,
    const StFingerprint *fps,
    size_t fp_count,
    size_t *out_inserted_count
);

bool st_index_remove_document(StInvertedIndex *idx, const char *doc_id);
bool st_index_has_document(const StInvertedIndex *idx, const char *doc_id);

size_t st_index_document_count(const StInvertedIndex *idx);
size_t st_index_unique_fingerprint_count(const StInvertedIndex *idx);
size_t st_index_total_posting_count(const StInvertedIndex *idx);

/* Direct O(1)-average lookup of postings for a fingerprint hash */
int st_index_lookup(
    const StInvertedIndex *idx,
    uint64_t hash_value,
    const StPosting **out_postings,
    size_t *out_count
);

/* Candidate retrieval with repetition & document-frequency filtering */
int st_index_retrieve_candidates(
    const StInvertedIndex *idx,
    const StFingerprint *query_fps,
    size_t query_fp_count,
    bool record_trace,
    size_t trace_limit,
    StCandidateRetrievalResult *out_res
);

void st_retrieval_result_free(StCandidateRetrievalResult *res);

#endif /* ST_INVERTED_INDEX_H */
