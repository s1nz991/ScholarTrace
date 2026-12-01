#define _POSIX_C_SOURCE 200809L

#include "st_bulk_importer.h"
#include "st_academic_search.h"
#include "st_fulltext_retriever.h"
#include "st_http_client.h"

#include <ctype.h>
#include <inttypes.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

/* ============================================================================
 * 1. Curated 10-Discipline Academic Taxonomy & Multi-Query Definitions
 * ============================================================================ */

typedef struct {
    const char *id;
    const char *label;
    const char *queries[10];
    size_t query_count;
} StDisciplineDef;

static const StDisciplineDef ST_DISCIPLINES[] = {
    {
        "computer_science", "Computer science",
        {
            "distributed systems consensus fault tolerance",
            "compiler optimization static program analysis",
            "database query optimization indexing storage",
            "operating systems scheduling concurrency kernel",
            "computer networks congestion control routing",
            "cryptography zero knowledge proofs lattice",
            "software engineering formal verification testing",
            "graph algorithms streaming approximation",
            "parallel computing gpu memory hierarchy",
            "information retrieval inverted index ranking"
        },
        10
    },
    {
        "artificial_intelligence", "Artificial intelligence",
        {
            "transformer neural language models attention",
            "reinforcement learning policy optimization",
            "computer vision object detection segmentation",
            "graph neural networks representation learning",
            "diffusion generative models image synthesis",
            "federated learning differential privacy",
            "causal inference representation learning",
            "multimodal vision language reasoning",
            "self supervised contrastive representation",
            "neural architecture search pruning quantization"
        },
        10
    },
    {
        "mathematics", "Mathematics",
        {
            "convex optimization gradient convergence rates",
            "algebraic topology homology manifolds cohomology",
            "stochastic differential equations martingales",
            "analytic number theory prime distribution",
            "partial differential equations elliptic regularity",
            "combinatorics extremal graph theory ramsey",
            "numerical linear algebra matrix eigenvalue",
            "functional analysis banach hilbert operators",
            "differential geometry riemannian curvature",
            "probability theory random matrix concentration"
        },
        10
    },
    {
        "physics", "Physics",
        {
            "quantum entanglement error correction qubits",
            "condensed matter topological insulators superconductivity",
            "astrophysics gravitational waves black holes",
            "fluid dynamics turbulence navier stokes",
            "statistical mechanics phase transitions spin",
            "photonics metamaterials optical waveguides",
            "plasma physics magnetic confinement tokamak",
            "high energy particle physics collider phenomenology",
            "quantum optics cavity electrodynamics",
            "cosmology dark matter cosmic microwave background"
        },
        10
    },
    {
        "electrical_engineering", "Electrical engineering",
        {
            "wireless communications mimo beamforming 5g",
            "signal processing compressed sensing sparse",
            "power electronics inverter microgrid control",
            "vlsi integrated circuit low power cmos",
            "control systems model predictive stability",
            "antenna array phased radar signal processing",
            "photovoltaic solar inverter smart grid",
            "fpga hardware acceleration digital signal",
            "semiconductor transistor mosfet gallium nitride",
            "optical fiber communication modulation coherent"
        },
        10
    },
    {
        "mechanical_engineering", "Mechanical engineering",
        {
            "computational fluid dynamics aerodynamics airfoil",
            "finite element structural mechanics composite",
            "additive manufacturing selective laser melting",
            "robotics motion planning kinematics manipulator",
            "heat transfer microchannel thermal management",
            "vibration damping aeroelasticity turbine blade",
            "tribology friction wear surface coating",
            "vehicle dynamics active suspension control",
            "fracture mechanics fatigue crack propagation",
            "acoustic metamaterials structural wave propagation"
        },
        10
    },
    {
        "biology", "Biology",
        {
            "crispr gene editing genome engineering",
            "single cell rna sequencing transcriptomics",
            "protein folding molecular dynamics structure",
            "microbiome metagenomics microbial ecology",
            "evolutionary genomics phylogenetic adaptation",
            "cell signaling autophagy mitochondrial function",
            "synthetic biology metabolic pathway engineering",
            "neurobiology synaptic plasticity neural circuits",
            "plant genetics photosynthesis stress response",
            "epigenetics chromatin methylation transcription"
        },
        10
    },
    {
        "medicine", "Medicine",
        {
            "clinical trial oncology immunotherapy biomarkers",
            "medical imaging radiology diagnostic accuracy",
            "cardiovascular disease heart failure prognosis",
            "infectious disease epidemiology vaccine efficacy",
            "alzheimer neurodegeneration cognitive biomarker",
            "diabetes mellitus glycemic insulin clinical",
            "antimicrobial resistance sepsis intensive care",
            "precision medicine genomic cancer diagnostics",
            "stroke rehabilitation neuroimaging clinical",
            "public health mental health intervention cohort"
        },
        10
    },
    {
        "chemistry", "Chemistry",
        {
            "electrocatalysis hydrogen evolution fuel cells",
            "metal organic frameworks gas adsorption catalysis",
            "lithium ion battery solid electrolyte cathode",
            "organic synthesis asymmetric catalysis palladium",
            "computational chemistry density functional theory",
            "polymer nanocomposites hydrogel membrane",
            "photocatalysis carbon dioxide reduction solar",
            "supramolecular chemistry molecular recognition",
            "perovskite solar cells photovoltaics stability",
            "spectroscopy nuclear magnetic resonance reaction"
        },
        10
    },
    {
        "environmental_science", "Environmental science",
        {
            "climate change carbon sequestration global warming",
            "wastewater treatment membrane photocatalysis",
            "air pollution particulate matter urban exposure",
            "biodiversity conservation ecosystem restoration",
            "hydrology groundwater drought watershed modeling",
            "renewable energy life cycle assessment emissions",
            "microplastics marine pollution ecotoxicology",
            "soil organic carbon sustainable agriculture",
            "wildfire aerosol atmospheric remote sensing",
            "coastal wetland blue carbon sea level"
        },
        10
    }
};

static const size_t ST_DISCIPLINE_COUNT = sizeof(ST_DISCIPLINES) / sizeof(ST_DISCIPLINES[0]);

static const char *const ST_DEFAULT_BULK_PROVIDERS[] = {
    "arxiv",
    "openalex",
    "core",
    "europe_pmc",
    "crossref"
};
static const size_t ST_DEFAULT_BULK_PROVIDER_COUNT = sizeof(ST_DEFAULT_BULK_PROVIDERS) / sizeof(ST_DEFAULT_BULK_PROVIDERS[0]);

static const StDisciplineDef *find_discipline(const char *id) {
    if (!id || !*id) return NULL;
    for (size_t i = 0; i < ST_DISCIPLINE_COUNT; i++) {
        if (strcasecmp(ST_DISCIPLINES[i].id, id) == 0 || strcasecmp(ST_DISCIPLINES[i].label, id) == 0) {
            return &ST_DISCIPLINES[i];
        }
    }
    return NULL;
}

