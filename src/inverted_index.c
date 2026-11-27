#include "st_inverted_index.h"

#include <stdlib.h>
#include <string.h>

typedef struct StBucketEntry {
    uint64_t hash_value;
    StPosting *postings;
    size_t count;
    size_t capacity;
    struct StBucketEntry *next;
} StBucketEntry;

typedef struct {
    char *doc_id;
    uint64_t *unique_hashes;
    size_t unique_hash_count;
    size_t unique_hash_cap;
    size_t posting_count;
} StDocEntry;

struct StInvertedIndex {
    StBucketEntry **buckets;
    size_t bucket_count;
    size_t unique_fp_count;
    size_t total_posting_count;

    StDocEntry *docs;
    size_t doc_count;
    size_t doc_cap;
};

static inline size_t hash_to_bucket(uint64_t h, size_t bucket_count) {
    /* SplitMix64 finalizer mixes bits evenly across power-of-two bucket mask */
    h ^= h >> 30;
    h *= UINT64_C(0xbf58476d1ce4e5b9);
    h ^= h >> 27;
    h *= UINT64_C(0x94d049bb133111eb);
    h ^= h >> 31;
    return (size_t)(h & (uint64_t)(bucket_count - 1));
}

static size_t next_power_of_two(size_t n) {
    size_t p = 1024;
    while (p < n) p <<= 1;
    return p;
}

StInvertedIndex *st_index_create(size_t initial_buckets) {
    StInvertedIndex *idx = (StInvertedIndex *)calloc(1, sizeof(StInvertedIndex));
    if (!idx) return NULL;
    idx->bucket_count = next_power_of_two(initial_buckets > 16 ? initial_buckets : 1024);
    idx->buckets = (StBucketEntry **)calloc(idx->bucket_count, sizeof(StBucketEntry *));
    if (!idx->buckets) {
        free(idx);
        return NULL;
    }
    return idx;
}

static void free_bucket_entry(StBucketEntry *e) {
    if (!e) return;
    for (size_t i = 0; i < e->count; i++) {
        free(e->postings[i].doc_id);
    }
    free(e->postings);
    free(e);
}

void st_index_clear(StInvertedIndex *idx) {
    if (!idx) return;
    for (size_t b = 0; b < idx->bucket_count; b++) {
        StBucketEntry *cur = idx->buckets[b];
        while (cur) {
            StBucketEntry *next = cur->next;
            free_bucket_entry(cur);
            cur = next;
        }
        idx->buckets[b] = NULL;
    }
    for (size_t d = 0; d < idx->doc_count; d++) {
        free(idx->docs[d].doc_id);
        free(idx->docs[d].unique_hashes);
    }
    free(idx->docs);
    idx->docs = NULL;
    idx->doc_count = 0;
    idx->doc_cap = 0;
    idx->unique_fp_count = 0;
    idx->total_posting_count = 0;
}

void st_index_destroy(StInvertedIndex *idx) {
    if (!idx) return;
    st_index_clear(idx);
    free(idx->buckets);
    free(idx);
}

static int index_rehash(StInvertedIndex *idx, size_t new_bucket_count) {
    StBucketEntry **new_buckets = (StBucketEntry **)calloc(new_bucket_count, sizeof(StBucketEntry *));
    if (!new_buckets) return -1;

    for (size_t b = 0; b < idx->bucket_count; b++) {
        StBucketEntry *cur = idx->buckets[b];
        while (cur) {
            StBucketEntry *next = cur->next;
            size_t nb = hash_to_bucket(cur->hash_value, new_bucket_count);
            cur->next = new_buckets[nb];
            new_buckets[nb] = cur;
            cur = next;
        }
    }
    free(idx->buckets);
    idx->buckets = new_buckets;
    idx->bucket_count = new_bucket_count;
    return 0;
}

static StBucketEntry *find_or_create_bucket(StInvertedIndex *idx, uint64_t hash_value, bool create) {
    if (create && (idx->unique_fp_count + 1) * 4 >= idx->bucket_count * 3) {
        if (index_rehash(idx, idx->bucket_count * 2) != 0) return NULL;
    }

    size_t b = hash_to_bucket(hash_value, idx->bucket_count);
    for (StBucketEntry *cur = idx->buckets[b]; cur; cur = cur->next) {
        if (cur->hash_value == hash_value) return cur;
    }
    if (!create) return NULL;

    StBucketEntry *entry = (StBucketEntry *)calloc(1, sizeof(StBucketEntry));
    if (!entry) return NULL;
    entry->hash_value = hash_value;
    entry->next = idx->buckets[b];
    idx->buckets[b] = entry;
    idx->unique_fp_count++;
    return entry;
}

