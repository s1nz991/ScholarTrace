import React from 'react';
import { fireEvent, render, screen, waitFor } from '@testing-library/react';
import { beforeEach, describe, expect, it, vi } from 'vitest';
import App from '../App';

const MOCK_STATS = {
  total_papers: 15,
  real_academic_papers: 15,
  uploaded_references: 0,
  synthetic_demo_papers: 0,
  total_tokens_indexed: 123889,
  unique_fingerprints: 46439,
  total_fingerprint_postings: 49583,
  saved_reports_count: 6,
  default_k: 5,
  default_w: 4,
  default_min_passage_length: 8,
};

const MOCK_REPORTS = Array.from({ length: 6 }, (_, i) => ({
  id: `rep_${i + 1}`,
  submission_title: `Saved Paper ${i + 1}`,
  submission_format: 'text',
  overall_similarity: 12.5 + i,
  exact_similarity: 10.0,
  additional_approx_similarity: 2.5 + i,
  source_count: 2,
  created_at: '2026-11-27T16:45:53Z',
}));

const MOCK_PAPERS = {
  total: 1,
  papers: [
    {
      id: 'paper_1',
      title: 'Attention Is All You Need',
      authors: ['Ashish Vaswani', 'Noam Shazeer'],
      year: 2017,
      doi: '10.48550/arXiv.1706.03762',
      source_url: 'https://arxiv.org/abs/1706.03762',
      source_type: 'arxiv_open_access',
      file_format: 'pdf',
      page_count: 15,
      token_count: 6120,
      fingerprint_count: 2400,
      indexed: true,
    },
  ],
};

describe('ScholarTrace UI Redesign', () => {
  beforeEach(() => {
    vi.restoreAllMocks();
    global.fetch = vi.fn(async (url) => {
      if (String(url).includes('/api/stats')) {
        return { ok: true, json: async () => MOCK_STATS };
      }
      if (String(url).includes('/api/reports?')) {
        return { ok: true, json: async () => MOCK_REPORTS };
      }
      if (String(url).includes('/api/references')) {
        return { ok: true, json: async () => MOCK_PAPERS };
      }
      return { ok: true, json: async () => ({}) };
    });
  });

  it('renders clean navigation, Check a document form, live word count, collapsed settings, and 5 recent reports', async () => {
    render(<App />);

    expect(screen.getByRole('button', { name: 'ScholarTrace' })).toBeInTheDocument();
    expect(screen.getByRole('button', { name: 'New analysis' })).toBeInTheDocument();
    expect(screen.getByRole('button', { name: 'Repository' })).toBeInTheDocument();
    expect(screen.getByRole('button', { name: 'History' })).toBeInTheDocument();
    expect(screen.queryByText(/DSA Engine/i)).not.toBeInTheDocument();
    expect(screen.queryByText(/Visualizer/i)).not.toBeInTheDocument();

    expect(screen.getByRole('heading', { name: 'Analyze Document' })).toBeInTheDocument();
    expect(screen.getByRole('button', { name: 'Analyze Document' })).toBeInTheDocument();

    // Ensure all legacy separate analysis mode buttons are completely removed
    expect(screen.queryByText(/Local analysis/i)).not.toBeInTheDocument();
    expect(screen.queryByText(/Online-assisted analysis/i)).not.toBeInTheDocument();
    expect(screen.queryByText(/Manual Literature Review/i)).not.toBeInTheDocument();
    expect(screen.queryByText(/Automatic Reference Check/i)).not.toBeInTheDocument();

    // Live word count updates
    const textarea = screen.getByLabelText('Document text');
    fireEvent.change(textarea, { target: { value: 'One two three four five' } });
    expect(screen.getByTestId('live-word-count')).toHaveTextContent('5 words');

    // Analysis settings collapsed by default, expands with bibliography exclusion + semantic review enabled by default
    expect(screen.queryByText('Detect modified passages')).not.toBeInTheDocument();
    fireEvent.click(screen.getByRole('button', { name: /Analysis settings/i }));
    expect(screen.getByText('Detect modified passages')).toBeInTheDocument();
    expect(screen.getByLabelText(/Exclude bibliography section/i)).toBeChecked();
    expect(screen.getByLabelText(/Semantic paraphrase review/i)).toBeChecked();
    expect(
      screen.getByLabelText(/Exclude insignificant matches/i)
    ).toBeChecked();
    expect(
      screen.getByLabelText(/Minimum matching passage length/i)
    ).toHaveValue(8);
    fireEvent.click(screen.getByRole('button', { name: /Advanced settings/i }));
    expect(screen.getByLabelText('k-gram size (k)')).toHaveValue(5);

    // Recent reports shows at most 5 rows
    await waitFor(() => {
      expect(screen.getByText('Saved Paper 1')).toBeInTheDocument();
    });
    expect(screen.getByText('Saved Paper 5')).toBeInTheDocument();
    expect(screen.queryByText('Saved Paper 6')).not.toBeInTheDocument();

    // Navigate to Repository
    fireEvent.click(screen.getByRole('button', { name: 'Repository' }));
    await waitFor(() => {
      expect(screen.getByText('Attention Is All You Need')).toBeInTheDocument();
    });
    expect(screen.getByText(/Indexed words:/i)).toBeInTheDocument();

    // Navigate to History (shows all 6 saved reports + History Analytics KPIs)
    fireEvent.click(screen.getByRole('button', { name: 'History' }));
    expect(screen.getByRole('heading', { name: 'History' })).toBeInTheDocument();
    expect(screen.getByTestId('history-analytics-kpis')).toBeInTheDocument();
    expect(screen.getAllByText('Saved Paper 6').length).toBeGreaterThanOrEqual(1);
  });
});