static long long now_mono_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000LL + (long long)(ts.tv_nsec / 1000000L);
}

static void utc_iso8601(char *buf, size_t sz) {
    time_t now = time(NULL);
    struct tm tm_utc;
    gmtime_r(&now, &tm_utc);
    strftime(buf, sz, "%Y-%m-%dT%H:%M:%SZ", &tm_utc);
}

/* ============================================================================
 * 2. Active Bulk Job State & Worker Pool
 * ============================================================================ */

#define MAX_SUBJ 12
#define MAX_PROV 8
#define MAX_EVENTS 16

typedef struct {
    int query_idx;
    int page;
    bool exhausted;
} StSlotCursor;

typedef struct {
    bool active;
    bool thread_running;
    StRepository *repo;
    char job_id[64];
    char status[24]; /* running | paused | completed | cancelled | failed | interrupted */
    int target_count;
    int max_disk_mb;
    int worker_threads;

    char subjects[MAX_SUBJ][40];
    size_t subject_count;
    char providers[MAX_PROV][32];
    size_t provider_count;

    StSlotCursor cursors[MAX_SUBJ][MAX_PROV];
    int prov_consec_failures[MAX_PROV];
    bool prov_disabled[MAX_PROV];

    int discovered_count;
    int downloaded_count;
    int indexed_count;
    int failed_count;
    int duplicate_count;
    int session_indexed_start;

    char active_subject[64];
    char active_provider[32];
    char last_error[256];
    char started_at[40];
    char updated_at[40];
    long long base_elapsed_ms;
    long long session_start_ms;

    char events[MAX_EVENTS][200];
    size_t event_count;

    volatile int pause_flag;
    volatile int cancel_flag;
    pthread_t thread;
} StBulkJobState;

static pthread_mutex_t g_bulk_lock = PTHREAD_MUTEX_INITIALIZER;
static StBulkJobState g_bulk;
static unsigned int g_bulk_seq = 0;

static void bulk_push_event_locked(const char *msg) {
    if (!msg || !*msg) return;
    if (g_bulk.event_count < MAX_EVENTS) {
        snprintf(g_bulk.events[g_bulk.event_count++], sizeof(g_bulk.events[0]), "%s", msg);
    } else {
        memmove(g_bulk.events[0], g_bulk.events[1], (MAX_EVENTS - 1) * sizeof(g_bulk.events[0]));
        snprintf(g_bulk.events[MAX_EVENTS - 1], sizeof(g_bulk.events[0]), "%s", msg);
    }
}

static char *serialize_str_array(const char arr[][40], size_t cnt) {
    cJSON *a = cJSON_CreateArray();
    for (size_t i = 0; i < cnt; i++) cJSON_AddItemToArray(a, cJSON_CreateString(arr[i]));
    char *s = cJSON_PrintUnformatted(a);
    cJSON_Delete(a);
    return s;
}

static char *serialize_prov_array(const char arr[][32], size_t cnt) {
    cJSON *a = cJSON_CreateArray();
    for (size_t i = 0; i < cnt; i++) cJSON_AddItemToArray(a, cJSON_CreateString(arr[i]));
    char *s = cJSON_PrintUnformatted(a);
    cJSON_Delete(a);
    return s;
}

static char *serialize_cursors_locked(void) {
    cJSON *root = cJSON_CreateObject();
    for (size_t s = 0; s < g_bulk.subject_count; s++) {
        for (size_t p = 0; p < g_bulk.provider_count; p++) {
            char k[96];
            snprintf(k, sizeof(k), "%s:%s", g_bulk.subjects[s], g_bulk.providers[p]);
            cJSON *cell = cJSON_CreateObject();
            cJSON_AddNumberToObject(cell, "q", g_bulk.cursors[s][p].query_idx);
            cJSON_AddNumberToObject(cell, "p", g_bulk.cursors[s][p].page);
            cJSON_AddBoolToObject(cell, "e", g_bulk.cursors[s][p].exhausted);
            cJSON_AddItemToObject(root, k, cell);
        }
    }
    char *s = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    return s;
}

static void save_checkpoint_locked(void) {
    if (!g_bulk.repo || !g_bulk.job_id[0]) return;
    utc_iso8601(g_bulk.updated_at, sizeof(g_bulk.updated_at));
    long long elapsed = g_bulk.base_elapsed_ms + (g_bulk.session_start_ms > 0 ? (now_mono_ms() - g_bulk.session_start_ms) : 0);

    char *sub_j = serialize_str_array(g_bulk.subjects, g_bulk.subject_count);
    char *prv_j = serialize_prov_array(g_bulk.providers, g_bulk.provider_count);
    char *cur_j = serialize_cursors_locked();

    /* Copy fields before unlocking to call SQLite helper cleanly without lock ordering hazard */
    StRepository *repo = g_bulk.repo;
    char job_id[64], status[24], started[40], updated[40], lerr[256];
    snprintf(job_id, sizeof(job_id), "%s", g_bulk.job_id);
    snprintf(status, sizeof(status), "%s", g_bulk.status);
    snprintf(started, sizeof(started), "%s", g_bulk.started_at);
    snprintf(updated, sizeof(updated), "%s", g_bulk.updated_at);
    snprintf(lerr, sizeof(lerr), "%s", g_bulk.last_error);
    int target = g_bulk.target_count;
    int disc = g_bulk.discovered_count;
    int dl = g_bulk.downloaded_count;
    int idx = g_bulk.indexed_count;
    int fail = g_bulk.failed_count;
    int dup = g_bulk.duplicate_count;

    pthread_mutex_unlock(&g_bulk_lock);
    st_repo_bulk_job_save(
        repo, job_id, status, target, sub_j, prv_j,
        disc, dl, idx, fail, dup, cur_j, started, updated, elapsed, lerr[0] ? lerr : NULL
    );
    pthread_mutex_lock(&g_bulk_lock);

    free(sub_j);
    free(prv_j);
    free(cur_j);
}

/* Compute canonical deduplication key for a candidate so it is never downloaded twice */
static void compute_candidate_seen_key(const StDiscoveredPaper *p, char *out_hex) {
    char raw[512] = {0};
    if (p->doi && p->doi[0]) {
        char nd[256];
        st_normalize_doi(p->doi, nd, sizeof(nd));
        snprintf(raw, sizeof(raw), "doi:%s", nd);
    } else if (p->arxiv_id && p->arxiv_id[0]) {
        snprintf(raw, sizeof(raw), "arxiv:%s", p->arxiv_id);
    } else if (p->pmcid && p->pmcid[0]) {
        snprintf(raw, sizeof(raw), "pmcid:%s", p->pmcid);
    } else if (p->openalex_id && p->openalex_id[0]) {
        snprintf(raw, sizeof(raw), "oa:%s", p->openalex_id);
    } else if (p->core_id && p->core_id[0]) {
        snprintf(raw, sizeof(raw), "core:%s", p->core_id);
    } else if (p->pdf_url && p->pdf_url[0]) {
        snprintf(raw, sizeof(raw), "url:%s", p->pdf_url);
    } else {
        snprintf(raw, sizeof(raw), "title:%s:%d", p->title ? p->title : "", p->year);
    }
    st_sha256_hex(raw, strlen(raw), out_hex);
}