static int find_doc_index(const StInvertedIndex *idx, const char *doc_id) {
    for (size_t i = 0; i < idx->doc_count; i++) {
        if (strcmp(idx->docs[i].doc_id, doc_id) == 0) return (int)i;
    }
    return -1;
}

bool st_index_has_document(const StInvertedIndex *idx, const char *doc_id) {
    return idx && doc_id && find_doc_index(idx, doc_id) >= 0;
}

size_t st_index_document_count(const StInvertedIndex *idx) {
    return idx ? idx->doc_count : 0;
}

size_t st_index_unique_fingerprint_count(const StInvertedIndex *idx) {
    return idx ? idx->unique_fp_count : 0;
}

size_t st_index_total_posting_count(const StInvertedIndex *idx) {
    return idx ? idx->total_posting_count : 0;
}

bool st_index_remove_document(StInvertedIndex *idx, const char *doc_id) {
    if (!idx || !doc_id) return false;
    int d_idx = find_doc_index(idx, doc_id);
    if (d_idx < 0) return false;

    StDocEntry *doc = &idx->docs[d_idx];
    for (size_t h = 0; h < doc->unique_hash_count; h++) {
        uint64_t fp_hash = doc->unique_hashes[h];
        size_t b = hash_to_bucket(fp_hash, idx->bucket_count);
        StBucketEntry **pp = &idx->buckets[b];
        while (*pp) {
            StBucketEntry *cur = *pp;
            if (cur->hash_value == fp_hash) {
                size_t write_i = 0;
                for (size_t i = 0; i < cur->count; i++) {
                    if (strcmp(cur->postings[i].doc_id, doc_id) == 0) {
                        free(cur->postings[i].doc_id);
                        idx->total_posting_count--;
                    } else {
                        cur->postings[write_i++] = cur->postings[i];
                    }
                }
                cur->count = write_i;
                if (cur->count == 0) {
                    *pp = cur->next;
                    free(cur->postings);
                    free(cur);
                    idx->unique_fp_count--;
                }
                break;
            }
            pp = &cur->next;
        }
    }

    free(doc->doc_id);
    free(doc->unique_hashes);
    if ((size_t)d_idx < idx->doc_count - 1) {
        idx->docs[d_idx] = idx->docs[idx->doc_count - 1];
    }
    idx->doc_count--;
    return true;
}

/* Small local open-addressed counter map for capping repeated fingerprints inside one doc/query. */
typedef struct {
    uint64_t *keys;
    unsigned int *counts;
    unsigned char *used;
    size_t cap;
} StLocalFpCounter;

static int local_counter_init(StLocalFpCounter *c, size_t expected) {
    size_t cap = 64;
    while (cap < expected * 2) cap <<= 1;
    c->keys = (uint64_t *)calloc(cap, sizeof(uint64_t));
    c->counts = (unsigned int *)calloc(cap, sizeof(unsigned int));
    c->used = (unsigned char *)calloc(cap, 1);
    c->cap = cap;
    if (!c->keys || !c->counts || !c->used) {
        free(c->keys);
        free(c->counts);
        free(c->used);
        return -1;
    }
    return 0;
}

static void local_counter_free(StLocalFpCounter *c) {
    free(c->keys);
    free(c->counts);
    free(c->used);
}

static unsigned int local_counter_inc(StLocalFpCounter *c, uint64_t key, bool *out_was_new) {
    size_t mask = c->cap - 1;
    size_t slot = hash_to_bucket(key, c->cap);
    while (c->used[slot]) {
        if (c->keys[slot] == key) {
            if (out_was_new) *out_was_new = false;
            c->counts[slot]++;
            return c->counts[slot];
        }
        slot = (slot + 1) & mask;
    }
    c->used[slot] = 1;
    c->keys[slot] = key;
    c->counts[slot] = 1;
    if (out_was_new) *out_was_new = true;
    return 1;
}

