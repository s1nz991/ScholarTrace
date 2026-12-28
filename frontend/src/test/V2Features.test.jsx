import React from 'react';
import { fireEvent, render, screen, waitFor } from '@testing-library/react';
import { beforeEach, describe, expect, it, vi } from 'vitest';
import ReportPage from '../pages/ReportPage';
import HistoryPage from '../pages/HistoryPage';
import RepositoryPage from '../pages/RepositoryPage';
import DashboardPage from '../pages/DashboardPage';

const V2_REPORT = {
  report_id: 'rep_v2_demo',
  created_at: '2026-12-01T10:00:00Z',
  submission_title: 'Attention Efficiency Analysis',
  submission_format: 'txt',
  analysis_mode: 'unified',
  page_count: 1,
  disclaimer: 'Similarity is not definitive evidence of plagiarism.',
  highlighting_note: 'Highlights map to extracted text.',
  references_coverage: {
    total_extracted: 2,
    matched_local_count: 1,
    retrieved_full_text_count: 0,
    full_text_available_count: 1,
    metadata_only_paywalled_count: 1,
    retrieval_failed_count: 0,
    unresolved_count: 0,
    coverage_percent: 50.0,
    incomplete_coverage: true,
    coverage_note: '1 of 2 cited references retrieved full text; 1 is paywalled.',
    entries: [
      {
        index: 1,
        citation_key: '[1]',
        extracted_title: 'FlashAttention: IO-Aware Exact Attention',
        resolved_title: 'FlashAttention: IO-Aware Exact Attention',
        authors: 'Tri Dao',
        year: 2022,
        doi: '10.48550/arXiv.2205.14135',
        status: 'matched_local',
        source_url: 'https://arxiv.org/abs/2205.14135',
      },
      {
        index: 2,
        citation_key: '[2]',
        extracted_title: 'Closed Publisher Sensor Survey',
        resolved_title: 'Closed Publisher Sensor Survey',
        authors: 'A. Researcher',
        year: 2020,
        doi: '10.1109/JSEN.2020.000001',
        status: 'metadata_only_paywalled',
        detail: 'Metadata resolved; full text is paywalled.',
      },
    ],
  },
  semantic_review: {
    embedding_backend: 'fastembed:BAAI/bge-small-en-v1.5',
    dense_embeddings_active: true,
    reviewed_passages_count: 10,
    semantic_match_count: 1,
    paraphrase_candidate_count: 1,
    semantic_related_count: 0,
    semantic_similarity_percent: 12.0,
    max_cosine_similarity: 0.86,
    avg_cosine_similarity: 0.86,
    candidate_papers_checked: 16,
    review_note: 'Semantic relatedness is reported separately from textual similarity.',
  },
  semantic_matches: [
    {
      semantic_id: 'sem_1',
      doc_id: 'doc_2',
      paper_title: 'Attention Is All You Need',
      authors: ['Ashish Vaswani'],
      year: 2017,
      category: 'paraphrase_candidate',
      cosine_similarity: 0.86,
      citation_status: 'cited',
      citation_marker: '[2]',
      query_char_start: 59,
      query_char_end: 91,
      query_page_start: 1,
      source_page_start: 2,
      query_excerpt: 'Original commentary follows here.',
      source_excerpt: 'Transformer architecture commentary from page 2.',
    },
  ],
  summary: {
    overall_content_similarity_percent: 57.0,
    overall_similarity_percent: 57.0,
    textual_similarity_percent: 45.0,
    exact_similarity_percent: 35.0,
    additional_approx_similarity_percent: 10.0,
    semantic_only_similarity_percent: 12.0,
    unmatched_content_percent: 43.0,
    matching_sources_count: 2,
    total_matching_sources_count: 2,
    exact_passage_count: 2,
    modified_passage_count: 1,
    total_query_tokens: 100,
    eligible_query_tokens: 100,
    excluded_bibliography_tokens: 0,
    excluded_quote_tokens: 0,
    unique_exact_matched_tokens: 35,
    unique_additional_approx_tokens: 10,
    unique_lexical_matched_tokens: 45,
    unique_semantic_only_tokens: 12,
    unique_total_matched_tokens: 57,
    unmatched_tokens: 43,
    denominator_note: 'Denominator is 100 eligible words.',
  },
  exclusions: {
    exclude_bibliography: false,
    exclude_quotes: false,
    excluded_bibliography_tokens: 0,
    excluded_quote_tokens: 0,
  },
  algorithm_metrics: {
    k: 5,
    w: 4,
    min_passage_length: 8,
    enable_lcs: true,
    total_indexed_docs: 16,
  },
  coverage: {
    analysis_mode: 'online_assisted',
    providers_searched: ['openalex', 'arxiv', 'crossref'],
    candidates_discovered: 18,
    unique_candidates: 9,
    papers_retrieved: 3,
    papers_newly_indexed: 2,
    papers_already_indexed: 1,
    papers_indexed: 3,
    papers_compared: 16,
    papers_inaccessible_or_failed: 2,
    provider_search_incomplete: false,
    provider_warnings: [],
    transparency_note:
      'Similarity results apply strictly to the documents actually compared.',
  },
  ranked_sources: [
    {
      rank: 1,
      color_index: 0,
      doc_id: 'doc_1',
      title: 'FlashAttention: IO-Aware Exact Attention',
      authors: ['Tri Dao'],
      year: 2022,
      source_type: 'arxiv_open_access',
      total_matched_tokens: 35,
      exact_matched_tokens: 35,
      additional_approx_tokens: 0,
      total_similarity_percent: 35.0,
      exact_passage_count: 1,
      modified_passage_count: 0,
    },
    {
      rank: 2,
      color_index: 1,
      doc_id: 'doc_2',
      title: 'Attention Is All You Need',
      authors: ['Ashish Vaswani'],
      year: 2017,
      source_type: 'arxiv_open_access',
      total_matched_tokens: 20,
      exact_matched_tokens: 10,
      additional_approx_tokens: 10,
      total_similarity_percent: 20.0,
      exact_passage_count: 1,
      modified_passage_count: 1,
    },
  ],
  passages: [
    {
      passage_id: 'm_1',
      doc_id: 'doc_1',
      match_type: 'exact',
      source_rank: 1,
      color_index: 0,
      paper_title: 'FlashAttention: IO-Aware Exact Attention',
      authors: ['Tri Dao'],
      year: 2022,
      query_char_start: 0,
      query_char_end: 50,
      query_page_start: 1,
      source_page_start: 1,
      matched_token_count: 35,
      alignment_ratio: 1.0,
      query_excerpt: 'Transformers are slow and memory-hungry on long sequences.',
      source_excerpt: 'Transformers are slow and memory-hungry on long sequences.',
      citation_status: 'uncited',
    },
  ],
  submitted_text:
    'Transformers are slow and memory-hungry on long sequences. Original commentary follows here.',
  page_spans: [{ page: 1, char_start: 0, char_end: 92 }],
  highlight_segments: [
    {
      start: 0,
      end: 58,
      text: 'Transformers are slow and memory-hungry on long sequences.',
      passage_ids: ['m_1'],
      primary_passage_id: 'm_1',
      primary_match_type: 'exact',
      primary_color_index: 0,
      source_count: 1,
    },
    {
      start: 58,
      end: 92,
      text: ' Original commentary follows here.',
      passage_ids: [],
      primary_passage_id: null,
      primary_match_type: null,
      primary_color_index: null,
      source_count: 0,
    },
  ],
  analytics: {
    similarity_distribution: {
      exact_tokens: 35,
      modified_tokens: 10,
      semantic_only_tokens: 12,
      unmatched_tokens: 43,
      eligible_tokens: 100,
      exact_percent: 35.0,
      modified_percent: 10.0,
      semantic_only_percent: 12.0,
      unmatched_percent: 43.0,
      total_percent: 100.0,
      unmatched_note:
        'Unmatched content showed no qualifying lexical or semantic match against the compared papers; it does not prove originality.',
    },
    source_contributions: {
      sources: [
        {
          rank: 1,
          color_index: 0,
          doc_id: 'doc_1',
          title: 'FlashAttention: IO-Aware Exact Attention',
          matched_words: 35,
          similarity_percent: 35.0,
          unique_to_source_words: 25,
          shared_with_other_sources_words: 10,
        },
        {
          rank: 2,
          color_index: 1,
          doc_id: 'doc_2',
          title: 'Attention Is All You Need',
          matched_words: 20,
          similarity_percent: 20.0,
          unique_to_source_words: 10,
          shared_with_other_sources_words: 10,
        },
      ],
      sum_of_source_percentages: 55.0,
      overall_deduplicated_percent: 45.0,
      overlapping_words: 10,
      has_overlap: true,
      overlap_note:
        'Multiple sources match overlapping passages. Individual source percentages are NOT additive.',
    },
    page_heatmap: [
      {
        page: 1,
        char_start: 0,
        char_end: 92,
        eligible_words: 100,
        matched_words: 45,
        similarity_percent: 45.0,
        primary_passage_id: 'm_1',
      },
    ],
    heatmap_segments: [
      {
        segment_index: 1,
        label: '0%–50%',
        char_start: 0,
        char_end: 58,
        page_start: 1,
        eligible_words: 50,
        matched_words: 45,
        similarity_percent: 90.0,
        primary_passage_id: 'm_1',
        preview: 'Transformers are slow...',
      },
      {
        segment_index: 2,
        label: '50%–100%',
        char_start: 58,
        char_end: 92,
        page_start: 1,
        eligible_words: 50,
        matched_words: 0,
        similarity_percent: 0.0,
        primary_passage_id: null,
        preview: 'Original commentary...',
      },
    ],
    paragraphs: [
      {
        paragraph_number: 1,
        char_start: 0,
        char_end: 58,
        page_start: 1,
        eligible_words: 50,
        matched_words: 45,
        similarity_percent: 90.0,
        primary_passage_id: 'm_1',
        preview: 'Transformers are slow...',
      },
      {
        paragraph_number: 2,
        char_start: 58,
        char_end: 92,
        page_start: 1,
        eligible_words: 50,
        matched_words: 0,
        similarity_percent: 0.0,
        primary_passage_id: null,
        preview: 'Original commentary...',
      },
    ],
    document_analytics: {
      total_word_count: 100,
      eligible_word_count: 100,
      character_count: 640,
      character_count_no_spaces: 540,
      sentence_count: 5,
      paragraph_count: 2,
      unique_word_count: 72,
      average_sentence_length: 20.0,
      vocabulary_diversity: 0.72,
      vocabulary_diversity_percent: 72.0,
      distinct_matching_sources: 2,
      most_frequent_words: [{ word: 'attention', count: 8, percent: 8.0 }],
      top_keywords: [{ word: 'attention', count: 8, percent: 14.0 }],
      longest_verified_passage: {
        passage_id: 'm_1',
        match_type: 'exact',
        matched_words: 35,
        doc_id: 'doc_1',
        paper_title: 'FlashAttention: IO-Aware Exact Attention',
        query_page_start: 1,
        query_excerpt: 'Transformers are slow and memory-hungry on long sequences.',
      },
    },
  },
};