/* --- Parallel Batch Download/Parse/Index Worker Pool --- */

typedef struct {
    StRepository *repo;
    StDiscoveredPaper *items;
    size_t item_count;
    char subject[40];
    int max_disk_mb;
    pthread_mutex_t queue_lock;
    size_t next_idx;
    volatile int *stop_flag;
    int target_remaining;
    int batch_downloaded;
    int batch_indexed;
    int batch_failed;
    int batch_duplicates;
    bool disk_full;
} StBatchWork;

static void *batch_worker_fn(void *arg) {
    StBatchWork *bw = (StBatchWork *)arg;

    for (;;) {
        pthread_mutex_lock(&bw->queue_lock);
        if (g_bulk.pause_flag || g_bulk.cancel_flag ||
            (bw->stop_flag && *bw->stop_flag) || bw->disk_full ||
            bw->batch_indexed >= bw->target_remaining || bw->next_idx >= bw->item_count) {
            pthread_mutex_unlock(&bw->queue_lock);
            break;
        }
        size_t my_idx = bw->next_idx++;
        pthread_mutex_unlock(&bw->queue_lock);

        const StDiscoveredPaper *cand = &bw->items[my_idx];
        char seen_key[65];
        compute_candidate_seen_key(cand, seen_key);

        if (st_repo_bulk_seen_exists(bw->repo, seen_key)) {
            pthread_mutex_lock(&bw->queue_lock);
            bw->batch_duplicates++;
            pthread_mutex_unlock(&bw->queue_lock);
            pthread_mutex_lock(&g_bulk_lock);
            g_bulk.duplicate_count++;
            pthread_mutex_unlock(&g_bulk_lock);
            continue;
        }

        /* Skip non-full-text records immediately without counting as indexed */
        if (!cand->pdf_url && !cand->arxiv_id && !cand->fulltext_xml_url && !cand->inline_full_text) {
            st_repo_bulk_seen_mark(bw->repo, seen_key, cand->provider, "unavailable");
            pthread_mutex_lock(&bw->queue_lock);
            bw->batch_failed++;
            pthread_mutex_unlock(&bw->queue_lock);
            pthread_mutex_lock(&g_bulk_lock);
            g_bulk.failed_count++;
            pthread_mutex_unlock(&g_bulk_lock);
            continue;
        }

        StRetrieveOutcome ro;
        int rc = st_retrieve_and_index_paper_ex(
            bw->repo,
            cand,
            bw->subject,
            bw->max_disk_mb,
            false, /* keep_raw_file=false: canonical full_text persisted in SQLite for lean storage */
            150,   /* require >= 150 extracted words to guarantee genuine full text */
            16,    /* per-download timeout seconds */
            bw->stop_flag,
            &ro
        );

        if (ro.cancelled) {
            /* Do NOT mark seen if cancelled mid-flight so resume retries it cleanly */
            break;
        }

        pthread_mutex_lock(&bw->queue_lock);
        if (rc == 0 && ro.success) {
            if (ro.was_already_indexed) {
                bw->batch_duplicates++;
                pthread_mutex_unlock(&bw->queue_lock);
                st_repo_bulk_seen_mark(bw->repo, seen_key, cand->provider, "duplicate");
                pthread_mutex_lock(&g_bulk_lock);
                g_bulk.duplicate_count++;
                pthread_mutex_unlock(&g_bulk_lock);
            } else {
                bw->batch_downloaded++;
                bw->batch_indexed++;
                pthread_mutex_unlock(&bw->queue_lock);
                st_repo_bulk_seen_mark(bw->repo, seen_key, cand->provider, "indexed");

                pthread_mutex_lock(&g_bulk_lock);
                g_bulk.downloaded_count++;
                g_bulk.indexed_count++;
                char ev[200];
                snprintf(ev, sizeof(ev), "[%s/%s] Indexed (%zu words): %.95s",
                         bw->subject, cand->provider ? cand->provider : "oa",
                         ro.extracted_tokens, cand->title ? cand->title : "Paper");
                bulk_push_event_locked(ev);
                pthread_mutex_unlock(&g_bulk_lock);
            }
        } else {
            bw->batch_failed++;
            if (strstr(ro.message, "disk budget") != NULL) {
                bw->disk_full = true;
            }
            pthread_mutex_unlock(&bw->queue_lock);
            st_repo_bulk_seen_mark(bw->repo, seen_key, cand->provider,
                                   ro.full_text_unavailable ? "unavailable" : "failed");
            pthread_mutex_lock(&g_bulk_lock);
            g_bulk.failed_count++;
            pthread_mutex_unlock(&g_bulk_lock);
        }
    }
    return NULL;
}

static bool should_stop_bulk(void) {
    return g_bulk.pause_flag != 0 || g_bulk.cancel_flag != 0;
}