int st_index_insert_document(
    StInvertedIndex *idx,
    const char *doc_id,
    const StFingerprint *fps,
    size_t fp_count,
    size_t *out_inserted_count
) {
    if (!idx || !doc_id) return -1;
    if (st_index_has_document(idx, doc_id)) {
        st_index_remove_document(idx, doc_id);
    }

    if (idx->doc_count == idx->doc_cap) {
        size_t next_cap = idx->doc_cap == 0 ? 32 : idx->doc_cap * 2;
        StDocEntry *grown = (StDocEntry *)realloc(idx->docs, next_cap * sizeof(StDocEntry));
        if (!grown) return -1;
        idx->docs = grown;
        idx->doc_cap = next_cap;
    }

    StDocEntry *doc = &idx->docs[idx->doc_count];
    memset(doc, 0, sizeof(*doc));
    doc->doc_id = st_strdup(doc_id);
    if (!doc->doc_id) return -1;
    idx->doc_count++;

    StLocalFpCounter counter;
    if (local_counter_init(&counter, fp_count + 16) != 0) {
        st_index_remove_document(idx, doc_id);
        return -1;
    }

    size_t inserted = 0;
    for (size_t i = 0; i < fp_count; i++) {
        bool was_new = false;
        unsigned int occ = local_counter_inc(&counter, fps[i].hash_value, &was_new);
        if (occ > ST_MAX_POSTINGS_PER_DOC_FP) continue;

        StBucketEntry *bucket = find_or_create_bucket(idx, fps[i].hash_value, true);
        if (!bucket) {
            local_counter_free(&counter);
            st_index_remove_document(idx, doc_id);
            return -1;
        }

        if (bucket->count == bucket->capacity) {
            size_t next_cap = bucket->capacity == 0 ? 4 : bucket->capacity * 2;
            StPosting *grown = (StPosting *)realloc(bucket->postings, next_cap * sizeof(StPosting));
            if (!grown) {
                local_counter_free(&counter);
                st_index_remove_document(idx, doc_id);
                return -1;
            }
            bucket->postings = grown;
            bucket->capacity = next_cap;
        }
        bucket->postings[bucket->count].doc_id = st_strdup(doc_id);
        bucket->postings[bucket->count].position = fps[i].position;
        if (!bucket->postings[bucket->count].doc_id) {
            local_counter_free(&counter);
            st_index_remove_document(idx, doc_id);
            return -1;
        }
        bucket->count++;
        idx->total_posting_count++;
        inserted++;

        if (was_new) {
            if (doc->unique_hash_count == doc->unique_hash_cap) {
                size_t next_cap = doc->unique_hash_cap == 0 ? 64 : doc->unique_hash_cap * 2;
                uint64_t *grown = (uint64_t *)realloc(doc->unique_hashes, next_cap * sizeof(uint64_t));
                if (!grown) {
                    local_counter_free(&counter);
                    st_index_remove_document(idx, doc_id);
                    return -1;
                }
                doc->unique_hashes = grown;
                doc->unique_hash_cap = next_cap;
            }
            doc->unique_hashes[doc->unique_hash_count++] = fps[i].hash_value;
        }
    }

    doc->posting_count = inserted;
    local_counter_free(&counter);
    if (out_inserted_count) *out_inserted_count = inserted;
    return 0;
}

int st_index_lookup(
    const StInvertedIndex *idx,
    uint64_t hash_value,
    const StPosting **out_postings,
    size_t *out_count
) {
    if (!idx || !out_postings || !out_count) return -1;
    size_t b = hash_to_bucket(hash_value, idx->bucket_count);
    for (StBucketEntry *cur = idx->buckets[b]; cur; cur = cur->next) {
        if (cur->hash_value == hash_value) {
            *out_postings = cur->postings;
            *out_count = cur->count;
            return 0;
        }
    }
    *out_postings = NULL;
    *out_count = 0;
    return 0;
}

static bool is_noisy_posting_list(const StInvertedIndex *idx, const StPosting *postings, size_t count) {
    if (count > ST_MAX_TOTAL_POSTINGS_PER_FP) return true;
    if (idx->doc_count >= ST_MIN_DOCS_FOR_DF_FILTER) {
        /* Count distinct doc_ids in this posting list */
        size_t distinct = 0;
        for (size_t i = 0; i < count; i++) {
            bool seen = false;
            for (size_t j = 0; j < i; j++) {
                if (strcmp(postings[i].doc_id, postings[j].doc_id) == 0) {
                    seen = true;
                    break;
                }
            }
            if (!seen) distinct++;
        }
        if (((double)distinct / (double)idx->doc_count) > ST_MAX_DOC_FREQ_RATIO) {
            return true;
        }
    }
    return false;
}

static StCandidateDoc *find_or_add_candidate(
    StCandidateRetrievalResult *res,
    size_t *cap,
    const char *doc_id
) {
    for (size_t i = 0; i < res->candidate_count; i++) {
        if (strcmp(res->candidates[i].doc_id, doc_id) == 0) {
            return &res->candidates[i];
        }
    }
    if (res->candidate_count == *cap) {
        size_t next_cap = (*cap == 0) ? 8 : (*cap * 2);
        StCandidateDoc *grown = (StCandidateDoc *)realloc(res->candidates, next_cap * sizeof(StCandidateDoc));
        if (!grown) return NULL;
        res->candidates = grown;
        *cap = next_cap;
    }
    StCandidateDoc *cand = &res->candidates[res->candidate_count];
    memset(cand, 0, sizeof(*cand));
    cand->doc_id = st_strdup(doc_id);
    if (!cand->doc_id) return NULL;
    res->candidate_count++;
    return cand;
}