describe('ScholarTrace V2 Features', () => {
  beforeEach(() => {
    vi.restoreAllMocks();
  });

  it('renders two-tab ReportPage (Detailed report + Analytics), Overall Content Similarity, collapsible references & all 6 charts', () => {
    render(<ReportPage report={V2_REPORT} />);

    // Strictly two tabs: Detailed report and Analytics (no separate References tab)
    const tabs = screen.getAllByRole('tab');
    expect(tabs).toHaveLength(2);
    expect(tabs[0]).toHaveTextContent('Detailed report');
    expect(tabs[1]).toHaveTextContent('Analytics');
    expect(screen.queryByRole('tab', { name: /References/i })).not.toBeInTheDocument();

    // Overall content similarity & separate verified textual / semantic-only / unmatched metrics
    expect(screen.getByTestId('overall-similarity-value')).toHaveTextContent('57.00%');
    expect(screen.getByTestId('textual-similarity-value')).toHaveTextContent('45.0%');
    expect(screen.getByTestId('semantic-similarity-value')).toHaveTextContent('12.0%');
    expect(screen.getByTestId('unmatched-content-value')).toHaveTextContent('43.0%');

    // Coverage transparency panel renders with incomplete coverage & semantic review
    expect(screen.getByTestId('coverage-panel')).toBeInTheDocument();
    expect(screen.getByText(/openalex, arxiv, crossref/i)).toBeInTheDocument();
    expect(screen.getByTestId('semantic-review-section')).toBeInTheDocument();

    // Clicking a semantic highlight in the main document opens side-by-side semantic comparison
    const semMark = screen.getByTestId('semantic-highlight-sem_1');
    expect(semMark).toBeInTheDocument();
    fireEvent.click(semMark);
    expect(screen.getByTestId('semantic-passage-inspector')).toBeInTheDocument();
    expect(screen.getByTestId('source-passage-excerpt')).toHaveTextContent(
      'Transformer architecture commentary from page 2.'
    );
    expect(screen.getByTestId('semantic-sources-sidebar')).toBeInTheDocument();

    // Unavailable references & Upload PDF live inside the collapsible section within Detailed report
    expect(screen.queryByTestId('references-coverage-panel')).not.toBeInTheDocument();
    fireEvent.click(screen.getByTestId('toggle-references-drawer'));
    expect(screen.getByTestId('references-coverage-panel')).toBeInTheDocument();
    expect(screen.getByText('Paywalled / Metadata Only')).toBeInTheDocument();
    expect(screen.getByRole('button', { name: 'Upload PDF' })).toBeInTheDocument();

    // Switch to Analytics tab and verify 4-way breakdown + all 6 charts + separate semantic source contributions
    fireEvent.click(screen.getByRole('tab', { name: 'Analytics' }));
    expect(screen.getByTestId('report-analytics-view')).toBeInTheDocument();
    expect(screen.getByTestId('dist-exact-pct')).toHaveTextContent('35.00%');
    expect(screen.getByTestId('dist-modified-pct')).toHaveTextContent('10.00%');
    expect(screen.getByTestId('dist-semantic-pct')).toHaveTextContent('12.00%');
    expect(screen.getByTestId('dist-unmatched-pct')).toHaveTextContent('43.00%');
    expect(screen.getByText(/does not prove originality/i)).toBeInTheDocument();
    expect(screen.getByTestId('match-distribution-chart')).toBeInTheDocument();
    expect(screen.getByTestId('reference-coverage-chart')).toBeInTheDocument();
    expect(screen.getByTestId('page-heatmap-grid')).toBeInTheDocument();
    expect(screen.getByTestId('analytics-semantic-review')).toBeInTheDocument();
    expect(screen.getByTestId('semantic-source-contributions')).toBeInTheDocument();

    // Overlap accounting notice visible
    expect(screen.getByTestId('source-overlap-notice')).toHaveTextContent('NOT additive');
    expect(screen.getByTestId('paragraph-analysis-table')).toBeInTheDocument();
    expect(screen.getByTestId('document-content-kpis')).toBeInTheDocument();

    // Clicking a heatmap segment navigates back to Detailed report and selects the matching passage
    fireEvent.click(screen.getByTestId('heatmap-segment-1'));
    expect(screen.getByTestId('highlighted-document')).toBeInTheDocument();
    expect(screen.getByTestId('passage-inspector')).toBeInTheDocument();
    expect(screen.getByTestId('passage-citation-badge')).toHaveTextContent('Uncited');
  });

  it('distinguishes complete cited references from timed-out broader online search in coverage banner', () => {
    const allRefsRetrievedReport = {
      ...V2_REPORT,
      coverage: {
        ...V2_REPORT.coverage,
        provider_search_incomplete: true,
        provider_warnings: ['Retrieval time budget reached; proceeding to comparison.'],
      },
      references_coverage: {
        total_references: 3,
        indexed_local_count: 3,
        retrieved_full_text_count: 0,
        accessible_total_count: 3,
        metadata_only_paywalled_count: 0,
        retrieval_failed_count: 0,
        unresolved_count: 0,
        coverage_percent: 100.0,
        incomplete_coverage: false,
        references: [],
      },
    };
    render(<ReportPage report={allRefsRetrievedReport} />);
    expect(screen.getByTestId('coverage-heading')).toHaveTextContent(
      'All cited references retrieved — broader online search reached its time limit'
    );
    expect(screen.queryByText(/some cited references could not be retrieved/i)).not.toBeInTheDocument();
    expect(screen.queryByText(/Review unavailable references/i)).not.toBeInTheDocument();
  });

  it('handles HistoryPage empty history and single-report edge cases gracefully', () => {
    global.fetch = vi.fn(async () => ({ ok: false, status: 500, json: async () => ({}) }));

    const { rerender } = render(
      <HistoryPage reports={[]} onOpenReport={vi.fn()} onNavigate={vi.fn()} />
    );
    expect(screen.getByTestId('empty-history-state')).toBeInTheDocument();

    rerender(
      <HistoryPage
        reports={[
          {
            id: 'rep_single',
            submission_title: 'Single Submission',
            submission_format: 'txt',
            overall_similarity: 18.5,
            exact_similarity: 18.5,
            additional_approx_similarity: 0,
            source_count: 1,
            created_at: '2026-12-01T10:00:00Z',
          },
        ]}
        onOpenReport={vi.fn()}
        onNavigate={vi.fn()}
      />
    );
    expect(screen.getByTestId('history-analytics-kpis')).toBeInTheDocument();
    expect(screen.getByText(/Single saved report recorded/i)).toBeInTheDocument();
  });

  it('renders RepositoryPage Indexed papers and Discover papers tabs with search and status badges', async () => {
    global.fetch = vi.fn(async (url) => {
      if (String(url).includes('/api/references')) {
        return { ok: true, json: async () => ({ total: 0, papers: [] }) };
      }
      if (String(url).includes('/api/discover/providers')) {
        return { ok: true, json: async () => ({ providers: [], defaults: {} }) };
      }
      if (String(url).includes('/api/discover/search')) {
        return {
          ok: true,
          json: async () => ({
            page: 1,
            per_page: 10,
            discovered_count: 1,
            total_raw_candidates: 2,
            estimated_catalog_total: 100,
            providers_searched: ['openalex', 'arxiv'],
            incomplete: false,
            warnings: [],
            papers: [
              {
                title: 'FlashAttention: Fast and Memory-Efficient Exact Attention',
                authors: ['Tri Dao', 'Daniel Y. Fu'],
                year: 2022,
                doi: '10.48550/arxiv.2205.14135',
                venue: 'NeurIPS',
                provider: 'openalex',
                open_access: true,
                full_text_available: true,
                indexing_status: 'full_text_available',
                landing_url: 'https://arxiv.org/abs/2205.14135',
                pdf_url: 'https://arxiv.org/pdf/2205.14135.pdf',
              },
            ],
          }),
        };
      }
      return { ok: true, json: async () => ({}) };
    });

    render(<RepositoryPage stats={{ total_papers: 15, total_tokens_indexed: 123889, unique_fingerprints: 46439, default_k: 5, default_w: 4, default_min_passage_length: 8 }} />);

    fireEvent.click(screen.getByRole('tab', { name: 'Discover papers' }));
    expect(screen.getByTestId('discover-papers-section')).toBeInTheDocument();

    fireEvent.change(screen.getByLabelText('Search global academic catalogs'), {
      target: { value: 'FlashAttention' },
    });
    fireEvent.click(screen.getByRole('button', { name: 'Search catalogs' }));

    await waitFor(() => {
      expect(
        screen.getByText('FlashAttention: Fast and Memory-Efficient Exact Attention')
      ).toBeInTheDocument();
    });
    expect(screen.getByText('Full text available')).toBeInTheDocument();
  });

  it('submits unified Analyze Document workflow without separate analysis mode buttons', async () => {
    const onReportReady = vi.fn();
    global.fetch = vi.fn(async (url) => {
      if (String(url).includes('/api/analyze/unified')) {
        return {
          ok: true,
          json: async () => ({
            job_id: 'job_unified_1',
            status: 'running',
            stage: 'extracting_references',
            stage_label: 'Resolving references',
            progress_percent: 25,
          }),
        };
      }
      if (String(url).includes('/api/analyze/jobs/job_unified_1')) {
        return {
          ok: true,
          json: async () => ({
            job_id: 'job_unified_1',
            status: 'completed',
            stage: 'completed',
            progress_percent: 100,
            report: V2_REPORT,
          }),
        };
      }
      return { ok: true, json: async () => ({}) };
    });

    render(
      <DashboardPage
        stats={{ total_papers: 648 }}
        recentReports={[]}
        onReportReady={onReportReady}
        onOpenReport={vi.fn()}
        onNavigate={vi.fn()}
      />
    );

    expect(screen.queryByRole('radio')).not.toBeInTheDocument();
    fireEvent.change(screen.getByLabelText('Document text'), {
      target: { value: 'FlashAttention uses tiling to reduce GPU HBM memory reads and writes.' },
    });
    fireEvent.click(screen.getByRole('button', { name: 'Analyze Document' }));

    await waitFor(() => {
      expect(global.fetch).toHaveBeenCalledWith(
        '/api/analyze/unified',
        expect.objectContaining({ method: 'POST' })
      );
    });
    await waitFor(() => {
      expect(onReportReady).toHaveBeenCalledWith(V2_REPORT);
    });
  });

  it('renders Bulk import tab on RepositoryPage with presets, 10 disciplines, controls, and live telemetry', async () => {
    global.fetch = vi.fn(async (url) => {
      const u = String(url);
      if (u.includes('/api/references')) {
        return { ok: true, json: async () => ({ total: 15, papers: [] }) };
      }
      if (u.includes('/api/discover/providers')) {
        return { ok: true, json: async () => ({ providers: [], defaults: {} }) };
      }
      if (u.includes('/api/bulk-import/meta')) {
        return {
          ok: true,
          json: async () => ({
            preset_targets: [100, 500, 1000, 5000, 10000],
            subjects: [
              { id: 'computer_science', label: 'Computer science' },
              { id: 'artificial_intelligence', label: 'Artificial intelligence' },
              { id: 'mathematics', label: 'Mathematics' },
              { id: 'physics', label: 'Physics' },
              { id: 'electrical_engineering', label: 'Electrical engineering' },
              { id: 'mechanical_engineering', label: 'Mechanical engineering' },
              { id: 'biology', label: 'Biology' },
              { id: 'medicine', label: 'Medicine' },
              { id: 'chemistry', label: 'Chemistry' },
              { id: 'environmental_science', label: 'Environmental science' },
            ],
            providers: [
              { id: 'arxiv', name: 'arXiv', enabled: true },
              { id: 'openalex', name: 'OpenAlex', enabled: true },
              { id: 'core', name: 'CORE', enabled: true },
              { id: 'europe_pmc', name: 'Europe PMC', enabled: true },
              { id: 'crossref', name: 'Crossref', enabled: true },
            ],
            storage: { db_size_bytes: 5500000, total_storage_bytes: 20000000, process_rss_kb: 24576 },
          }),
        };
      }
      if (u.includes('/api/bulk-import/status')) {
        return {
          ok: true,
          json: async () => ({
            repo_stats: {
              total_papers: 115,
              total_tokens_indexed: 620000,
              unique_fingerprints: 215000,
              total_fingerprint_postings: 245000,
            },
            storage: { db_size_bytes: 18874368, total_storage_bytes: 33554432, process_rss_kb: 32768 },
            job: {
              job_id: 'bulk_test_1',
              status: 'interrupted',
              running: false,
              target_count: 1000,
              downloaded_count: 105,
              indexed_count: 100,
              failed_count: 12,
              duplicate_count: 4,
              throughput_papers_per_min: 18.5,
              eta_seconds: 2918,
              recent_events: ['[physics/arxiv] Indexed (4520 words): Sample Paper'],
            },
          }),
        };
      }
      return { ok: true, json: async () => ({}) };
    });

    render(
      <RepositoryPage
        stats={{
          total_papers: 115,
          total_tokens_indexed: 620000,
          unique_fingerprints: 215000,
          default_k: 5,
          default_w: 4,
          default_min_passage_length: 8,
        }}
      />
    );

    fireEvent.click(screen.getByRole('tab', { name: 'Bulk import' }));
    expect(screen.getByTestId('bulk-import-section')).toBeInTheDocument();

    await waitFor(() => {
      expect(screen.getByText(/Checkpoint recovered:/i)).toBeInTheDocument();
    });
    expect(screen.getByText('Environmental science')).toBeInTheDocument();
    expect(screen.getByText('Europe PMC')).toBeInTheDocument();
    expect(screen.getByText('CORE')).toBeInTheDocument();
    expect(screen.getByRole('button', { name: 'Start bulk import' })).toBeInTheDocument();
    expect(screen.getByRole('button', { name: 'Pause' })).toBeInTheDocument();
    expect(screen.getByRole('button', { name: 'Resume' })).toBeEnabled();
    expect(screen.getByRole('button', { name: 'Cancel' })).toBeEnabled();
    expect(screen.getByText('18.5 / min')).toBeInTheDocument();
  });
});