static void *bulk_coordinator_thread(void *arg) {
    (void)arg;
    volatile int local_stop = 0;

    pthread_mutex_lock(&g_bulk_lock);
    snprintf(g_bulk.status, sizeof(g_bulk.status), "running");
    g_bulk.session_start_ms = now_mono_ms();
    g_bulk.session_indexed_start = g_bulk.indexed_count;
    save_checkpoint_locked();

    StRepository *repo = g_bulk.repo;
    int target = g_bulk.target_count;
    int max_disk_mb = g_bulk.max_disk_mb;
    int workers = g_bulk.worker_threads;
    if (workers < 1) workers = 1;
    if (workers > 6) workers = 6;
    size_t n_subj = g_bulk.subject_count;
    size_t n_prov = g_bulk.provider_count;
    pthread_mutex_unlock(&g_bulk_lock);

    size_t round_cursor = 0;
    size_t total_slots = n_subj * n_prov;
    int empty_rounds = 0;

    while (true) {
        pthread_mutex_lock(&g_bulk_lock);
        if (should_stop_bulk() || g_bulk.indexed_count >= target) {
            pthread_mutex_unlock(&g_bulk_lock);
            break;
        }

        /* Find next non-exhausted (subject, provider) slot in balanced round-robin order */
        bool found_slot = false;
        size_t s_idx = 0, p_idx = 0;
        for (size_t step = 0; step < total_slots; step++) {
            size_t slot = (round_cursor + step) % total_slots;
            /* Outer cycle across providers, inner across subjects for maximum diversity */
            size_t s = slot % n_subj;
            size_t p = (slot / n_subj) % n_prov;
            if (!g_bulk.prov_disabled[p] && !g_bulk.cursors[s][p].exhausted) {
                s_idx = s;
                p_idx = p;
                round_cursor = (slot + 1) % total_slots;
                found_slot = true;
                break;
            }
        }

        if (!found_slot) {
            snprintf(g_bulk.last_error, sizeof(g_bulk.last_error),
                     "All selected providers and subject queries were exhausted or unreachable.");
            bulk_push_event_locked(g_bulk.last_error);
            pthread_mutex_unlock(&g_bulk_lock);
            break;
        }

        const StDisciplineDef *disc = find_discipline(g_bulk.subjects[s_idx]);
        if (!disc) {
            g_bulk.cursors[s_idx][p_idx].exhausted = true;
            pthread_mutex_unlock(&g_bulk_lock);
            continue;
        }

        StSlotCursor cur = g_bulk.cursors[s_idx][p_idx];
        if ((size_t)cur.query_idx >= disc->query_count) {
            g_bulk.cursors[s_idx][p_idx].exhausted = true;
            pthread_mutex_unlock(&g_bulk_lock);
            continue;
        }
        if (cur.page < 1) cur.page = 1;

        const char *qstr = disc->queries[cur.query_idx];
        char subj_id[40], prov_id[32];
        snprintf(subj_id, sizeof(subj_id), "%s", g_bulk.subjects[s_idx]);
        snprintf(prov_id, sizeof(prov_id), "%s", g_bulk.providers[p_idx]);
        snprintf(g_bulk.active_subject, sizeof(g_bulk.active_subject), "%s", disc->label);
        snprintf(g_bulk.active_provider, sizeof(g_bulk.active_provider), "%s", prov_id);
        int remaining_needed = target - g_bulk.indexed_count;
        pthread_mutex_unlock(&g_bulk_lock);

        /* Query provider for a batch of open-access candidates */
        StSearchRequest sreq;
        memset(&sreq, 0, sizeof(sreq));
        sreq.query = qstr;
        sreq.field = "all";
        sreq.provider = prov_id;
        sreq.sort = "relevance";
        sreq.open_access_only = true;
        sreq.page = cur.page;
        sreq.per_page = (strcmp(prov_id, "arxiv") == 0) ? 20 : 25;
        sreq.timeout_sec = (strcmp(prov_id, "europe_pmc") == 0) ? 8 : 15;

        /* Shared stop flag reflecting pause or cancel */
        local_stop = (g_bulk.pause_flag || g_bulk.cancel_flag) ? 1 : 0;
        StSearchResponse sr;
        int src = st_academic_search(repo, &sreq, &local_stop, &sr);

        /* Advance cursor for this (subject, provider) */
        pthread_mutex_lock(&g_bulk_lock);
        if (src != 0 || sr.incomplete) {
            g_bulk.prov_consec_failures[p_idx]++;
            if (sr.warnings_count > 0) {
                char ev[200];
                snprintf(ev, sizeof(ev), "Provider warning (%s): %.140s", prov_id, sr.warnings[0]);
                bulk_push_event_locked(ev);
            }
            if (g_bulk.prov_consec_failures[p_idx] >= 3) {
                g_bulk.prov_disabled[p_idx] = true;
                char ev[200];
                snprintf(ev, sizeof(ev), "Provider '%s' disabled after 3 consecutive failures/timeouts; continuing with remaining providers.", prov_id);
                bulk_push_event_locked(ev);
            }
        } else {
            g_bulk.prov_consec_failures[p_idx] = 0;
        }

        /* Advance page or move to next sub-query */
        if (sr.count == 0 || cur.page >= 8) {
            g_bulk.cursors[s_idx][p_idx].query_idx = cur.query_idx + 1;
            g_bulk.cursors[s_idx][p_idx].page = 1;
            if ((size_t)(cur.query_idx + 1) >= disc->query_count) {
                g_bulk.cursors[s_idx][p_idx].exhausted = true;
            }
        } else {
            g_bulk.cursors[s_idx][p_idx].page = cur.page + 1;
        }
        g_bulk.discovered_count += (int)sr.count;
        pthread_mutex_unlock(&g_bulk_lock);

        if (sr.count == 0) {
            st_search_response_free(&sr);
            empty_rounds++;
            if (empty_rounds > (int)total_slots * 4) break;
            continue;
        }
        empty_rounds = 0;

        /* Filter out already-indexed candidates before launching worker pool */
        size_t cand_count = sr.count;
        StDiscoveredPaper *cands = sr.papers;
        sr.papers = NULL;
        sr.count = 0;
        st_search_response_free(&sr);

        /* Run bounded parallel download + extract + incremental index workers */
        StBatchWork bw;
        memset(&bw, 0, sizeof(bw));
        bw.repo = repo;
        bw.items = cands;
        bw.item_count = cand_count;
        snprintf(bw.subject, sizeof(bw.subject), "%s", subj_id);
        bw.max_disk_mb = max_disk_mb;
        pthread_mutex_init(&bw.queue_lock, NULL);
        bw.target_remaining = remaining_needed;
        /* Point worker stop_flag at cancel_flag (and poll pause_flag via local bridge) */
        bw.stop_flag = &g_bulk.cancel_flag;

        int n_threads = workers;
        if ((size_t)n_threads > cand_count) n_threads = (int)cand_count;
        if (n_threads > remaining_needed && remaining_needed > 0) n_threads = remaining_needed;
        if (n_threads < 1) n_threads = 1;

        /* If pause_flag is set, use pause_flag as stop signal too */
        if (g_bulk.pause_flag) bw.stop_flag = &g_bulk.pause_flag;

        pthread_t tids[6];
        for (int t = 0; t < n_threads; t++) {
            pthread_create(&tids[t], NULL, batch_worker_fn, &bw);
        }
        for (int t = 0; t < n_threads; t++) {
            pthread_join(tids[t], NULL);
        }
        pthread_mutex_destroy(&bw.queue_lock);

        for (size_t i = 0; i < cand_count; i++) st_discovered_paper_free(&cands[i]);
        free(cands);

        pthread_mutex_lock(&g_bulk_lock);
        if (bw.disk_full) {
            snprintf(g_bulk.last_error, sizeof(g_bulk.last_error),
                     "Stopped: local storage reached configured limit (%d MB).", max_disk_mb);
            bulk_push_event_locked(g_bulk.last_error);
            save_checkpoint_locked();
            pthread_mutex_unlock(&g_bulk_lock);
            break;
        }
        save_checkpoint_locked();
        pthread_mutex_unlock(&g_bulk_lock);
    }

    pthread_mutex_lock(&g_bulk_lock);
    g_bulk.base_elapsed_ms += (g_bulk.session_start_ms > 0 ? (now_mono_ms() - g_bulk.session_start_ms) : 0);
    g_bulk.session_start_ms = 0;
    if (g_bulk.cancel_flag) {
        snprintf(g_bulk.status, sizeof(g_bulk.status), "cancelled");
        bulk_push_event_locked("Bulk import cancelled by user (already indexed papers preserved).");
    } else if (g_bulk.pause_flag) {
        snprintf(g_bulk.status, sizeof(g_bulk.status), "paused");
        bulk_push_event_locked("Bulk import paused and checkpoint saved to SQLite.");
    } else if (g_bulk.indexed_count >= g_bulk.target_count) {
        snprintf(g_bulk.status, sizeof(g_bulk.status), "completed");
        char ev[200];
        snprintf(ev, sizeof(ev), "Bulk import completed: %d genuine full-text papers indexed.", g_bulk.indexed_count);
        bulk_push_event_locked(ev);
    } else {
        snprintf(g_bulk.status, sizeof(g_bulk.status), "paused");
    }
    save_checkpoint_locked();
    g_bulk.thread_running = false;
    pthread_mutex_unlock(&g_bulk_lock);
    return NULL;
}

