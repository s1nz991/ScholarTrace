import React from 'react';
import { fireEvent, render, screen } from '@testing-library/react';
import { describe, expect, it } from 'vitest';
import ReportPage from '../pages/ReportPage';

const SAMPLE_REPORT = {
  report_id: 'rep_test123',
  created_at: '2026-11-27T12:00:00Z',
  submission_title: 'Test Academic Manuscript',
  submission_format: 'pdf',
  page_count: 1,
  disclaimer: 'Similarity is not definitive evidence of plagiarism.',
  highlighting_note: 'Highlights map to extracted text.',
  summary: {
    overall_similarity_percent: 62.5,
    exact_similarity_percent: 50.0,
    additional_approx_similarity_percent: 12.5,
    matching_sources_count: 2,
    exact_passage_count: 2,
    modified_passage_count: 0,
    total_query_tokens: 40,
    eligible_query_tokens: 40,
    excluded_bibliography_tokens: 0,
    excluded_quote_tokens: 0,
    unique_exact_matched_tokens: 20,
    unique_additional_approx_tokens: 5,
    unique_total_matched_tokens: 25,
    formula: 'unique_matched_eligible_query_tokens / total_eligible_query_tokens * 100',
    denominator_note: 'Denominator is 40 eligible normalized words.',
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
    query_fingerprint_count: 10,
    candidate_doc_count: 2,
    total_indexed_docs: 12,
    filtered_noisy_fingerprints: 0,
    total_rejected_collisions: 0,
    execution_time_ms: 4.2,
    merged_exact_intervals: [{ start: 0, end: 20, length: 20 }],
    additional_approx_intervals: [],
  },
  ranked_sources: [
    {
      rank: 1,
      color_index: 0,
      doc_id: 'doc_alpha',
      title: 'Attention Is All You Need',
      authors: ['Ashish Vaswani', 'Noam Shazeer'],
      year: 2017,
      doi: '10.48550/arXiv.1706.03762',
      source_url: 'https://arxiv.org/abs/1706.03762',
      source_type: 'arxiv_open_access',
      exact_matched_tokens: 20,
      additional_approx_tokens: 0,
      total_matched_tokens: 20,
      exact_similarity_percent: 50.0,
      additional_approx_percent: 0.0,
      total_similarity_percent: 50.0,
      exact_passage_count: 1,
      modified_passage_count: 0,
    },
    {
      rank: 2,
      color_index: 1,
      doc_id: 'doc_beta',
      title: 'Secondary Survey on Self-Attention',
      authors: ['Jane Researcher'],
      year: 2022,
      doi: null,
      source_url: 'https://arxiv.org/abs/2201.00001',
      source_type: 'arxiv_open_access',
      exact_matched_tokens: 20,
      additional_approx_tokens: 0,
      total_matched_tokens: 20,
      exact_similarity_percent: 50.0,
      additional_approx_percent: 0.0,
      total_similarity_percent: 50.0,
      exact_passage_count: 1,
      modified_passage_count: 0,
    },
  ],
  passages: [
    {
      passage_id: 'm_1',
      doc_id: 'doc_alpha',
      match_type: 'exact',
      source_rank: 1,
      color_index: 0,
      paper_title: 'Attention Is All You Need',
      authors: ['Ashish Vaswani', 'Noam Shazeer'],
      year: 2017,
      doi: '10.48550/arXiv.1706.03762',
      source_url: 'https://arxiv.org/abs/1706.03762',
      source_type: 'arxiv_open_access',
      query_char_start: 10,
      query_char_end: 65,
      query_page_start: 1,
      query_page_end: 1,
      source_page_start: 2,
      source_page_end: 2,
      matched_token_count: 10,
      alignment_ratio: 1.0,
      query_excerpt: 'self-attention mechanisms relate different positions of',
      source_excerpt: 'Original Alpha excerpt from page 2 about self-attention.',
    },
    {
      passage_id: 'm_2',
      doc_id: 'doc_beta',
      match_type: 'exact',
      source_rank: 2,
      color_index: 1,
      paper_title: 'Secondary Survey on Self-Attention',
      authors: ['Jane Researcher'],
      year: 2022,
      doi: null,
      source_url: 'https://arxiv.org/abs/2201.00001',
      source_type: 'arxiv_open_access',
      query_char_start: 10,
      query_char_end: 65,
      query_page_start: 1,
      query_page_end: 1,
      source_page_start: 5,
      source_page_end: 5,
      matched_token_count: 10,
      alignment_ratio: 1.0,
      query_excerpt: 'self-attention mechanisms relate different positions of',
      source_excerpt: 'Original Beta survey excerpt from page 5 about self-attention.',
    },
  ],
  submitted_text:
    'We review self-attention mechanisms relate different positions of a single sequence.',
  page_spans: [{ page: 1, char_start: 0, char_end: 84 }],
  highlight_segments: [
    {
      start: 0,
      end: 10,
      text: 'We review ',
      passage_ids: [],
      primary_passage_id: null,
      primary_match_type: null,
      primary_color_index: null,
      source_count: 0,
    },
    {
      start: 10,
      end: 65,
      text: 'self-attention mechanisms relate different positions of',
      passage_ids: ['m_1', 'm_2'],
      primary_passage_id: 'm_1',
      primary_match_type: 'exact',
      primary_color_index: 0,
      source_count: 2,
    },
    {
      start: 65,
      end: 84,
      text: ' a single sequence.',
      passage_ids: [],
      primary_passage_id: null,
      primary_match_type: null,
      primary_color_index: null,
      source_count: 0,
    },
  ],
};

describe('ReportPage frontend source attribution (Test #20)', () => {
  it('displays actual reference source passage on click and allows inspecting multiple sources', () => {
    render(<ReportPage report={SAMPLE_REPORT} />);

    // Overall similarity score renders accurately
    expect(screen.getByTestId('overall-similarity-value')).toHaveTextContent('62.50%');

    // Click highlighted segment shared by 2 sources
    const highlight = screen.getByTestId('highlight-segment-m_1');
    fireEvent.click(highlight);

    // Side-by-side inspector displays Source #1's actual passage & page number
    expect(screen.getByTestId('passage-inspector')).toBeInTheDocument();
    expect(screen.getByTestId('source-passage-excerpt')).toHaveTextContent(
      'Original Alpha excerpt from page 2 about self-attention.'
    );
    expect(screen.getByText('p. 2')).toBeInTheDocument();

    // Multi-source switcher allows switching to Source #2 and reveals its real passage
    expect(screen.getByTestId('multi-source-switcher')).toBeInTheDocument();
    const secondSourceBtn = screen.getByRole('button', { name: /#2 Secondary Survey/i });
    fireEvent.click(secondSourceBtn);

    expect(screen.getByTestId('source-passage-excerpt')).toHaveTextContent(
      'Original Beta survey excerpt from page 5 about self-attention.'
    );
    expect(screen.getByText('p. 5')).toBeInTheDocument();
  });
});
