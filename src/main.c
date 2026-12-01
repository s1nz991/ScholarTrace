#define _POSIX_C_SOURCE 200809L

#include "st_academic_search.h"
#include "st_doc_parser.h"
#include "st_http_server.h"
#include "st_online_analysis.h"
#include "st_report.h"
#include "st_repository.h"
#include "st_similarity.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void print_usage(const char *prog) {
    fprintf(stderr,
            "ScholarTrace (ISO C17 Academic Paper Similarity Engine)\n\n"
            "Usage:\n"
            "  %s serve [--port 8080] [--db data/scholartrace.db] [--web web]\n"
            "  %s analyze <file|text> [--text] [--title T] [--db DB] [--k 5] [--w 4] [--min-len 8]\n"
            "                          [--no-lcs] [--exclude-bib] [--exclude-quotes]\n"
            "                          [--online --consent [--max-queries 4] [--max-downloads 5] [--timeout 60]]\n"
            "                          [--json out.json]\n"
            "  %s discover \"<query>\" [--field all|title|author|doi] [--provider all|openalex|arxiv|crossref]\n"
            "                         [--open-access] [--per-page 10] [--db DB]\n"
            "  %s add <file> [--title T] [--authors A] [--year Y] [--doi D] [--url U] [--license L]\n"
            "                 [--source-type uploaded_reference|synthetic_demo] [--db DB]\n"
            "  %s import <arxiv_id_or_url> [--db DB]\n"
            "  %s list [--search QUERY] [--db DB]\n"
            "  %s remove <paper_id> [--db DB]\n"
            "  %s rebuild-index [--db DB]\n"
            "  %s trace \"<short academic text>\" [--k 5] [--w 4] [--min-len 8] [--db DB]\n"
            "  %s stats [--db DB]\n",
            prog, prog, prog, prog, prog, prog, prog, prog, prog, prog);
}

static const char *find_opt(int argc, char **argv, const char *flag, const char *def_val) {
    for (int i = 2; i + 1 < argc; i++) {
        if (strcmp(argv[i], flag) == 0) return argv[i + 1];
    }
    return def_val;
}

static bool has_flag(int argc, char **argv, const char *flag) {
    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], flag) == 0) return true;
    }
    return false;
}