/* ============================================================================
 * 3. Public Control & Status API
 * ============================================================================ */

cJSON *st_bulk_import_meta_json(StRepository *repo) {
    cJSON *root = cJSON_CreateObject();

    cJSON *targets = cJSON_AddArrayToObject(root, "preset_targets");
    const int presets[] = { 100, 500, 1000, 5000, 10000 };
    for (size_t i = 0; i < 5; i++) cJSON_AddItemToArray(targets, cJSON_CreateNumber(presets[i]));

    cJSON *subjs = cJSON_AddArrayToObject(root, "subjects");
    for (size_t i = 0; i < ST_DISCIPLINE_COUNT; i++) {
        cJSON *s = cJSON_CreateObject();
        cJSON_AddStringToObject(s, "id", ST_DISCIPLINES[i].id);
        cJSON_AddStringToObject(s, "label", ST_DISCIPLINES[i].label);
        cJSON_AddItemToArray(subjs, s);
    }

    cJSON *pinfo = st_academic_providers_status_json();
    cJSON *provs = cJSON_DetachItemFromObjectCaseSensitive(pinfo, "providers");
    cJSON_AddItemToObject(root, "providers", provs ? provs : cJSON_CreateArray());
    cJSON_Delete(pinfo);

    if (repo) {
        StStorageStats ss;
        if (st_repo_get_storage_stats(repo, &ss) == 0) {
            cJSON *st = cJSON_AddObjectToObject(root, "storage");
            cJSON_AddNumberToObject(st, "db_size_bytes", (double)ss.db_size_bytes);
            cJSON_AddNumberToObject(st, "papers_dir_bytes", (double)ss.papers_dir_bytes);
            cJSON_AddNumberToObject(st, "total_storage_bytes", (double)ss.total_storage_bytes);
            cJSON_AddNumberToObject(st, "lru_cached_docs", (double)ss.lru_cached_docs);
            cJSON_AddNumberToObject(st, "lru_cap", (double)ss.lru_cap);
            cJSON_AddNumberToObject(st, "process_rss_kb", (double)ss.process_rss_kb);
        }
    }
    return root;
}

int st_bulk_import_start(
    StRepository *repo,
    const StBulkImportOptions *opts,
    char *out_job_id,
    size_t out_job_id_sz,
    char *err_buf,
    size_t err_sz
) {
    if (!repo || !opts) return -1;
    if (opts->target_count < 1 || opts->target_count > 10000) {
        if (err_buf && err_sz > 0) snprintf(err_buf, err_sz, "Target paper count must be between 1 and 10,000.");
        return -1;
    }

    StOnlineConfig cfg;
    st_load_online_config(&cfg);

    pthread_mutex_lock(&g_bulk_lock);
    if (g_bulk.thread_running) {
        pthread_mutex_unlock(&g_bulk_lock);
        if (err_buf && err_sz > 0) snprintf(err_buf, err_sz, "A bulk import job is already running. Pause or cancel it first.");
        return -1;
    }

    memset(&g_bulk, 0, sizeof(g_bulk));
    g_bulk.active = true;
    g_bulk.repo = repo;
    g_bulk.target_count = opts->target_count;
    g_bulk.max_disk_mb = opts->max_disk_mb > 0 ? opts->max_disk_mb : cfg.bulk_max_disk_mb;
    g_bulk.worker_threads = opts->worker_threads > 0 ? opts->worker_threads : cfg.bulk_workers;

    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    uint64_t r = ((uint64_t)ts.tv_sec << 16) ^ (uint64_t)ts.tv_nsec ^ (++g_bulk_seq);
    snprintf(g_bulk.job_id, sizeof(g_bulk.job_id), "bulk_%012" PRIx64, r & UINT64_C(0xFFFFFFFFFFFF));
    snprintf(g_bulk.status, sizeof(g_bulk.status), "running");
    utc_iso8601(g_bulk.started_at, sizeof(g_bulk.started_at));
    snprintf(g_bulk.updated_at, sizeof(g_bulk.updated_at), "%s", g_bulk.started_at);

    /* Populate subjects */
    if (opts->subjects && opts->subject_count > 0) {
        for (size_t i = 0; i < opts->subject_count && g_bulk.subject_count < MAX_SUBJ; i++) {
            const StDisciplineDef *d = find_discipline(opts->subjects[i]);
            if (d) snprintf(g_bulk.subjects[g_bulk.subject_count++], 40, "%s", d->id);
        }
    }
    if (g_bulk.subject_count == 0) {
        for (size_t i = 0; i < ST_DISCIPLINE_COUNT && g_bulk.subject_count < MAX_SUBJ; i++) {
            snprintf(g_bulk.subjects[g_bulk.subject_count++], 40, "%s", ST_DISCIPLINES[i].id);
        }
    }

    /* Populate providers */
    if (opts->providers && opts->provider_count > 0) {
        for (size_t i = 0; i < opts->provider_count && g_bulk.provider_count < MAX_PROV; i++) {
            const char *p = opts->providers[i];
            if (p && (strcmp(p, "openalex") == 0 || strcmp(p, "arxiv") == 0 ||
                      strcmp(p, "core") == 0 || strcmp(p, "europe_pmc") == 0 ||
                      strcmp(p, "crossref") == 0 || strcmp(p, "semantic_scholar") == 0)) {
                snprintf(g_bulk.providers[g_bulk.provider_count++], 32, "%s", p);
            }
        }
    }
    if (g_bulk.provider_count == 0) {
        for (size_t i = 0; i < ST_DEFAULT_BULK_PROVIDER_COUNT; i++) {
            snprintf(g_bulk.providers[g_bulk.provider_count++], 32, "%s", ST_DEFAULT_BULK_PROVIDERS[i]);
        }
    }

    for (size_t s = 0; s < g_bulk.subject_count; s++) {
        for (size_t p = 0; p < g_bulk.provider_count; p++) {
            g_bulk.cursors[s][p].query_idx = 0;
            g_bulk.cursors[s][p].page = 1;
            g_bulk.cursors[s][p].exhausted = false;
        }
    }

    char ev[200];
    snprintf(ev, sizeof(ev), "Started bulk import target=%d across %zu subjects and %zu providers.",
             g_bulk.target_count, g_bulk.subject_count, g_bulk.provider_count);
    bulk_push_event_locked(ev);
    g_bulk.thread_running = true;

    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    int prc = pthread_create(&g_bulk.thread, &attr, bulk_coordinator_thread, NULL);
    pthread_attr_destroy(&attr);

    if (prc != 0) {
        g_bulk.thread_running = false;
        g_bulk.active = false;
        pthread_mutex_unlock(&g_bulk_lock);
        if (err_buf && err_sz > 0) snprintf(err_buf, err_sz, "Failed spawning bulk importer thread.");
        return -1;
    }

    if (out_job_id && out_job_id_sz > 0) snprintf(out_job_id, out_job_id_sz, "%s", g_bulk.job_id);
    pthread_mutex_unlock(&g_bulk_lock);
    return 0;
}

