import React, { useEffect, useMemo, useRef, useState } from 'react';
import PassageInspector from '../components/PassageInspector';
import ReportAnalytics from '../components/ReportAnalytics';
import { formatSourceTypeLabel, getSemanticColor, getSourceColor } from '../components/HighlightPalette';
import { getExportReportUrl, uploadReference } from '../services/api';

function formatReportDate(isoString) {
  if (!isoString) return '';
  const d = new Date(isoString);
  if (Number.isNaN(d.getTime())) return isoString;
  return d.toLocaleString(undefined, {
    year: 'numeric',
    month: 'short',
    day: 'numeric',
    hour: '2-digit',
    minute: '2-digit',
  });
}

function formatRefStatus(status) {
  switch (status) {
    case 'indexed_local':
    case 'matched_local':
      return { label: 'Indexed (Local)', cls: 'indexed' };
    case 'retrieved_full_text':
      return { label: 'Retrieved Full Text', cls: 'indexed' };
    case 'metadata_only_paywalled':
      return { label: 'Paywalled / Metadata Only', cls: 'busy' };
    case 'retrieval_failed':
      return { label: 'Retrieval Failed', cls: 'failed' };
    case 'unresolved':
      return { label: 'Unresolved', cls: 'unavailable' };
    default:
      return { label: status || 'Unknown', cls: '' };
  }
}

function normalizeRefCoverage(raw) {
  if (!raw) return null;
  const total = Number(raw.total_references ?? raw.total_extracted ?? 0);
  const local = Number(raw.indexed_local_count ?? raw.matched_local_count ?? 0);
  const retrieved = Number(raw.retrieved_full_text_count ?? 0);
  const accessible = Number(raw.accessible_total_count ?? raw.full_text_available_count ?? (local + retrieved));
  const paywalled = Number(raw.metadata_only_paywalled_count ?? 0);
  const failed = Number(raw.retrieval_failed_count ?? 0);
  const unresolved = Number(raw.unresolved_count ?? 0);
  const entries = (raw.references || raw.entries || []).map((r, idx) => {
    const authorsVal = Array.isArray(r.resolved_authors) && r.resolved_authors.length > 0
      ? r.resolved_authors.join(', ')
      : (r.authors || r.extracted_authors || '');
    return {
      index: r.ref_number ?? r.index ?? (idx + 1),
      citation_key: r.citation_key || `[${r.ref_number ?? r.index ?? (idx + 1)}]`,
      title: r.resolved_title || r.extracted_title || r.raw_text || r.raw_citation || 'Untitled reference',
      authors: authorsVal,
      year: r.resolved_year ?? r.year ?? r.extracted_year ?? null,
      doi: r.resolved_doi || r.doi || r.extracted_doi || null,
      source_url: r.resolved_url || r.source_url || null,
      status: r.status || 'unresolved',
      detail: r.status_reason || r.detail || '',
      local_paper_id: r.local_paper_id || null,
    };
  });
  return {
    total,
    local,
    retrieved,
    accessible,
    paywalled,
    failed,
    unresolved,
    coverage_percent: Number(raw.coverage_percent ?? (total > 0 ? (accessible / total) * 100 : 0)),
    incomplete_coverage: Boolean(raw.incomplete_coverage ?? (total > 0 && accessible < total)),
    coverage_note:
      raw.coverage_note ||
      (total > 0 && accessible < total
        ? `${accessible} of ${total} cited references had accessible full text (${paywalled} paywalled/metadata-only, ${failed + unresolved} failed/unresolved). Similarity reflects only retrieved full-text sources.`
        : ''),
    entries,
  };
}

function deriveSemanticSources(report) {
  const existing = report?.semantic_review?.semantic_sources;
  if (Array.isArray(existing) && existing.length > 0) {
    return existing;
  }
  const matches = report?.semantic_matches || [];
  if (!matches.length) return [];
  const denom = Math.max(1, Number(report?.summary?.eligible_query_tokens || 1));
  const byDoc = new Map();
  for (const m of matches) {
    const did = m.doc_id || m.paper_title;
    if (!byDoc.has(did)) {
      byDoc.set(did, {
        doc_id: did,
        title: m.paper_title || did,
        authors: m.authors || [],
        year: m.year || null,
        doi: m.doi || null,
        source_url: m.source_url || null,
        source_type: m.source_type || 'uploaded_reference',
        matched_words: 0,
        semantic_passage_count: 0,
        paraphrase_candidate_count: 0,
        semantic_related_count: 0,
        max_cosine_similarity: 0,
        _cosSum: 0,
      });
    }
    const entry = byDoc.get(did);
    const wc = Number(m.word_count || (m.query_excerpt || '').trim().split(/\s+/).filter(Boolean).length || 0);
    const cos = Number(m.cosine_similarity || 0);
    entry.matched_words += wc;
    entry.semantic_passage_count += 1;
    if (m.category === 'paraphrase_candidate') entry.paraphrase_candidate_count += 1;
    else entry.semantic_related_count += 1;
    if (cos > entry.max_cosine_similarity) entry.max_cosine_similarity = cos;
    entry._cosSum += cos;
  }
  const list = Array.from(byDoc.values()).map((e) => ({
    ...e,
    semantic_share_percent: Number(Math.min(100, (e.matched_words / denom) * 100).toFixed(2)),
    avg_cosine_similarity: Number((e._cosSum / Math.max(1, e.semantic_passage_count)).toFixed(4)),
  }));
  list.sort(
    (a, b) =>
      b.matched_words - a.matched_words ||
      b.max_cosine_similarity - a.max_cosine_similarity ||
      String(a.doc_id).localeCompare(String(b.doc_id))
  );
  return list.map((item, idx) => ({
    ...item,
    rank: idx + 1,
    color_index: idx % 6,
  }));
}