int st_index_retrieve_candidates(
    const StInvertedIndex *idx,
    const StFingerprint *query_fps,
    size_t query_fp_count,
    bool record_trace,
    size_t trace_limit,
    StCandidateRetrievalResult *out_res
) {
    if (!idx || !out_res) return -1;
    memset(out_res, 0, sizeof(*out_res));
    out_res->total_query_fingerprints = query_fp_count;
    out_res->total_indexed_docs = idx->doc_count;

    if (!query_fps || query_fp_count == 0) return 0;

    StLocalFpCounter q_counter;
    if (local_counter_init(&q_counter, query_fp_count + 16) != 0) return -1;

    size_t cand_cap = 0;
    size_t trace_cap = 0;
    if (record_trace && trace_limit > 0) {
        trace_cap = trace_limit;
        out_res->trace_entries = (StLookupTraceEntry *)calloc(trace_cap, sizeof(StLookupTraceEntry));
        if (!out_res->trace_entries) {
            local_counter_free(&q_counter);
            return -1;
        }
    }

    for (size_t i = 0; i < query_fp_count; i++) {
        uint64_t fp_hash = query_fps[i].hash_value;
        size_t q_pos = query_fps[i].position;

        unsigned int q_occ = local_counter_inc(&q_counter, fp_hash, NULL);
        if (q_occ > ST_MAX_POSTINGS_PER_DOC_FP) {
            out_res->filtered_noisy_fingerprints++;
            continue;
        }

        const StPosting *postings = NULL;
        size_t p_count = 0;
        st_index_lookup(idx, fp_hash, &postings, &p_count);

        if (p_count == 0) {
            if (record_trace && out_res->trace_count < trace_cap) {
                StLookupTraceEntry *te = &out_res->trace_entries[out_res->trace_count++];
                te->query_pos = q_pos;
                te->hash_value = fp_hash;
                te->hit_count = 0;
                te->filtered = false;
                te->hits = NULL;
            }
            continue;
        }

        if (is_noisy_posting_list(idx, postings, p_count)) {
            out_res->filtered_noisy_fingerprints++;
            if (record_trace && out_res->trace_count < trace_cap) {
                StLookupTraceEntry *te = &out_res->trace_entries[out_res->trace_count++];
                te->query_pos = q_pos;
                te->hash_value = fp_hash;
                te->hit_count = p_count;
                te->filtered = true;
                te->hits = NULL;
            }
            continue;
        }

        out_res->matched_query_fingerprints++;
        StLookupTraceEntry *te = NULL;
        size_t sample_hits = 0;
        if (record_trace && out_res->trace_count < trace_cap) {
            te = &out_res->trace_entries[out_res->trace_count++];
            te->query_pos = q_pos;
            te->hash_value = fp_hash;
            te->filtered = false;
            sample_hits = (p_count < 10) ? p_count : 10;
            te->hit_count = sample_hits;
            te->hits = (StPosting *)calloc(sample_hits, sizeof(StPosting));
        }

        for (size_t p = 0; p < p_count; p++) {
            StCandidateDoc *cand = find_or_add_candidate(out_res, &cand_cap, postings[p].doc_id);
            if (!cand) {
                local_counter_free(&q_counter);
                st_retrieval_result_free(out_res);
                return -1;
            }
            if (cand->count == cand->capacity) {
                size_t next_cap = (cand->capacity == 0) ? 16 : (cand->capacity * 2);
                StAnchorMatch *grown = (StAnchorMatch *)realloc(cand->anchors, next_cap * sizeof(StAnchorMatch));
                if (!grown) {
                    local_counter_free(&q_counter);
                    st_retrieval_result_free(out_res);
                    return -1;
                }
                cand->anchors = grown;
                cand->capacity = next_cap;
            }
            cand->anchors[cand->count].doc_id = cand->doc_id;
            cand->anchors[cand->count].query_pos = q_pos;
            cand->anchors[cand->count].source_pos = postings[p].position;
            cand->anchors[cand->count].hash_value = fp_hash;
            cand->count++;
            out_res->total_candidate_anchors++;

            if (te && te->hits && p < sample_hits) {
                te->hits[p].doc_id = st_strdup(postings[p].doc_id);
                te->hits[p].position = postings[p].position;
            }
        }
    }

    local_counter_free(&q_counter);
    return 0;
}

void st_retrieval_result_free(StCandidateRetrievalResult *res) {
    if (!res) return;
    for (size_t i = 0; i < res->candidate_count; i++) {
        free(res->candidates[i].doc_id);
        free(res->candidates[i].anchors);
    }
    free(res->candidates);
    for (size_t i = 0; i < res->trace_count; i++) {
        if (res->trace_entries[i].hits) {
            for (size_t j = 0; j < res->trace_entries[i].hit_count; j++) {
                free(res->trace_entries[i].hits[j].doc_id);
            }
            free(res->trace_entries[i].hits);
        }
    }
    free(res->trace_entries);
    memset(res, 0, sizeof(*res));
}