int st_bulk_import_pause(StRepository *repo, const char *job_id, char *err_buf, size_t err_sz) {
    (void)repo;
    pthread_mutex_lock(&g_bulk_lock);
    if (!g_bulk.thread_running) {
        pthread_mutex_unlock(&g_bulk_lock);
        if (err_buf && err_sz > 0) snprintf(err_buf, err_sz, "No bulk import job is currently running.");
        return -1;
    }
    if (job_id && *job_id && strcmp(g_bulk.job_id, job_id) != 0) {
        pthread_mutex_unlock(&g_bulk_lock);
        if (err_buf && err_sz > 0) snprintf(err_buf, err_sz, "Specified bulk job is not active.");
        return -1;
    }
    g_bulk.pause_flag = 1;
    bulk_push_event_locked("Pause requested — finishing in-flight downloads and saving checkpoint...");
    pthread_mutex_unlock(&g_bulk_lock);
    return 0;
}

int st_bulk_import_cancel(StRepository *repo, const char *job_id, char *err_buf, size_t err_sz) {
    pthread_mutex_lock(&g_bulk_lock);
    if (g_bulk.thread_running && (!job_id || !*job_id || strcmp(g_bulk.job_id, job_id) == 0)) {
        g_bulk.cancel_flag = 1;
        bulk_push_event_locked("Cancellation requested...");
        pthread_mutex_unlock(&g_bulk_lock);
        return 0;
    }
    pthread_mutex_unlock(&g_bulk_lock);

    /* If paused/interrupted in SQLite, mark cancelled directly */
    if (repo && job_id && *job_id) {
        cJSON *saved = st_repo_bulk_job_load_json(repo, job_id);
        if (saved) {
            char now_s[40];
            utc_iso8601(now_s, sizeof(now_s));
            char *sub = cJSON_PrintUnformatted(cJSON_GetObjectItemCaseSensitive(saved, "subjects"));
            char *prv = cJSON_PrintUnformatted(cJSON_GetObjectItemCaseSensitive(saved, "providers"));
            char *cur = cJSON_PrintUnformatted(cJSON_GetObjectItemCaseSensitive(saved, "cursor"));
            st_repo_bulk_job_save(
                repo, job_id, "cancelled",
                cJSON_GetObjectItemCaseSensitive(saved, "target_count")->valueint,
                sub, prv,
                cJSON_GetObjectItemCaseSensitive(saved, "discovered_count")->valueint,
                cJSON_GetObjectItemCaseSensitive(saved, "downloaded_count")->valueint,
                cJSON_GetObjectItemCaseSensitive(saved, "indexed_count")->valueint,
                cJSON_GetObjectItemCaseSensitive(saved, "failed_count")->valueint,
                cJSON_GetObjectItemCaseSensitive(saved, "duplicate_count")->valueint,
                cur,
                cJSON_GetObjectItemCaseSensitive(saved, "started_at")->valuestring,
                now_s,
                (long long)cJSON_GetObjectItemCaseSensitive(saved, "elapsed_ms")->valuedouble,
                "Cancelled by user."
            );
            free(sub); free(prv); free(cur);
            cJSON_Delete(saved);
            return 0;
        }
    }
    if (err_buf && err_sz > 0) snprintf(err_buf, err_sz, "Bulk import job not found.");
    return -1;
}