int main(int argc, char **argv) {
    if (argc < 2 || strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "--help") == 0) {
        print_usage(argv[0]);
        return (argc < 2) ? 1 : 0;
    }

    const char *cmd = argv[1];
    const char *db_path = find_opt(argc, argv, "--db", "data/scholartrace.db");
    const char *papers_dir = find_opt(argc, argv, "--papers-dir", "data/papers");

    char err[512] = {0};
    StRepository *repo = st_repo_open(db_path, papers_dir, ST_DEFAULT_K, ST_DEFAULT_W, err, sizeof(err));
    if (!repo) {
        fprintf(stderr, "Error opening ScholarTrace repository '%s': %s\n", db_path, err);
        return 1;
    }

    int exit_code = 0;

    if (strcmp(cmd, "serve") == 0) {
        int port = atoi(find_opt(argc, argv, "--port", "8080"));
        const char *web_dir = find_opt(argc, argv, "--web", "web");
        if (port <= 0 || port > 65535) port = 8080;
        exit_code = st_http_server_run(repo, web_dir, port);
    } else if (strcmp(cmd, "stats") == 0) {
        StRepoStats stats;
        st_repo_get_stats(repo, &stats);
        printf("=== ScholarTrace Repository Stats (C17 Native SQLite) ===\n");
        printf("Database                : %s\n", db_path);
        printf("Total Reference Papers  : %zu (%zu arXiv, %zu uploaded, %zu synthetic)\n",
               stats.total_papers, stats.real_academic_papers,
               stats.uploaded_references, stats.synthetic_demo_papers);
        printf("Total Tokens Indexed    : %zu\n", stats.total_tokens_indexed);
        printf("Unique Fingerprints     : %zu (%zu postings)\n",
               stats.unique_fingerprints, stats.total_fingerprint_postings);
        printf("Saved Reports           : %zu\n", stats.saved_reports_count);
        printf("Defaults                : k=%d, w=%d, min_passage_length=%d\n",
               stats.default_k, stats.default_w, stats.default_min_passage_length);
    } else if (strcmp(cmd, "list") == 0) {
        const char *search = find_opt(argc, argv, "--search", NULL);
        cJSON *list = st_repo_list_papers_json(repo, search);
        cJSON *papers = cJSON_GetObjectItemCaseSensitive(list, "papers");
        int n = cJSON_GetArraySize(papers);
        printf("Indexed Reference Papers (%d):\n", n);
        for (int i = 0; i < n; i++) {
            cJSON *p = cJSON_GetArrayItem(papers, i);
            cJSON *yr = cJSON_GetObjectItemCaseSensitive(p, "year");
            printf("  %-18s | %4.0f | %-17s | %5.0f tok | %5.0f fp | %s\n",
                   cJSON_GetObjectItemCaseSensitive(p, "id")->valuestring,
                   cJSON_IsNumber(yr) ? yr->valuedouble : 0.0,
                   cJSON_GetObjectItemCaseSensitive(p, "source_type")->valuestring,
                   cJSON_GetObjectItemCaseSensitive(p, "token_count")->valuedouble,
                   cJSON_GetObjectItemCaseSensitive(p, "fingerprint_count")->valuedouble,
                   cJSON_GetObjectItemCaseSensitive(p, "title")->valuestring);
        }
        cJSON_Delete(list);
    } else if (strcmp(cmd, "add") == 0) {
        if (argc < 3) {
            fprintf(stderr, "Usage: %s add <file> [--title ...] [--authors ...] [--year ...]\n", argv[0]);
            exit_code = 1;
        } else {
            const char *filepath = argv[2];
            StParsedDoc parsed;
            if (st_parse_file(filepath, &parsed, err, sizeof(err)) != 0) {
                fprintf(stderr, "Parse error: %s\n", err);
                exit_code = 1;
            } else {
                const char *title = find_opt(argc, argv, "--title", filepath);
                const char *authors = find_opt(argc, argv, "--authors", "Unknown Author");
                const char *year_s = find_opt(argc, argv, "--year", NULL);
                const char *doi = find_opt(argc, argv, "--doi", NULL);
                const char *url = find_opt(argc, argv, "--url", NULL);
                const char *lic = find_opt(argc, argv, "--license", NULL);
                const char *stype = find_opt(argc, argv, "--source-type", "uploaded_reference");
                int has_year = year_s != NULL;
                int year = year_s ? atoi(year_s) : 0;
                char paper_id[64] = {0};

                if (st_repo_add_paper(repo, &parsed, title, authors, has_year, year,
                                      doi, url, lic, stype, filepath, filepath, NULL,
                                      paper_id, sizeof(paper_id), err, sizeof(err)) != 0) {
                    fprintf(stderr, "Index error: %s\n", err);
                    exit_code = 1;
                } else {
                    const StPaperRecord *rec = st_repo_find_paper(repo, paper_id);
                    printf("Indexed reference paper '%s' (id=%s, %d pages, %zu tokens, %zu fingerprints)\n",
                           rec->title, rec->id, rec->page_count, rec->token_count, rec->fingerprint_count);
                }
                st_parsed_doc_free(&parsed);
            }
        }
    } else if (strcmp(cmd, "import") == 0) {
        if (argc < 3) {
            fprintf(stderr, "Usage: %s import <arxiv_id_or_url>\n", argv[0]);
            exit_code = 1;
        } else {
            char paper_id[64] = {0};
            if (st_repo_import_arxiv(repo, argv[2], paper_id, sizeof(paper_id), err, sizeof(err)) != 0) {
                fprintf(stderr, "Import error: %s\n", err);
                exit_code = 1;
            } else {
                const StPaperRecord *rec = st_repo_find_paper(repo, paper_id);
                printf("Imported full-text arXiv paper: '%s' (id=%s, %d pages, %zu tokens, %zu fingerprints)\n",
                       rec->title, rec->id, rec->page_count, rec->token_count, rec->fingerprint_count);
            }
        }
    } else if (strcmp(cmd, "remove") == 0) {
        if (argc < 3) {
            fprintf(stderr, "Usage: %s remove <paper_id>\n", argv[0]);
            exit_code = 1;
        } else if (st_repo_remove_paper(repo, argv[2])) {
            printf("Removed paper '%s' and purged its inverted index postings.\n", argv[2]);
        } else {
            fprintf(stderr, "Paper '%s' not found.\n", argv[2]);
            exit_code = 1;
        }
    } else if (strcmp(cmd, "rebuild-index") == 0) {
        size_t docs = 0, postings = 0;
        if (st_repo_rebuild_index(repo, &docs, &postings) == 0) {
            printf("Rebuilt C17 inverted index: %zu documents, %zu postings (%zu unique fingerprints).\n",
                   docs, postings, st_index_unique_fingerprint_count(st_repo_get_index(repo)));
        } else {
            fprintf(stderr, "Failed to rebuild inverted index.\n");
            exit_code = 1;
        }
    } else if (strcmp(cmd, "analyze") == 0) {
        if (argc < 3) {
            fprintf(stderr, "Usage: %s analyze <file|text> [--text]\n", argv[0]);
            exit_code = 1;
        } else {
            const char *input = argv[2];
            bool is_text = has_flag(argc, argv, "--text");
            StAnalysisConfig cfg = st_default_config();
            cfg.k = atoi(find_opt(argc, argv, "--k", "5"));
            cfg.w = atoi(find_opt(argc, argv, "--w", "4"));
            cfg.min_passage_length = atoi(find_opt(argc, argv, "--min-len", "8"));
            cfg.enable_lcs = !has_flag(argc, argv, "--no-lcs");
            cfg.exclude_bibliography = has_flag(argc, argv, "--exclude-bib");
            cfg.exclude_quotes = has_flag(argc, argv, "--exclude-quotes");
            const char *sub_title = find_opt(argc, argv, "--title", is_text ? "CLI Text Submission" : input);
            const char *json_out = find_opt(argc, argv, "--json", NULL);
            bool online_mode = has_flag(argc, argv, "--online");
            bool online_consent = has_flag(argc, argv, "--consent");

            StParsedDoc parsed;
            int prc = is_text
                          ? st_parse_plain_text(input, strlen(input), &parsed, err, sizeof(err))
                          : st_parse_file(input, &parsed, err, sizeof(err));
            if (prc != 0) {
                fprintf(stderr, "Submission parse error: %s\n", err);
                exit_code = 1;
            } else if (online_mode) {
                StOnlineAnalysisOptions opts;
                memset(&opts, 0, sizeof(opts));
                opts.consent_external_search = online_consent;
                opts.max_queries = atoi(find_opt(argc, argv, "--max-queries", "0"));
                opts.max_downloads = atoi(find_opt(argc, argv, "--max-downloads", "0"));
                opts.timeout_sec = atoi(find_opt(argc, argv, "--timeout", "0"));
                opts.provider_filter = find_opt(argc, argv, "--provider", "all");

                cJSON *report = st_run_online_analysis_sync(repo, &parsed, sub_title, &cfg, &opts, NULL, err, sizeof(err));
                if (!report) {
                    fprintf(stderr, "Online-assisted analysis error: %s\n", err);
                    exit_code = 1;
                } else {
                    st_print_terminal_report(stdout, report);
                    if (json_out) {
                        char *pretty = cJSON_Print(report);
                        FILE *jf = fopen(json_out, "wb");
                        if (jf && pretty) {
                            fputs(pretty, jf);
                            fclose(jf);
                            printf("Saved JSON report to %s\n", json_out);
                        }
                        free(pretty);
                    }
                    cJSON_Delete(report);
                }
                st_parsed_doc_free(&parsed);
            } else {
                StTokenizedDoc qdoc;
                if (st_tokenize_parsed_doc(&parsed, "submission", cfg.exclude_bibliography, cfg.exclude_quotes, &qdoc) != 0 ||
                    qdoc.eligible_token_count == 0) {
                    fprintf(stderr, "Error: No eligible word tokens remain after normalization/exclusions.\n");
                    exit_code = 1;
                } else {
                    StInvertedIndex *transient = NULL;
                    const StInvertedIndex *active_idx = st_repo_get_index(repo);
                    if (cfg.k != st_repo_get_k(repo) || cfg.w != st_repo_get_w(repo)) {
                        transient = st_repo_build_transient_index(repo, cfg.k, cfg.w);
                        active_idx = transient;
                    }

                    StSimilarityResult res;
                    if (st_analyze_document(&qdoc, active_idx, st_repo_doc_lookup_cb, repo, &cfg, &res) == 0) {
                        cJSON *report = st_create_and_save_report(repo, sub_title, parsed.file_format, &qdoc, &res);
                        st_print_terminal_report(stdout, report);
                        if (json_out) {
                            char *pretty = cJSON_Print(report);
                            FILE *jf = fopen(json_out, "wb");
                            if (jf && pretty) {
                                fputs(pretty, jf);
                                fclose(jf);
                                printf("Saved JSON report to %s\n", json_out);
                            }
                            free(pretty);
                        }
                        cJSON_Delete(report);
                        st_similarity_result_free(&res);
                    } else {
                        fprintf(stderr, "Similarity analysis failed.\n");
                        exit_code = 1;
                    }
                    if (transient) st_index_destroy(transient);
                    st_tokenized_doc_free(&qdoc);
                }
                st_parsed_doc_free(&parsed);
            }
        }
    } else if (strcmp(cmd, "discover") == 0) {
        if (argc < 3) {
            fprintf(stderr, "Usage: %s discover \"<query>\" [--field all|title|author|doi] [--provider all|openalex|arxiv|crossref]\n", argv[0]);
            exit_code = 1;
        } else {
            StSearchRequest sreq;
            memset(&sreq, 0, sizeof(sreq));
            sreq.query = argv[2];
            sreq.field = find_opt(argc, argv, "--field", "all");
            sreq.provider = find_opt(argc, argv, "--provider", "all");
            sreq.sort = find_opt(argc, argv, "--sort", "relevance");
            sreq.open_access_only = has_flag(argc, argv, "--open-access");
            sreq.page = atoi(find_opt(argc, argv, "--page", "1"));
            sreq.per_page = atoi(find_opt(argc, argv, "--per-page", "10"));
            StSearchResponse sr;
            if (st_academic_search(repo, &sreq, NULL, &sr) != 0) {
                fprintf(stderr, "Discovery search failed.\n");
                exit_code = 1;
            } else {
                printf("Discovered %zu unique papers (%zu raw candidates):\n", sr.count, sr.total_raw_candidates);
                for (size_t i = 0; i < sr.count; i++) {
                    const StDiscoveredPaper *p = &sr.papers[i];
                    printf("  %2zu. [%s | %d | %s] %s\n",
                           i + 1, p->provider ? p->provider : "-",
                           p->has_year ? p->year : 0,
                           p->indexing_status ? p->indexing_status : "metadata_only",
                           p->title ? p->title : "-");
                    if (p->doi) printf("      DOI: %s\n", p->doi);
                    if (p->landing_url) printf("      URL: %s\n", p->landing_url);
                }
                st_search_response_free(&sr);
            }
        }
    } else if (strcmp(cmd, "trace") == 0) {
        if (argc < 3) {
            fprintf(stderr, "Usage: %s trace \"<short text>\"\n", argv[0]);
            exit_code = 1;
        } else {
            StAnalysisConfig cfg = st_default_config();
            cfg.k = atoi(find_opt(argc, argv, "--k", "5"));
            cfg.w = atoi(find_opt(argc, argv, "--w", "4"));
            cfg.min_passage_length = atoi(find_opt(argc, argv, "--min-len", "8"));
            cfg.enable_lcs = !has_flag(argc, argv, "--no-lcs");

            StTokenizedDoc qdoc;
            if (st_tokenize_text(argv[2], "trace_input", false, false, &qdoc) != 0 || qdoc.eligible_token_count == 0) {
                fprintf(stderr, "Input contains no eligible tokens.\n");
                exit_code = 1;
            } else {
                StInvertedIndex *transient = NULL;
                const StInvertedIndex *active_idx = st_repo_get_index(repo);
                if (cfg.k != st_repo_get_k(repo) || cfg.w != st_repo_get_w(repo)) {
                    transient = st_repo_build_transient_index(repo, cfg.k, cfg.w);
                    active_idx = transient;
                }
                cJSON *trace = st_trace_algorithm_pipeline(&qdoc, active_idx, st_repo_doc_lookup_cb, st_repo_title_lookup_cb, repo, &cfg);
                st_print_terminal_trace(stdout, trace);
                cJSON_Delete(trace);
                if (transient) st_index_destroy(transient);
                st_tokenized_doc_free(&qdoc);
            }
        }
    } else {
        fprintf(stderr, "Unknown command: %s\n\n", cmd);
        print_usage(argv[0]);
        exit_code = 1;
    }

    st_repo_close(repo);
    return exit_code;
}
