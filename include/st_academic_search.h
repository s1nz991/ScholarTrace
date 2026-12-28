#ifndef ST_ACADEMIC_SEARCH_H
#define ST_ACADEMIC_SEARCH_H

#include "st_repository.h"
#include "cJSON.h"

#include <stdbool.h>
#include <stddef.h>

typedef struct {
    char *title;
    char *authors_csv;
    cJSON *authors_array; /* optional JSON array of author name strings */
    int has_year;
    int year;
    char *abstract_text;
    char *doi;
    char *openalex_id;
    char *arxiv_id;
    char *semantic_scholar_id;
    char *pmcid;
    char *core_id;
    char *subject;
    char *venue;
    char *provider;       /* "openalex" | "crossref" | "arxiv" | "core" | "europe_pmc" | "semantic_scholar" */
    bool open_access;
    char *oa_status;      /* "gold" | "green" | "hybrid" | "bronze" | "closed" | "unknown" */
    char *license_info;
    char *landing_url;
    char *pdf_url;
    char *alt_pdf_urls[8];
    size_t alt_pdf_count;
    char *oa_landing_urls[4];
    size_t oa_landing_count;
    char *fulltext_xml_url;
    char *inline_full_text; /* optional verified fullText returned by CORE v3 */
    bool full_text_available;
    char *indexing_status; /* metadata_only | full_text_available | downloading | extracting_text | indexed | full_text_unavailable | import_failed */
    char *local_paper_id;
    double relevance_score;
} StDiscoveredPaper;

typedef struct {
    const char *query;
    const char *field;       /* "all" | "title" | "author" | "doi" */
    const char *provider;    /* "all" | "openalex" | "crossref" | "arxiv" | "semantic_scholar" */
    const char *sort;        /* "relevance" | "year" */
    int year_from;           /* 0 = unset */
    int year_to;             /* 0 = unset */
    bool open_access_only;
    int page;                /* 1-based */
    int per_page;            /* 1..25 */
    int timeout_sec;         /* 0 = default */
} StSearchRequest;

typedef struct {
    StDiscoveredPaper *papers;
    size_t count;
    size_t total_raw_candidates;
    size_t estimated_catalog_total;
    int page;
    int per_page;
    char **providers_searched;
    size_t providers_searched_count;
    char **warnings;
    size_t warnings_count;
    bool incomplete;
    bool from_cache;
} StSearchResponse;

void st_discovered_paper_free(StDiscoveredPaper *p);
void st_search_response_free(StSearchResponse *resp);

/* Convert a discovered paper or search response into JSON (caller frees via cJSON_Delete). */
cJSON *st_discovered_paper_to_json(const StDiscoveredPaper *p);
cJSON *st_search_response_to_json(const StSearchResponse *resp);

/* Parse a discovered paper from JSON payload (e.g., POST /api/discover/import). */
int st_discovered_paper_from_json(const cJSON *obj, StDiscoveredPaper *out_paper);

/* Execute a multi-provider global academic search with caching, deduplication,
 * Merge Sort ranking, and local indexing status enrichment.
 */
int st_academic_search(
    StRepository *repo,
    const StSearchRequest *req,
    const volatile int *cancel_flag,
    StSearchResponse *out_resp
);

/* Unpaywall DOI lookup (optional; requires UNPAYWALL_EMAIL or SCHOLARTRACE_CONTACT_EMAIL).
 * Populates out_pdf_url and out_license if a legal OA PDF is found. Returns 0 if found, -1 otherwise.
 */
int st_unpaywall_lookup_doi(
    StRepository *repo,
    const char *doi,
    const volatile int *cancel_flag,
    char *out_pdf_url,
    size_t pdf_sz,
    char *out_license,
    size_t lic_sz,
    char *out_oa_status,
    size_t status_sz
);

/* Multi-location Unpaywall DOI lookup returning up to max_urls OA PDF URLs + OA landing URLs. */
int st_unpaywall_lookup_doi_multi(
    StRepository *repo,
    const char *doi,
    const volatile int *cancel_flag,
    char out_pdf_urls[][1024],
    size_t max_pdf_urls,
    size_t *out_pdf_count,
    char out_oa_landings[][1024],
    size_t max_landings,
    size_t *out_landing_count,
    char *out_license,
    size_t lic_sz
);

/* Semantic Scholar DOI lookup for legal openAccessPdf + arXiv/PMC IDs. */
int st_semantic_scholar_lookup_doi(
    StRepository *repo,
    const char *doi,
    const volatile int *cancel_flag,
    char *out_pdf_url,
    size_t pdf_sz,
    char *out_arxiv_id,
    size_t arxiv_sz,
    char *out_pmcid,
    size_t pmcid_sz
);

/* Deduplicate an array of discovered papers using a C separate-chaining hash table
 * (primary: DOI, OpenAlex ID, arXiv ID; secondary: normalized title + year),
 * merging metadata across providers in place.
 */
size_t st_deduplicate_candidates(StDiscoveredPaper *papers, size_t count);

/* Pure response parsers exposed for unit testing without network calls */
int st_parse_openalex_works_json(const char *json_text, StDiscoveredPaper **out_list, size_t *out_count, size_t *out_total_est);
int st_parse_crossref_works_json(const char *json_text, StDiscoveredPaper **out_list, size_t *out_count, size_t *out_total_est);
int st_parse_arxiv_atom_xml(const char *xml_text, StDiscoveredPaper **out_list, size_t *out_count, size_t *out_total_est);
int st_parse_core_works_json(const char *json_text, StDiscoveredPaper **out_list, size_t *out_count, size_t *out_total_est);
int st_parse_europe_pmc_json(const char *json_text, StDiscoveredPaper **out_list, size_t *out_count, size_t *out_total_est);
int st_parse_semantic_scholar_json(const char *json_text, StDiscoveredPaper **out_list, size_t *out_count, size_t *out_total_est);
int st_parse_unpaywall_json(const char *json_text, char *out_pdf_url, size_t pdf_sz, char *out_license, size_t lic_sz, char *out_oa_status, size_t status_sz);

/* Return JSON status of configured academic search providers and conservative defaults. */
cJSON *st_academic_providers_status_json(void);

#endif /* ST_ACADEMIC_SEARCH_H */