int st_bulk_import_resume(StRepository *repo, const char *job_id, char *err_buf, size_t err_sz) {
    if (!repo) return -1;
    pthread_mutex_lock(&g_bulk_lock);
    if (g_bulk.thread_running) {
        pthread_mutex_unlock(&g_bulk_lock);
        if (err_buf && err_sz > 0) snprintf(err_buf, err_sz, "A bulk import job is already running.");
        return -1;
    }
    pthread_mutex_unlock(&g_bulk_lock);

    char target_jid[64] = {0};
    if (job_id && *job_id) {
        snprintf(target_jid, sizeof(target_jid), "%s", job_id);
    } else {
        /* Find most recent paused/interrupted job automatically */
        cJSON *jobs = st_repo_bulk_jobs_list_json(repo, 10);
        int n = cJSON_GetArraySize(jobs);
        for (int i = 0; i < n; i++) {
            const cJSON *j = cJSON_GetArrayItem(jobs, i);
            const cJSON *st = cJSON_GetObjectItemCaseSensitive(j, "status");
            const cJSON *jid = cJSON_GetObjectItemCaseSensitive(j, "job_id");
            if (cJSON_IsString(st) && cJSON_IsString(jid) &&
                (strcmp(st->valuestring, "paused") == 0 || strcmp(st->valuestring, "interrupted") == 0)) {
                snprintf(target_jid, sizeof(target_jid), "%s", jid->valuestring);
                break;
            }
        }
        cJSON_Delete(jobs);
    }

    if (!target_jid[0]) {
        if (err_buf && err_sz > 0) snprintf(err_buf, err_sz, "No paused or interrupted bulk import job found to resume.");
        return -1;
    }

    cJSON *saved = st_repo_bulk_job_load_json(repo, target_jid);
    if (!saved) {
        if (err_buf && err_sz > 0) snprintf(err_buf, err_sz, "Bulk import checkpoint not found.");
        return -1;
    }

    StOnlineConfig cfg;
    st_load_online_config(&cfg);

    pthread_mutex_lock(&g_bulk_lock);
    memset(&g_bulk, 0, sizeof(g_bulk));
    g_bulk.active = true;
    g_bulk.repo = repo;
    snprintf(g_bulk.job_id, sizeof(g_bulk.job_id), "%s", target_jid);
    snprintf(g_bulk.status, sizeof(g_bulk.status), "running");
    g_bulk.target_count = cJSON_GetObjectItemCaseSensitive(saved, "target_count")->valueint;
    g_bulk.max_disk_mb = cfg.bulk_max_disk_mb;
    g_bulk.worker_threads = cfg.bulk_workers;
    g_bulk.discovered_count = cJSON_GetObjectItemCaseSensitive(saved, "discovered_count")->valueint;
    g_bulk.downloaded_count = cJSON_GetObjectItemCaseSensitive(saved, "downloaded_count")->valueint;
    g_bulk.indexed_count = cJSON_GetObjectItemCaseSensitive(saved, "indexed_count")->valueint;
    g_bulk.failed_count = cJSON_GetObjectItemCaseSensitive(saved, "failed_count")->valueint;
    g_bulk.duplicate_count = cJSON_GetObjectItemCaseSensitive(saved, "duplicate_count")->valueint;
    g_bulk.base_elapsed_ms = (long long)cJSON_GetObjectItemCaseSensitive(saved, "elapsed_ms")->valuedouble;
    const cJSON *sa = cJSON_GetObjectItemCaseSensitive(saved, "started_at");
    snprintf(g_bulk.started_at, sizeof(g_bulk.started_at), "%s", cJSON_IsString(sa) ? sa->valuestring : "");

    const cJSON *sarr = cJSON_GetObjectItemCaseSensitive(saved, "subjects");
    if (cJSON_IsArray(sarr)) {
        int sn = cJSON_GetArraySize(sarr);
        for (int i = 0; i < sn && g_bulk.subject_count < MAX_SUBJ; i++) {
            const cJSON *it = cJSON_GetArrayItem(sarr, i);
            if (cJSON_IsString(it)) snprintf(g_bulk.subjects[g_bulk.subject_count++], 40, "%s", it->valuestring);
        }
    }
    const cJSON *parr = cJSON_GetObjectItemCaseSensitive(saved, "providers");
    if (cJSON_IsArray(parr)) {
        int pn = cJSON_GetArraySize(parr);
        for (int i = 0; i < pn && g_bulk.provider_count < MAX_PROV; i++) {
            const cJSON *it = cJSON_GetArrayItem(parr, i);
            if (cJSON_IsString(it)) snprintf(g_bulk.providers[g_bulk.provider_count++], 32, "%s", it->valuestring);
        }
    }

    const cJSON *cur_obj = cJSON_GetObjectItemCaseSensitive(saved, "cursor");
    for (size_t s = 0; s < g_bulk.subject_count; s++) {
        for (size_t p = 0; p < g_bulk.provider_count; p++) {
            g_bulk.cursors[s][p].query_idx = 0;
            g_bulk.cursors[s][p].page = 1;
            g_bulk.cursors[s][p].exhausted = false;
            if (cJSON_IsObject(cur_obj)) {
                char k[96];
                snprintf(k, sizeof(k), "%s:%s", g_bulk.subjects[s], g_bulk.providers[p]);
                const cJSON *cell = cJSON_GetObjectItemCaseSensitive(cur_obj, k);
                if (cJSON_IsObject(cell)) {
                    const cJSON *q = cJSON_GetObjectItemCaseSensitive(cell, "q");
                    const cJSON *pg = cJSON_GetObjectItemCaseSensitive(cell, "p");
                    const cJSON *ex = cJSON_GetObjectItemCaseSensitive(cell, "e");
                    if (cJSON_IsNumber(q)) g_bulk.cursors[s][p].query_idx = q->valueint;
                    if (cJSON_IsNumber(pg)) g_bulk.cursors[s][p].page = pg->valueint;
                    if (cJSON_IsBool(ex)) g_bulk.cursors[s][p].exhausted = cJSON_IsTrue(ex);
                }
            }
        }
    }
    cJSON_Delete(saved);

    char ev[200];
    snprintf(ev, sizeof(ev), "Resumed bulk import '%s' from checkpoint (%d / %d indexed).",
             g_bulk.job_id, g_bulk.indexed_count, g_bulk.target_count);
    bulk_push_event_locked(ev);
    g_bulk.thread_running = true;

    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    int prc = pthread_create(&g_bulk.thread, &attr, bulk_coordinator_thread, NULL);
    pthread_attr_destroy(&attr);
    if (prc != 0) {
        g_bulk.thread_running = false;
        pthread_mutex_unlock(&g_bulk_lock);
        if (err_buf && err_sz > 0) snprintf(err_buf, err_sz, "Failed spawning resumed bulk importer thread.");
        return -1;
    }

    pthread_mutex_unlock(&g_bulk_lock);
    return 0;
}