export default function ReportPage({ report, onNavigate, onCorpusChanged }) {
  const [activeTab, setActiveTab] = useState('detailed'); // 'detailed' | 'analytics'
  const [showRefsDrawer, setShowRefsDrawer] = useState(false);
  const [matchTypeFilter, setMatchTypeFilter] = useState('all'); // 'all' | 'exact' | 'potential_modified'
  const [citationFilter, setCitationFilter] = useState('all'); // 'all' | 'uncited' | 'cited'
  const [showSemanticHighlights, setShowSemanticHighlights] = useState(true);
  const [sourceFilter, setSourceFilter] = useState('all'); // 'all' | doc_id
  const [semanticSourceFilter, setSemanticSourceFilter] = useState('all'); // 'all' | doc_id
  const [selectedPassageIds, setSelectedPassageIds] = useState([]);
  const [activePassageId, setActivePassageId] = useState(null);
  const [activeSemanticId, setActiveSemanticId] = useState(null);
  const [pendingJump, setPendingJump] = useState(null);
  const [uploadingRefKey, setUploadingRefKey] = useState(null);
  const [uploadedRefs, setUploadedRefs] = useState({});
  const [refUploadMessage, setRefUploadMessage] = useState('');
  const [refUploadError, setRefUploadError] = useState('');
  const refFileInputRef = useRef(null);
  const activeUploadRefObj = useRef(null);
  const refsSectionRef = useRef(null);
  const markRefs = useRef({});
  const semMarkRefs = useRef({});
  const segOffsetRefs = useRef([]);

  useEffect(() => {
    setActiveTab('detailed');
    setShowRefsDrawer(false);
    setMatchTypeFilter('all');
    setCitationFilter('all');
    setShowSemanticHighlights(true);
    setSourceFilter('all');
    setSemanticSourceFilter('all');
    setSelectedPassageIds([]);
    setActivePassageId(null);
    setActiveSemanticId(null);
    setPendingJump(null);
    setUploadedRefs({});
    setRefUploadMessage('');
    setRefUploadError('');
  }, [report?.report_id]);

  useEffect(() => {
    if (activeTab === 'detailed' && pendingJump) {
      const { passageId, semanticId, charStart } = pendingJump;
      setPendingJump(null);
      setTimeout(() => {
        if (semanticId && semMarkRefs.current[semanticId]) {
          if (typeof semMarkRefs.current[semanticId].scrollIntoView === 'function') {
            semMarkRefs.current[semanticId].scrollIntoView({ behavior: 'smooth', block: 'center' });
          }
          return;
        }
        if (passageId && markRefs.current[passageId]) {
          if (typeof markRefs.current[passageId].scrollIntoView === 'function') {
            markRefs.current[passageId].scrollIntoView({ behavior: 'smooth', block: 'center' });
          }
          return;
        }
        if (charStart != null && segOffsetRefs.current.length > 0) {
          const match =
            segOffsetRefs.current.find((item) => item.end > charStart) ||
            segOffsetRefs.current[segOffsetRefs.current.length - 1];
          if (match?.el && typeof match.el.scrollIntoView === 'function') {
            match.el.scrollIntoView({ behavior: 'smooth', block: 'center' });
          }
        }
      }, 30);
    }
  }, [activeTab, pendingJump]);

  const passageById = useMemo(() => {
    const map = {};
    for (const p of report?.passages || []) {
      map[p.passage_id] = p;
    }
    return map;
  }, [report]);

  const filteredPassages = useMemo(() => {
    return (report?.passages || []).filter((p) => {
      if (matchTypeFilter !== 'all' && p.match_type !== matchTypeFilter) return false;
      if (citationFilter !== 'all') {
        const cs = p.citation_status || 'uncited';
        if (cs !== citationFilter) return false;
      }
      if (sourceFilter !== 'all' && p.doc_id !== sourceFilter) return false;
      return true;
    });
  }, [report, matchTypeFilter, citationFilter, sourceFilter]);

  const visiblePassageIdSet = useMemo(
    () => new Set(filteredPassages.map((p) => p.passage_id)),
    [filteredPassages]
  );

  const semanticSources = useMemo(() => deriveSemanticSources(report), [report]);

  const semanticRankMap = useMemo(() => {
    const map = {};
    for (const s of semanticSources) {
      map[s.doc_id] = { rank: s.rank, color_index: s.color_index };
    }
    return map;
  }, [semanticSources]);

  const enrichedSemanticMatches = useMemo(() => {
    return (report?.semantic_matches || []).map((sm, idx) => {
      const info = semanticRankMap[sm.doc_id] || { rank: 1, color_index: 0 };
      return {
        ...sm,
        semantic_id: sm.semantic_id || `sem_${idx + 1}`,
        semantic_source_rank: sm.semantic_source_rank ?? info.rank,
        semantic_color_index: sm.semantic_color_index ?? info.color_index,
      };
    });
  }, [report, semanticRankMap]);

  const semanticById = useMemo(() => {
    const map = {};
    for (const sm of enrichedSemanticMatches) {
      map[sm.semantic_id] = sm;
    }
    return map;
  }, [enrichedSemanticMatches]);

  const visibleSemanticMatches = useMemo(() => {
    if (!showSemanticHighlights) return [];
    return enrichedSemanticMatches.filter((sm) => {
      if (citationFilter !== 'all' && (sm.citation_status || 'uncited') !== citationFilter) {
        return false;
      }
      if (semanticSourceFilter !== 'all' && sm.doc_id !== semanticSourceFilter) {
        return false;
      }
      return (
        typeof sm.query_char_start === 'number' &&
        typeof sm.query_char_end === 'number' &&
        sm.query_char_end > sm.query_char_start
      );
    });
  }, [enrichedSemanticMatches, showSemanticHighlights, citationFilter, semanticSourceFilter]);

  const pageBlocks = useMemo(() => {
    if (!report) return [];
    const spans = report.page_spans?.length
      ? report.page_spans
      : [{ page: 1, char_start: 0, char_end: (report.submitted_text || '').length }];
    const segments = report.highlight_segments || [];
    const fullText = report.submitted_text || '';

    return spans.map((ps) => {
      const pageSegs = [];
      for (const seg of segments) {
        const s = Math.max(seg.start, ps.char_start);
        const e = Math.min(seg.end, ps.char_end);
        if (e <= s) continue;
        const matchingIds = (seg.passage_ids || []).filter((id) => visiblePassageIdSet.has(id));
        const primary = matchingIds.length ? passageById[matchingIds[0]] : null;

        if (primary) {
          pageSegs.push({
            key: `${ps.page}-${s}-${e}`,
            start: s,
            end: e,
            text: fullText.slice(s, e),
            matchingIds,
            primary,
            semanticMatch: null,
          });
          continue;
        }

        // Overlay non-overlapping semantic highlights onto plain segments
        const overlappingSems = visibleSemanticMatches
          .filter((sm) => sm.query_char_end > s && sm.query_char_start < e)
          .sort((a, b) => a.query_char_start - b.query_char_start);

        if (!overlappingSems.length) {
          pageSegs.push({
            key: `${ps.page}-${s}-${e}`,
            start: s,
            end: e,
            text: fullText.slice(s, e),
            matchingIds: [],
            primary: null,
            semanticMatch: null,
          });
          continue;
        }

        let cursor = s;
        for (const sm of overlappingSems) {
          const hs = Math.max(cursor, sm.query_char_start);
          const he = Math.min(e, sm.query_char_end);
          if (he <= hs) continue;
          if (hs > cursor) {
            pageSegs.push({
              key: `${ps.page}-${cursor}-${hs}`,
              start: cursor,
              end: hs,
              text: fullText.slice(cursor, hs),
              matchingIds: [],
              primary: null,
              semanticMatch: null,
            });
          }
          pageSegs.push({
            key: `${ps.page}-sem-${sm.semantic_id}-${hs}-${he}`,
            start: hs,
            end: he,
            text: fullText.slice(hs, he),
            matchingIds: [],
            primary: null,
            semanticMatch: sm,
          });
          cursor = he;
        }
        if (cursor < e) {
          pageSegs.push({
            key: `${ps.page}-${cursor}-${e}`,
            start: cursor,
            end: e,
            text: fullText.slice(cursor, e),
            matchingIds: [],
            primary: null,
            semanticMatch: null,
          });
        }
      }
      return { page: ps.page, segments: pageSegs };
    });
  }, [report, visiblePassageIdSet, passageById, visibleSemanticMatches]);

  const inspectedPassages = useMemo(() => {
    if (selectedPassageIds.length > 0) {
      return selectedPassageIds.map((id) => passageById[id]).filter(Boolean);
    }
    return [];
  }, [selectedPassageIds, passageById]);

  const activeSemanticMatch = useMemo(() => {
    if (!activeSemanticId) return null;
    return semanticById[activeSemanticId] || null;
  }, [activeSemanticId, semanticById]);

  const activeFilterIndex = useMemo(() => {
    if (!activePassageId) return -1;
    return filteredPassages.findIndex((p) => p.passage_id === activePassageId);
  }, [filteredPassages, activePassageId]);

  if (!report) {
    return (
      <div className="page-narrow">
        <div className="panel">
          <h1 className="page-title" style={{ marginBottom: 8 }}>
            No report selected
          </h1>
          <p style={{ color: 'var(--text-secondary)', marginTop: 0 }}>
            Analyze a document or open a saved report from History to review highlighted passages and
            matching sources.
          </p>
          <div style={{ display: 'flex', gap: 10 }}>
            <button
              type="button"
              className="btn btn-primary"
              onClick={() => onNavigate?.('dashboard')}
            >
              Analyze Document
            </button>
            <button
              type="button"
              className="btn btn-secondary"
              onClick={() => onNavigate?.('history')}
            >
              Open history
            </button>
          </div>
        </div>
      </div>
    );
  }

  const { summary, exclusions, algorithm_metrics: metrics, ranked_sources: sources } = report;
  const activeSourceObj =
    sourceFilter !== 'all' ? sources.find((s) => s.doc_id === sourceFilter) : null;
  const coverage = report.coverage || null;
  const refsCov = normalizeRefCoverage(report.references_coverage);
  const refEntries = refsCov?.entries || [];
  const semReview = report.semantic_review || null;
  const semMatches = enrichedSemanticMatches;
  const hasCitationInfo =
    (report.passages || []).some((p) => Boolean(p.citation_status)) ||
    semMatches.some((sm) => Boolean(sm.citation_status));
  const citedCount = (report.passages || []).filter((p) => p.citation_status === 'cited').length;
  const uncitedCount = (report.passages || []).length - citedCount;

  const isUnifiedOrOnline =
    report.analysis_mode === 'unified' ||
    report.analysis_mode === 'online_assisted' ||
    coverage?.analysis_mode === 'unified' ||
    coverage?.analysis_mode === 'online_assisted';

  function scrollToPassage(passageId) {
    const el = markRefs.current[passageId];
    if (el && typeof el.scrollIntoView === 'function') {
      el.scrollIntoView({ behavior: 'smooth', block: 'center' });
    }
  }

  function scrollToSemantic(semanticId) {
    const el = semMarkRefs.current[semanticId];
    if (el && typeof el.scrollIntoView === 'function') {
      el.scrollIntoView({ behavior: 'smooth', block: 'center' });
    }
  }

  function handleSegmentClick(matchingIds) {
    if (!matchingIds.length) return;
    setActiveSemanticId(null);
    setSelectedPassageIds(matchingIds);
    setActivePassageId(matchingIds[0]);
  }

  function handleSemanticHighlightClick(semanticId) {
    if (!semanticId) return;
    setSelectedPassageIds([]);
    setActivePassageId(null);
    setActiveSemanticId(semanticId);
  }

  function handleSourceSelect(docId) {
    const nextFilter = sourceFilter === docId ? 'all' : docId;
    setSourceFilter(nextFilter);
    setActiveSemanticId(null);
    if (nextFilter === 'all') {
      setSelectedPassageIds([]);
      setActivePassageId(null);
      return;
    }
    const firstMatch = (report.passages || []).find(
      (p) =>
        p.doc_id === docId &&
        (matchTypeFilter === 'all' || p.match_type === matchTypeFilter) &&
        (citationFilter === 'all' || (p.citation_status || 'uncited') === citationFilter)
    );
    if (firstMatch) {
      setSelectedPassageIds([firstMatch.passage_id]);
      setActivePassageId(firstMatch.passage_id);
      setTimeout(() => scrollToPassage(firstMatch.passage_id), 0);
    }
  }

  function handleSemanticSourceSelect(docId) {
    const nextFilter = semanticSourceFilter === docId ? 'all' : docId;
    setSemanticSourceFilter(nextFilter);
    setShowSemanticHighlights(true);
    setSelectedPassageIds([]);
    setActivePassageId(null);
    if (nextFilter === 'all') {
      setActiveSemanticId(null);
      return;
    }
    const firstSem = semMatches.find(
      (sm) =>
        sm.doc_id === docId &&
        (citationFilter === 'all' || (sm.citation_status || 'uncited') === citationFilter)
    );
    if (firstSem) {
      setActiveSemanticId(firstSem.semantic_id);
      setTimeout(() => scrollToSemantic(firstSem.semantic_id), 0);
    }
  }

  function handleStepPassage(delta) {
    if (!filteredPassages.length) return;
    let nextIdx;
    if (activeFilterIndex === -1) {
      nextIdx = delta > 0 ? 0 : filteredPassages.length - 1;
    } else {
      nextIdx = (activeFilterIndex + delta + filteredPassages.length) % filteredPassages.length;
    }
    const target = filteredPassages[nextIdx];
    setActiveSemanticId(null);
    setSelectedPassageIds([target.passage_id]);
    setActivePassageId(target.passage_id);
    scrollToPassage(target.passage_id);
  }

  function handleClearSelection() {
    setSelectedPassageIds([]);
    setActivePassageId(null);
    setActiveSemanticId(null);
  }

  function handleJumpFromAnalytics({ passageId, semanticId, charStart }) {
    setMatchTypeFilter('all');
    setCitationFilter('all');
    setSourceFilter('all');
    setSemanticSourceFilter('all');
    if (semanticId) {
      setShowSemanticHighlights(true);
      setSelectedPassageIds([]);
      setActivePassageId(null);
      setActiveSemanticId(semanticId);
    } else if (passageId) {
      setActiveSemanticId(null);
      setSelectedPassageIds([passageId]);
      setActivePassageId(passageId);
    }
    setPendingJump({
      passageId: passageId || null,
      semanticId: semanticId || null,
      charStart: charStart ?? null,
    });
    setActiveTab('detailed');
  }

  function triggerRefPdfUpload(refEntry) {
    activeUploadRefObj.current = refEntry;
    setRefUploadError('');
    setRefUploadMessage('');
    if (refFileInputRef.current) {
      refFileInputRef.current.value = '';
      refFileInputRef.current.click();
    }
  }

  async function handleRefFileChosen(e) {
    const file = e.target.files?.[0];
    const refEntry = activeUploadRefObj.current;
    if (!file || !refEntry) return;

    const key = refEntry.citation_key || String(refEntry.index);
    setUploadingRefKey(key);
    setRefUploadError('');
    setRefUploadMessage('');

    try {
      const fd = new FormData();
      fd.append('file', file);
      fd.append('title', refEntry.title || file.name);
      if (refEntry.authors) fd.append('authors', refEntry.authors);
      if (refEntry.year) fd.append('year', String(refEntry.year));
      if (refEntry.doi) fd.append('doi', refEntry.doi);
      const result = await uploadReference(fd);
      setUploadedRefs((prev) => ({ ...prev, [key]: result.id || true }));
      setRefUploadMessage(
        `Indexed "${refEntry.title || file.name}" into your local repository. Re-run Analyze Document to include it in similarity scoring.`
      );
      onCorpusChanged?.();
    } catch (err) {
      setRefUploadError(err.message || 'Failed to upload reference PDF.');
    } finally {
      setUploadingRefKey(null);
    }
  }

  const hasMultiplePages = pageBlocks.length > 1;
  markRefs.current = {};
  semMarkRefs.current = {};
  segOffsetRefs.current = [];
  const refsIncomplete = Boolean(refsCov && refsCov.total > 0 && refsCov.incomplete_coverage);
  const onlineIncomplete = Boolean(coverage?.provider_search_incomplete);
  const hasAnyWarning = refsIncomplete || onlineIncomplete;
  const coverageHeading = refsIncomplete && onlineIncomplete
    ? 'Incomplete reference coverage — some cited references could not be retrieved; broader online search was also partial'
    : refsIncomplete
    ? 'Incomplete reference coverage — some cited references could not be retrieved'
    : onlineIncomplete && refsCov && refsCov.total > 0
    ? 'All cited references retrieved — broader online search reached its time limit'
    : onlineIncomplete
    ? 'Broader online search was partial (time or provider limit reached)'
    : 'Source discovery & retrieval coverage';
  const coverageBodyNote = refsIncomplete
    ? refsCov?.coverage_note ||
      'Some cited references could not be retrieved (e.g., paywalled). Similarity scores reflect only retrieved full-text sources.'
    : onlineIncomplete && refsCov && refsCov.total > 0
    ? `All ${refsCov.accessible} of ${refsCov.total} cited references were retrieved and compared. Broader uncited online search stopped early due to the configured time budget; results reflect all compared local and retrieved full-text sources.`
    : coverage?.transparency_note ||
      'Similarity scores reflect only papers whose full text was legally retrieved and compared. Metadata or abstracts are never counted as full text.';

  const overallContentPct = Number(
    summary.overall_content_similarity_percent ?? summary.overall_similarity_percent ?? 0
  );
  const verifiedTextualPct = Number(
    summary.textual_similarity_percent ??
      Number(summary.exact_similarity_percent || 0) +
        Number(summary.additional_approx_similarity_percent || 0)
  );
  const semOnlyPct = Number(
    summary.semantic_only_similarity_percent ??
      report.analytics?.similarity_distribution?.semantic_only_percent ??
      semReview?.semantic_similarity_percent ??
      0
  );
  const unmatchedPct = Number(
    summary.unmatched_content_percent ??
      report.analytics?.similarity_distribution?.unmatched_percent ??
      Math.max(0, 100 - overallContentPct)
  );
  const distinctMatchedSources = Number(
    summary.total_matching_sources_count ??
      new Set([
        ...(sources || []).map((s) => s.doc_id),
        ...(semanticSources || []).map((s) => s.doc_id),
      ]).size
  );
  const unavailableRefsCount = refsCov ? refsCov.paywalled + refsCov.failed + refsCov.unresolved : 0;

  function openUnavailableReferencesPanel() {
    setActiveTab('detailed');
    setShowRefsDrawer(true);
    setTimeout(() => {
      if (refsSectionRef.current && typeof refsSectionRef.current.scrollIntoView === 'function') {
        refsSectionRef.current.scrollIntoView({ behavior: 'smooth', block: 'start' });
      }
    }, 30);
  }

  return (
    <div>
      {/* Hidden file picker for legally obtained paywalled reference PDFs */}
      <input
        ref={refFileInputRef}
        type="file"
        accept=".pdf,.docx,.txt"
        style={{ display: 'none' }}
        onChange={handleRefFileChosen}
      />

      {/* Report Top Header */}
      <div className="report-topbar">
        <div>
          <h1 className="page-title">{report.submission_title}</h1>
          <div className="report-meta">
            {report.submission_format.toUpperCase()} · {report.page_count}{' '}
            {report.page_count === 1 ? 'page' : 'pages'} ·{' '}
            {report.analysis_mode === 'unified'
              ? 'Unified analysis'
              : isUnifiedOrOnline
              ? 'Combined analysis'
              : 'Repository analysis'}{' '}
            · {formatReportDate(report.created_at)}
          </div>
        </div>
        <div className="no-print" style={{ display: 'flex', gap: 8, flexWrap: 'wrap' }}>
          <a
            href={getExportReportUrl(report.report_id)}
            download={`scholartrace_report_${report.report_id}.json`}
            className="btn btn-secondary btn-sm"
          >
            Export JSON
          </a>
          <button
            type="button"
            className="btn btn-secondary btn-sm"
            onClick={() => window.print()}
          >
            Print
          </button>
        </div>
      </div>

      {/* Report Tabs: Strictly Two Tabs — Detailed report | Analytics */}
      <div className="tab-bar no-print" role="tablist" aria-label="Report views">
        <button
          type="button"
          role="tab"
          aria-selected={activeTab === 'detailed'}
          className={`tab-btn ${activeTab === 'detailed' ? 'active' : ''}`}
          onClick={() => setActiveTab('detailed')}
        >
          Detailed report
        </button>
        <button
          type="button"
          role="tab"
          aria-selected={activeTab === 'analytics'}
          className={`tab-btn ${activeTab === 'analytics' ? 'active' : ''}`}
          onClick={() => setActiveTab('analytics')}
        >
          Analytics
        </button>
      </div>

      {/* Coverage & Transparency Banner */}
      {(isUnifiedOrOnline || refsCov) && (coverage || refsCov) && (
        <section
          className={`coverage-panel ${refsIncomplete ? 'incomplete' : onlineIncomplete ? 'partial-online' : ''}`}
          aria-label="Source discovery and retrieval coverage"
          data-testid="coverage-panel"
        >
          <div className="coverage-header">
            <strong data-testid="coverage-heading">{coverageHeading}</strong>
            {coverage?.providers_searched?.length > 0 && (
              <span>Providers searched: {coverage.providers_searched.join(', ')}</span>
            )}
          </div>
          <div className="coverage-metrics">
            {refsCov && refsCov.total > 0 && (
              <>
                <span>
                  References retrieved (full text):{' '}
                  <strong>
                    {refsCov.accessible} / {refsCov.total} (
                    {refsCov.coverage_percent.toFixed(1)}%)
                  </strong>
                </span>
                <span>
                  Paywalled / metadata only:{' '}
                  <strong>{refsCov.paywalled}</strong>
                </span>
              </>
            )}
            {coverage && (
              <>
                <span>
                  Online candidates: <strong>{coverage.unique_candidates ?? 0}</strong>
                </span>
                {coverage.indexed_papers_at_start != null && (
                  <span>
                    Local papers at start: <strong>{coverage.indexed_papers_at_start}</strong>
                  </span>
                )}
                <span>
                  Papers retrieved: <strong>{coverage.papers_retrieved ?? 0}</strong>
                  {coverage.papers_newly_indexed > 0 && (
                    <> ({coverage.papers_newly_indexed} newly indexed)</>
                  )}
                </span>
                <span>
                  Papers compared:{' '}
                  <strong>{coverage.papers_compared ?? metrics.total_indexed_docs}</strong>
                </span>
              </>
            )}
          </div>
          {onlineIncomplete && (coverage?.provider_warnings || []).length > 0 && (
            <div className="coverage-warning">
              Broader online search note: {coverage.provider_warnings.join(' · ')}
            </div>
          )}
          <p className="coverage-note">
            {coverageBodyNote}
            {refsIncomplete && (
              <>
                {' '}
                <button
                  type="button"
                  className="link-btn"
                  style={{ fontSize: '0.79rem' }}
                  onClick={openUnavailableReferencesPanel}
                >
                  Review unavailable references &amp; upload PDFs
                </button>
              </>
            )}
          </p>
        </section>
      )}

      {/* Active Exclusions Notice */}
      {(exclusions.exclude_bibliography || exclusions.exclude_quotes) && (
        <div className="notice">
          <strong>Active exclusions:</strong>{' '}
          {exclusions.exclude_bibliography &&
            `Bibliography excluded (${exclusions.excluded_bibliography_tokens} words; appendix preserved). `}
          {exclusions.exclude_quotes &&
            `Quoted text excluded (${exclusions.excluded_quote_tokens} words). `}
          {summary.denominator_note}
        </div>
      )}

      {activeTab === 'analytics' ? (
        <ReportAnalytics report={report} onJumpToPassage={handleJumpFromAnalytics} />
      ) : (
        /* Detailed Report View: Collapsible References Summary + 70 / 30 Document Review Layout */
        <>
          {refsCov && refsCov.total > 0 && (
            <section
              ref={refsSectionRef}
              className="panel refs-collapsible-panel no-print"
              data-testid="references-collapsible-section"
              aria-label="Cited references and unavailable sources"
            >
              <button
                type="button"
                className="refs-collapsible-toggle"
                aria-expanded={showRefsDrawer}
                onClick={() => setShowRefsDrawer((v) => !v)}
                data-testid="toggle-references-drawer"
              >
                <div className="refs-collapsible-summary">
                  <span className="refs-caret" aria-hidden="true">
                    {showRefsDrawer ? '▾' : '▸'}
                  </span>
                  <strong>
                    Cited references ({refsCov.accessible} / {refsCov.total} full text retrieved ·{' '}
                    {refsCov.coverage_percent.toFixed(1)}%)
                  </strong>
                  {unavailableRefsCount > 0 ? (
                    <span className="status-badge busy">
                      {unavailableRefsCount} unavailable / paywalled
                    </span>
                  ) : (
                    <span className="status-badge indexed">All full texts retrieved</span>
                  )}
                </div>
                <span className="refs-collapsible-action">
                  {showRefsDrawer
                    ? 'Hide reference details'
                    : unavailableRefsCount > 0
                    ? 'Inspect & upload legal PDFs'
                    : 'View reference details'}
                </span>
              </button>

              {showRefsDrawer && (
                <div className="refs-collapsible-body" data-testid="references-coverage-panel">
                  <div className="section-header" style={{ marginBottom: 12 }}>
                    <p className="analytics-sub" style={{ margin: 0 }}>
                      Paywalled or access-restricted references are never bypassed. Upload legally
                      obtained PDF copies directly below or via the{' '}
                      <button
                        type="button"
                        className="link-btn"
                        style={{ fontSize: '0.82rem' }}
                        onClick={() => onNavigate?.('repository')}
                      >
                        Repository
                      </button>
                      .
                    </p>
                  </div>

                  {refUploadMessage && (
                    <div className="notice notice-success" role="status">
                      {refUploadMessage}
                    </div>
                  )}
                  {refUploadError && (
                    <div className="notice notice-error" role="alert">
                      {refUploadError}
                    </div>
                  )}

                  <div className="kpi-grid" style={{ marginBottom: 14 }}>
                    <div className="kpi-card">
                      <div className="kpi-label">Extracted references</div>
                      <div className="kpi-value">{refsCov.total}</div>
                    </div>
                    <div className="kpi-card">
                      <div className="kpi-label">Local repository match</div>
                      <div className="kpi-value">{refsCov.local}</div>
                    </div>
                    <div className="kpi-card">
                      <div className="kpi-label">Retrieved full text</div>
                      <div className="kpi-value">{refsCov.retrieved}</div>
                    </div>
                    <div className="kpi-card">
                      <div className="kpi-label">Paywalled / metadata only</div>
                      <div className="kpi-value">{refsCov.paywalled}</div>
                    </div>
                    <div className="kpi-card">
                      <div className="kpi-label">Failed / unresolved</div>
                      <div className="kpi-value">{refsCov.failed + refsCov.unresolved}</div>
                    </div>
                  </div>

                  <div className="table-wrap">
                    <table className="data-table">
                      <thead>
                        <tr>
                          <th>Ref</th>
                          <th>Title &amp; Authors</th>
                          <th className="col-num">Year</th>
                          <th>Status</th>
                          <th>Link</th>
                          <th className="col-action">Repository</th>
                        </tr>
                      </thead>
                      <tbody>
                        {refEntries.map((r) => {
                          const key = r.citation_key || String(r.index);
                          const wasUploaded = Boolean(uploadedRefs[key]);
                          const st = wasUploaded
                            ? { label: 'Uploaded & Indexed', cls: 'indexed' }
                            : formatRefStatus(r.status);
                          const needsUpload =
                            !wasUploaded &&
                            r.status !== 'indexed_local' &&
                            r.status !== 'matched_local' &&
                            r.status !== 'retrieved_full_text';
                          return (
                            <tr key={key}>
                              <td className="mono" style={{ whiteSpace: 'nowrap', fontWeight: 600 }}>
                                {r.citation_key}
                              </td>
                              <td>
                                <div style={{ fontWeight: 500, lineHeight: 1.35 }}>{r.title}</div>
                                <div style={{ fontSize: '0.78rem', color: 'var(--text-secondary)', marginTop: 2 }}>
                                  {r.authors || 'Unknown authors'}
                                  {r.doi ? ` · DOI: ${r.doi}` : ''}
                                </div>
                                {r.detail && (
                                  <div style={{ fontSize: '0.76rem', color: 'var(--text-secondary)', marginTop: 2 }}>
                                    {r.detail}
                                  </div>
                                )}
                              </td>
                              <td className="col-num">{r.year || '—'}</td>
                              <td>
                                <span className={`status-badge ${st.cls}`}>{st.label}</span>
                              </td>
                              <td style={{ whiteSpace: 'nowrap', fontSize: '0.8rem' }}>
                                {r.source_url ? (
                                  <a href={r.source_url} target="_blank" rel="noopener noreferrer">
                                    Open
                                  </a>
                                ) : r.doi ? (
                                  <a
                                    href={`https://doi.org/${encodeURIComponent(r.doi)}`}
                                    target="_blank"
                                    rel="noopener noreferrer"
                                  >
                                    DOI
                                  </a>
                                ) : (
                                  '—'
                                )}
                              </td>
                              <td className="col-action">
                                {needsUpload ? (
                                  <button
                                    type="button"
                                    className="btn btn-secondary btn-sm"
                                    disabled={uploadingRefKey === key}
                                    onClick={() => triggerRefPdfUpload(r)}
                                  >
                                    {uploadingRefKey === key ? 'Uploading…' : 'Upload PDF'}
                                  </button>
                                ) : (
                                  <span style={{ fontSize: '0.78rem', color: 'var(--text-secondary)' }}>
                                    In corpus
                                  </span>
                                )}
                              </td>
                            </tr>
                          );
                        })}
                      </tbody>
                    </table>
                  </div>
                </div>
              )}
            </section>
          )}

          <div className="report-workspace">
          {/* Left Section (~70%): Document Reader + Separate Semantic Passage Review */}
          <div>
            <div className="report-doc-toolbar no-print">
              <div style={{ display: 'flex', alignItems: 'center', gap: 10, flexWrap: 'wrap' }}>
                <div className="filter-group" role="group" aria-label="Filter passage matches">
                  <button
                    type="button"
                    className={`filter-btn ${matchTypeFilter === 'all' ? 'active' : ''}`}
                    onClick={() => setMatchTypeFilter('all')}
                  >
                    All ({report.passages.length})
                  </button>
                  <button
                    type="button"
                    className={`filter-btn ${matchTypeFilter === 'exact' ? 'active' : ''}`}
                    onClick={() => setMatchTypeFilter('exact')}
                  >
                    Exact ({summary.exact_passage_count})
                  </button>
                  <button
                    type="button"
                    className={`filter-btn ${matchTypeFilter === 'potential_modified' ? 'active' : ''}`}
                    onClick={() => setMatchTypeFilter('potential_modified')}
                  >
                    Modified ({summary.modified_passage_count})
                  </button>
                </div>

                {hasCitationInfo && report.passages.length > 0 && (
                  <div className="filter-group" role="group" aria-label="Filter by citation status">
                    <button
                      type="button"
                      className={`filter-btn ${citationFilter === 'all' ? 'active' : ''}`}
                      onClick={() => setCitationFilter('all')}
                    >
                      All citations
                    </button>
                    <button
                      type="button"
                      className={`filter-btn ${citationFilter === 'uncited' ? 'active' : ''}`}
                      onClick={() => setCitationFilter('uncited')}
                    >
                      Uncited ({uncitedCount})
                    </button>
                    <button
                      type="button"
                      className={`filter-btn ${citationFilter === 'cited' ? 'active' : ''}`}
                      onClick={() => setCitationFilter('cited')}
                    >
                      Cited ({citedCount})
                    </button>
                  </div>
                )}

                {semMatches.length > 0 && (
                  <button
                    type="button"
                    className={`filter-btn semantic-toggle-btn ${showSemanticHighlights ? 'active' : ''}`}
                    aria-pressed={showSemanticHighlights}
                    onClick={() => setShowSemanticHighlights((v) => !v)}
                    data-testid="toggle-semantic-highlights"
                  >
                    <span className="semantic-swatch-dot" />
                    Semantic ({semMatches.length})
                  </button>
                )}

                {activeSourceObj && (
                  <span style={{ fontSize: '0.82rem', color: 'var(--text-secondary)' }}>
                    Source [{activeSourceObj.rank}] ·{' '}
                    <button
                      type="button"
                      className="link-btn"
                      style={{ fontSize: '0.82rem' }}
                      onClick={() => setSourceFilter('all')}
                    >
                      Clear filter
                    </button>
                  </span>
                )}

                {semanticSourceFilter !== 'all' && (
                  <span style={{ fontSize: '0.82rem', color: 'var(--text-secondary)' }}>
                    Semantic source [S
                    {semanticSources.find((s) => s.doc_id === semanticSourceFilter)?.rank || 1}] ·{' '}
                    <button
                      type="button"
                      className="link-btn"
                      style={{ fontSize: '0.82rem' }}
                      onClick={() => setSemanticSourceFilter('all')}
                    >
                      Clear filter
                    </button>
                  </span>
                )}
              </div>

              {filteredPassages.length > 0 && (
                <div className="passage-nav">
                  <span>
                    {activeFilterIndex >= 0
                      ? `Passage ${activeFilterIndex + 1} of ${filteredPassages.length}`
                      : `${filteredPassages.length} matching ${
                          filteredPassages.length === 1 ? 'passage' : 'passages'
                        }`}
                  </span>
                  <button
                    type="button"
                    className="btn btn-secondary btn-sm"
                    onClick={() => handleStepPassage(-1)}
                    aria-label="Previous matching passage"
                  >
                    Prev
                  </button>
                  <button
                    type="button"
                    className="btn btn-secondary btn-sm"
                    onClick={() => handleStepPassage(1)}
                    aria-label="Next matching passage"
                  >
                    Next
                  </button>
                </div>
              )}
            </div>

            <article
              className="document-canvas"
              data-testid="highlighted-document"
              aria-label="Submitted document text"
            >
              {pageBlocks.map((pb) => (
                <div key={pb.page}>
                  {hasMultiplePages && <div className="page-divider">Page {pb.page}</div>}
                  {pb.segments.map((seg) => {
                    if (seg.semanticMatch) {
                      const sm = seg.semanticMatch;
                      const semColor = getSemanticColor(sm.semantic_color_index);
                      const isSelected = activeSemanticId === sm.semantic_id;
                      const isPara = sm.category === 'paraphrase_candidate';
                      return (
                        <mark
                          key={seg.key}
                          ref={(el) => {
                            if (el && !semMarkRefs.current[sm.semantic_id]) {
                              semMarkRefs.current[sm.semantic_id] = el;
                            }
                          }}
                          role="button"
                          tabIndex={0}
                          data-testid={`semantic-highlight-${sm.semantic_id}`}
                          className={`highlight-mark semantic ${isSelected ? 'selected' : ''}`}
                          style={{
                            backgroundColor: semColor.bg,
                            borderBottomColor: semColor.dot,
                          }}
                          title={`${sm.paper_title} (${
                            isPara ? 'Paraphrase candidate' : 'Semantically related'
                          }, Cosine ${Number(sm.cosine_similarity || 0).toFixed(2)}) — Click to inspect side-by-side`}
                          onClick={() => handleSemanticHighlightClick(sm.semantic_id)}
                          onKeyDown={(e) => {
                            if (e.key === 'Enter' || e.key === ' ') {
                              e.preventDefault();
                              handleSemanticHighlightClick(sm.semantic_id);
                            }
                          }}
                        >
                          {seg.text}
                          <sup
                            className="source-ref-num semantic"
                            style={{
                              backgroundColor: semColor.bg,
                              border: `1px solid ${semColor.border}`,
                              color: semColor.text,
                            }}
                          >
                            S{sm.semantic_source_rank || 1}
                          </sup>
                        </mark>
                      );
                    }
                    if (!seg.primary) {
                      return (
                        <span
                          key={seg.key}
                          ref={(el) => {
                            if (el) segOffsetRefs.current.push({ start: seg.start, end: seg.end, el });
                          }}
                        >
                          {seg.text}
                        </span>
                      );
                    }
                    const color = getSourceColor(seg.primary.color_index);
                    const isSelected = seg.matchingIds.includes(activePassageId);
                    const isModified = seg.primary.match_type === 'potential_modified';
                    const distinctRanks = Array.from(
                      new Set(
                        seg.matchingIds
                          .map((id) => passageById[id]?.source_rank)
                          .filter((r) => r != null)
                      )
                    ).sort((a, b) => a - b);

                    return (
                      <mark
                        key={seg.key}
                        ref={(el) => {
                          if (el) {
                            for (const id of seg.matchingIds) {
                              if (!markRefs.current[id]) {
                                markRefs.current[id] = el;
                              }
                            }
                          }
                        }}
                        role="button"
                        tabIndex={0}
                        data-testid={`highlight-segment-${seg.primary.passage_id}`}
                        className={`highlight-mark ${isSelected ? 'selected' : ''} ${
                          isModified ? 'modified' : ''
                        }`}
                        style={{ backgroundColor: color.bg }}
                        title={`${seg.primary.paper_title} (${
                          isModified ? 'Modified passage' : 'Exact match'
                        }${
                          seg.primary.citation_status === 'cited' ? ', Cited' : ''
                        }) — Click to inspect`}
                        onClick={() => handleSegmentClick(seg.matchingIds)}
                        onKeyDown={(e) => {
                          if (e.key === 'Enter' || e.key === ' ') {
                            e.preventDefault();
                            handleSegmentClick(seg.matchingIds);
                          }
                        }}
                      >
                        {seg.text}
                        <sup
                          className="source-ref-num"
                          style={{
                            backgroundColor: color.bg,
                            border: `1px solid ${color.border}`,
                            color: color.text,
                          }}
                        >
                          {distinctRanks.join(', ')}
                        </sup>
                      </mark>
                    );
                  })}
                </div>
              ))}
            </article>

            {report.highlighting_note && (
              <p className="doc-footnote">{report.highlighting_note}</p>
            )}

            {/* Separate Semantic Passage Review Section */}
            {semMatches.length > 0 && (
              <section
                className="panel"
                style={{ marginTop: 20 }}
                aria-label="Semantic passage review"
                data-testid="semantic-review-section"
              >
                <div className="section-header">
                  <div>
                    <h2 className="section-heading">
                      Semantic passage review ({semMatches.length}{' '}
                      {semMatches.length === 1 ? 'passage' : 'passages'})
                    </h2>
                    <p className="analytics-sub">
                      Reported separately from textual similarity. Highlights paraphrased or
                      semantically close passages for human academic review.
                    </p>
                  </div>
                  {semReview?.embedding_backend && (
                    <span className="status-badge">{semReview.embedding_backend}</span>
                  )}
                </div>

                <div className="semantic-list">
                  {semMatches.map((sm) => (
                    <div key={sm.semantic_id} className="semantic-card">
                      <div className="semantic-card-head">
                        <div>
                          <div style={{ fontWeight: 600, fontSize: '0.88rem' }}>
                            {sm.paper_title}
                          </div>
                          <div style={{ fontSize: '0.78rem', color: 'var(--text-secondary)' }}>
                            {(sm.authors || []).slice(0, 3).join(', ') || 'Unknown authors'}
                            {sm.year ? ` (${sm.year})` : ''}
                            {sm.doi ? ` · DOI: ${sm.doi}` : ''}
                            {sm.source_url && (
                              <>
                                {' · '}
                                <a href={sm.source_url} target="_blank" rel="noopener noreferrer">
                                  Source
                                </a>
                              </>
                            )}
                          </div>
                        </div>
                        <div style={{ display: 'flex', gap: 6, alignItems: 'center', flexWrap: 'wrap' }}>
                          <span
                            className={`status-badge ${
                              sm.category === 'paraphrase_candidate' ? 'busy' : 'available'
                            }`}
                          >
                            {sm.category === 'paraphrase_candidate'
                              ? 'Paraphrase candidate'
                              : 'Semantically related'}
                          </span>
                          <span className="status-badge">
                            Cosine {Number(sm.cosine_similarity || 0).toFixed(2)}
                          </span>
                          {sm.citation_status && (
                            <span
                              className={`citation-badge ${
                                sm.citation_status === 'cited' ? 'cited' : 'uncited'
                              }`}
                            >
                              {sm.citation_status === 'cited'
                                ? `Cited${sm.citation_marker ? ` (${sm.citation_marker})` : ''}`
                                : 'Uncited'}
                            </span>
                          )}
                          <button
                            type="button"
                            className="link-btn"
                            style={{ fontSize: '0.78rem' }}
                            onClick={() => {
                              setShowSemanticHighlights(true);
                              setSemanticSourceFilter('all');
                              handleSemanticHighlightClick(sm.semantic_id);
                              setTimeout(() => scrollToSemantic(sm.semantic_id), 20);
                            }}
                          >
                            Highlight in text
                          </button>
                        </div>
                      </div>

                      <div className="excerpt-compare-grid" style={{ marginTop: 10 }}>
                        <div>
                          <div className="excerpt-label">
                            <span>Submitted passage</span>
                            <span>p. {sm.query_page_start || 1}</span>
                          </div>
                          <div className="excerpt-box">{sm.query_excerpt}</div>
                        </div>
                        <div>
                          <div className="excerpt-label">
                            <span>Reference passage</span>
                            <span>p. {sm.source_page_start || 1}</span>
                          </div>
                          <div className="excerpt-box">{sm.source_excerpt}</div>
                        </div>
                      </div>
                    </div>
                  ))}
                </div>
              </section>
            )}
          </div>

          {/* Right Section (~30%): Summary, Inspector, Ranked Sources */}
          <aside className="report-sidebar" aria-label="Similarity summary and sources">
            {/* Compact Summary Block — Overall Content Similarity (union-deduplicated) */}
            <div className="summary-box">
              <div className="summary-score-row">
                <span className="summary-score-label">Overall content similarity</span>
                <span
                  className="summary-score-value"
                  data-testid="overall-similarity-value"
                >
                  {overallContentPct.toFixed(2)}%
                </span>
              </div>

              <dl className="summary-metrics">
                <dt>Verified textual</dt>
                <dd data-testid="textual-similarity-value">
                  {verifiedTextualPct.toFixed(1)}% ({summary.exact_similarity_percent.toFixed(1)}%
                  {' '}exact · +{summary.additional_approx_similarity_percent.toFixed(1)}% mod)
                </dd>

                <dt>Semantic-only (review)</dt>
                <dd data-testid="semantic-similarity-value">
                  {semOnlyPct.toFixed(1)}% ({semReview?.semantic_match_count ?? semMatches.length})
                </dd>

                <dt>Unmatched content</dt>
                <dd data-testid="unmatched-content-value">{unmatchedPct.toFixed(1)}%</dd>

                <dt>Matched / eligible words</dt>
                <dd>
                  {summary.unique_total_matched_tokens.toLocaleString()} /{' '}
                  {summary.eligible_query_tokens.toLocaleString()}
                </dd>

                <dt>Matching sources</dt>
                <dd>
                  {distinctMatchedSources}
                  {semanticSources.length > 0 && (
                    <span style={{ color: 'var(--text-secondary)', fontWeight: 400 }}>
                      {' '}({sources.length} textual, {semanticSources.length} semantic)
                    </span>
                  )}
                </dd>

                {refsCov && refsCov.total > 0 && (
                  <>
                    <dt>References full text</dt>
                    <dd>
                      {refsCov.accessible} / {refsCov.total}
                    </dd>
                  </>
                )}
              </dl>
            </div>

            {/* Passage Comparison Inspector (Lexical & Semantic) */}
            <PassageInspector
              matchingPassages={inspectedPassages}
              activePassageId={activePassageId}
              activeSemanticMatch={activeSemanticMatch}
              onSelectPassage={setActivePassageId}
              onClearSelection={handleClearSelection}
            />

            {/* Ranked Matching Sources */}
            <div className="sources-panel">
              <div className="sources-panel-header">
                <h2 className="section-heading" style={{ fontSize: '0.9rem' }}>
                  Matching sources ({sources.length})
                </h2>
                {sourceFilter !== 'all' && (
                  <button
                    type="button"
                    className="link-btn"
                    style={{ fontSize: '0.78rem' }}
                    onClick={() => setSourceFilter('all')}
                  >
                    Show all
                  </button>
                )}
              </div>

              {sources.length === 0 ? (
                <div style={{ padding: '14px 16px', fontSize: '0.85rem', color: 'var(--text-secondary)' }}>
                  No matching lexical passages of at least {metrics.min_passage_length} words were
                  found across the compared full-text sources.
                </div>
              ) : (
                <div>
                  {sources.map((src) => {
                    const color = getSourceColor(src.color_index);
                    const isActive = sourceFilter === src.doc_id;
                    return (
                      <div
                        key={src.doc_id}
                        className={`source-item ${isActive ? 'active' : ''}`}
                        role="button"
                        tabIndex={0}
                        onClick={() => handleSourceSelect(src.doc_id)}
                        onKeyDown={(e) => {
                          if (e.key === 'Enter' || e.key === ' ') {
                            e.preventDefault();
                            handleSourceSelect(src.doc_id);
                          }
                        }}
                      >
                        <div className="source-item-top">
                          <div style={{ display: 'flex', gap: 8, alignItems: 'flex-start', minWidth: 0 }}>
                            <span
                              className="source-rank-swatch"
                              style={{
                                background: color.bg,
                                borderColor: color.border,
                                color: color.text,
                              }}
                            >
                              {src.rank}
                            </span>
                            <div style={{ minWidth: 0 }}>
                              <div className="source-item-title">{src.title}</div>
                              <div className="source-item-meta">
                                {(src.authors || []).slice(0, 2).join(', ')}
                                {(src.authors || []).length > 2 ? ' et al.' : ''}
                                {src.year ? ` (${src.year})` : ''}
                              </div>
                            </div>
                          </div>

                          <div>
                            <div className="source-item-pct">
                              {src.total_similarity_percent.toFixed(1)}%
                            </div>
                            <div className="source-item-words">
                              {src.total_matched_tokens} words
                            </div>
                          </div>
                        </div>

                        <div className="source-item-footer">
                          <span>
                            {formatSourceTypeLabel(src.source_type)} · {src.exact_passage_count} exact
                            {src.modified_passage_count > 0
                              ? `, ${src.modified_passage_count} modified`
                              : ''}
                          </span>
                          {src.source_url && (
                            <a
                              href={src.source_url}
                              target="_blank"
                              rel="noopener noreferrer"
                              onClick={(e) => e.stopPropagation()}
                            >
                              Source
                            </a>
                          )}
                        </div>
                      </div>
                    );
                  })}
                </div>
              )}
            </div>

            {/* Separate Semantic Sources Panel (distinct from lexical textual similarity) */}
            {semanticSources.length > 0 && (
              <div className="sources-panel" data-testid="semantic-sources-sidebar">
                <div className="sources-panel-header">
                  <h2 className="section-heading" style={{ fontSize: '0.9rem' }}>
                    Semantic review sources ({semanticSources.length})
                  </h2>
                  {semanticSourceFilter !== 'all' && (
                    <button
                      type="button"
                      className="link-btn"
                      style={{ fontSize: '0.78rem' }}
                      onClick={() => setSemanticSourceFilter('all')}
                    >
                      Show all
                    </button>
                  )}
                </div>
                <div>
                  {semanticSources.map((src) => {
                    const color = getSemanticColor(src.color_index);
                    const isActive = semanticSourceFilter === src.doc_id;
                    return (
                      <div
                        key={src.doc_id}
                        className={`source-item ${isActive ? 'active' : ''}`}
                        role="button"
                        tabIndex={0}
                        onClick={() => handleSemanticSourceSelect(src.doc_id)}
                        onKeyDown={(e) => {
                          if (e.key === 'Enter' || e.key === ' ') {
                            e.preventDefault();
                            handleSemanticSourceSelect(src.doc_id);
                          }
                        }}
                      >
                        <div className="source-item-top">
                          <div style={{ display: 'flex', gap: 8, alignItems: 'flex-start', minWidth: 0 }}>
                            <span
                              className="source-rank-swatch"
                              style={{
                                background: color.bg,
                                borderColor: color.border,
                                color: color.text,
                              }}
                            >
                              S{src.rank}
                            </span>
                            <div style={{ minWidth: 0 }}>
                              <div className="source-item-title">{src.title}</div>
                              <div className="source-item-meta">
                                {(src.authors || []).slice(0, 2).join(', ')}
                                {(src.authors || []).length > 2 ? ' et al.' : ''}
                                {src.year ? ` (${src.year})` : ''}
                              </div>
                            </div>
                          </div>

                          <div>
                            <div className="source-item-pct">
                              {Number(src.semantic_share_percent || 0).toFixed(1)}%
                            </div>
                            <div className="source-item-words">
                              cos {Number(src.max_cosine_similarity || 0).toFixed(2)}
                            </div>
                          </div>
                        </div>

                        <div className="source-item-footer">
                          <span>
                            {src.semantic_passage_count}{' '}
                            {src.semantic_passage_count === 1 ? 'passage' : 'passages'} ·{' '}
                            {src.matched_words} words (semantic)
                          </span>
                          {src.source_url && (
                            <a
                              href={src.source_url}
                              target="_blank"
                              rel="noopener noreferrer"
                              onClick={(e) => e.stopPropagation()}
                            >
                              Source
                            </a>
                          )}
                        </div>
                      </div>
                    );
                  })}
                </div>
              </div>
            )}

            {/* Academic Integrity Disclaimer */}
            <div className="report-disclaimer">
              Overall content similarity combines the union of exact, modified, and qualifying
              semantic-only matched regions across retrieved full-text sources without double
              counting overlapping words. Verified textual matches and semantic review candidates
              are distinguished explicitly; shared subject matter alone does not establish
              plagiarism.
            </div>
          </aside>
        </div>
        </>
      )}
    </div>
  );
}