cJSON *st_bulk_import_status_json(StRepository *repo, const char *job_id) {
    cJSON *root = cJSON_CreateObject();

    /* Attach live repository & storage metrics */
    if (repo) {
        StRepoStats rstats;
        if (st_repo_get_stats(repo, &rstats) == 0) {
            cJSON_AddItemToObject(root, "repo_stats", st_repo_stats_to_json(&rstats));
        }
        StStorageStats sstats;
        if (st_repo_get_storage_stats(repo, &sstats) == 0) {
            cJSON *st = cJSON_AddObjectToObject(root, "storage");
            cJSON_AddNumberToObject(st, "db_size_bytes", (double)sstats.db_size_bytes);
            cJSON_AddNumberToObject(st, "papers_dir_bytes", (double)sstats.papers_dir_bytes);
            cJSON_AddNumberToObject(st, "total_storage_bytes", (double)sstats.total_storage_bytes);
            cJSON_AddNumberToObject(st, "lru_cached_docs", (double)sstats.lru_cached_docs);
            cJSON_AddNumberToObject(st, "lru_cap", (double)sstats.lru_cap);
            cJSON_AddNumberToObject(st, "process_rss_kb", (double)sstats.process_rss_kb);
        }
    }

    pthread_mutex_lock(&g_bulk_lock);
    if (g_bulk.active && (!job_id || !*job_id || strcmp(g_bulk.job_id, job_id) == 0)) {
        cJSON *j = cJSON_AddObjectToObject(root, "job");
        cJSON_AddStringToObject(j, "job_id", g_bulk.job_id);
        cJSON_AddStringToObject(j, "status", g_bulk.status);
        cJSON_AddBoolToObject(j, "running", g_bulk.thread_running);
        cJSON_AddNumberToObject(j, "target_count", g_bulk.target_count);
        cJSON_AddNumberToObject(j, "discovered_count", g_bulk.discovered_count);
        cJSON_AddNumberToObject(j, "downloaded_count", g_bulk.downloaded_count);
        cJSON_AddNumberToObject(j, "indexed_count", g_bulk.indexed_count);
        cJSON_AddNumberToObject(j, "failed_count", g_bulk.failed_count);
        cJSON_AddNumberToObject(j, "duplicate_count", g_bulk.duplicate_count);
        cJSON_AddStringToObject(j, "active_subject", g_bulk.active_subject);
        cJSON_AddStringToObject(j, "active_provider", g_bulk.active_provider);
        cJSON_AddStringToObject(j, "started_at", g_bulk.started_at);
        cJSON_AddStringToObject(j, "updated_at", g_bulk.updated_at);
        if (g_bulk.last_error[0]) cJSON_AddStringToObject(j, "last_error", g_bulk.last_error);
        else cJSON_AddNullToObject(j, "last_error");

        long long elapsed_ms = g_bulk.base_elapsed_ms +
                               (g_bulk.session_start_ms > 0 ? (now_mono_ms() - g_bulk.session_start_ms) : 0);
        cJSON_AddNumberToObject(j, "elapsed_ms", (double)elapsed_ms);

        double ppm = 0.0;
        double eta_sec = -1.0;
        if (elapsed_ms > 2000 && g_bulk.indexed_count > 0) {
            ppm = ((double)g_bulk.indexed_count / ((double)elapsed_ms / 60000.0));
            int rem = g_bulk.target_count - g_bulk.indexed_count;
            if (rem > 0 && ppm > 0.01) {
                eta_sec = ((double)rem / ppm) * 60.0;
            } else if (rem <= 0) {
                eta_sec = 0.0;
            }
        }
        cJSON_AddNumberToObject(j, "throughput_papers_per_min", floor(ppm * 100.0 + 0.5) / 100.0);
        if (eta_sec >= 0.0) cJSON_AddNumberToObject(j, "eta_seconds", floor(eta_sec + 0.5));
        else cJSON_AddNullToObject(j, "eta_seconds");

        cJSON *subjs = cJSON_AddArrayToObject(j, "subjects");
        for (size_t i = 0; i < g_bulk.subject_count; i++) cJSON_AddItemToArray(subjs, cJSON_CreateString(g_bulk.subjects[i]));
        cJSON *provs = cJSON_AddArrayToObject(j, "providers");
        for (size_t i = 0; i < g_bulk.provider_count; i++) cJSON_AddItemToArray(provs, cJSON_CreateString(g_bulk.providers[i]));

        cJSON *evs = cJSON_AddArrayToObject(j, "recent_events");
        for (size_t i = 0; i < g_bulk.event_count; i++) cJSON_AddItemToArray(evs, cJSON_CreateString(g_bulk.events[i]));
        pthread_mutex_unlock(&g_bulk_lock);
        return root;
    }
    pthread_mutex_unlock(&g_bulk_lock);

    /* Fallback to most recent persisted job from SQLite (automatic recovery after restart) */
    if (repo) {
        cJSON *saved = NULL;
        if (job_id && *job_id) {
            saved = st_repo_bulk_job_load_json(repo, job_id);
        } else {
            cJSON *list = st_repo_bulk_jobs_list_json(repo, 1);
            if (cJSON_GetArraySize(list) > 0) {
                saved = cJSON_DetachItemFromArray(list, 0);
            }
            cJSON_Delete(list);
        }
        if (saved) {
            cJSON_AddBoolToObject(saved, "running", false);
            cJSON_AddItemToObject(root, "job", saved);
            return root;
        }
    }

    cJSON_AddNullToObject(root, "job");
    return root;
}

int st_bulk_import_run_cli(
    StRepository *repo,
    const StBulkImportOptions *opts,
    const char *resume_job_id,
    int print_progress
) {
    char jid[64] = {0};
    char err[256] = {0};
    int rc = 0;
    if (resume_job_id && *resume_job_id) {
        rc = st_bulk_import_resume(repo, resume_job_id, err, sizeof(err));
        snprintf(jid, sizeof(jid), "%s", resume_job_id);
    } else {
        rc = st_bulk_import_start(repo, opts, jid, sizeof(jid), err, sizeof(err));
    }
    if (rc != 0) {
        fprintf(stderr, "Bulk import error: %s\n", err);
        return -1;
    }

    if (print_progress) {
        printf("Started bulk import job %s...\n", jid);
        fflush(stdout);
    }

    int last_printed_idx = -1;
    struct timespec ts = { 0, 500000000L }; /* 500 ms */
    for (;;) {
        nanosleep(&ts, NULL);
        pthread_mutex_lock(&g_bulk_lock);
        bool running = g_bulk.thread_running;
        int idx = g_bulk.indexed_count;
        int tgt = g_bulk.target_count;
        int fail = g_bulk.failed_count;
        int dup = g_bulk.duplicate_count;
        char st[24], subj[64], prov[32], lerr[256];
        snprintf(st, sizeof(st), "%s", g_bulk.status);
        snprintf(subj, sizeof(subj), "%s", g_bulk.active_subject);
        snprintf(prov, sizeof(prov), "%s", g_bulk.active_provider);
        snprintf(lerr, sizeof(lerr), "%s", g_bulk.last_error);
        long long elapsed_ms = g_bulk.base_elapsed_ms +
                               (g_bulk.session_start_ms > 0 ? (now_mono_ms() - g_bulk.session_start_ms) : 0);
        pthread_mutex_unlock(&g_bulk_lock);

        if (print_progress && (idx != last_printed_idx || !running)) {
            StStorageStats ss;
            st_repo_get_storage_stats(repo, &ss);
            double ppm = elapsed_ms > 1000 ? ((double)idx / ((double)elapsed_ms / 60000.0)) : 0.0;
            printf("  [%s] indexed=%d/%d | dup=%d | failed=%d | %.1f papers/min | %.1f MB disk | %.1f MB RSS | %s/%s\n",
                   st, idx, tgt, dup, fail, ppm,
                   (double)ss.total_storage_bytes / (1024.0 * 1024.0),
                   (double)ss.process_rss_kb / 1024.0,
                   subj, prov);
            fflush(stdout);
            last_printed_idx = idx;
        }
        if (!running) {
            if (print_progress && lerr[0]) printf("  Note: %s\n", lerr);
            break;
        }
    }
    return 0;
}

void st_bulk_importer_shutdown(void) {
    pthread_mutex_lock(&g_bulk_lock);
    if (g_bulk.thread_running) {
        g_bulk.pause_flag = 1;
        g_bulk.cancel_flag = 0;
    }
    pthread_mutex_unlock(&g_bulk_lock);

    struct timespec ts = { 0, 50000000L };
    for (int i = 0; i < 60; i++) {
        pthread_mutex_lock(&g_bulk_lock);
        bool running = g_bulk.thread_running;
        pthread_mutex_unlock(&g_bulk_lock);
        if (!running) break;
        nanosleep(&ts, NULL);
    }
}
