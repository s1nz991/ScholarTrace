export const SOURCE_COLORS = [
  { bg: '#fee2e2', border: '#ef4444', text: '#991b1b', dot: '#dc2626' },
  { bg: '#dbeafe', border: '#3b82f6', text: '#1e40af', dot: '#2563eb' },
  { bg: '#dcfce7', border: '#22c55e', text: '#166534', dot: '#16a34a' },
  { bg: '#f3e8ff', border: '#a855f7', text: '#6b21a8', dot: '#9333ea' },
  { bg: '#ffedd5', border: '#f97316', text: '#9a3412', dot: '#ea580c' },
  { bg: '#ccfbf1', border: '#14b8a6', text: '#115e59', dot: '#0d9488' },
  { bg: '#fce7f3', border: '#ec4899', text: '#9d174d', dot: '#db2777' },
  { bg: '#e0e7ff', border: '#6366f1', text: '#3730a3', dot: '#4f46e5' },
];

export function getSourceColor(colorIndex = 0) {
  const idx = Math.abs(Number(colorIndex) || 0) % SOURCE_COLORS.length;
  return SOURCE_COLORS[idx];
}

export function formatSourceTypeLabel(sourceType) {
  if (sourceType === 'arxiv_open_access') return 'Published Open-Access (arXiv)';
  if (sourceType === 'synthetic_demo') return 'Synthetic Demo Fixture';
  return 'Uploaded Reference';
}

export function getSourceTypeBadgeClass(sourceType) {
  if (sourceType === 'arxiv_open_access') return 'badge badge-arxiv';
  if (sourceType === 'synthetic_demo') return 'badge badge-synthetic';
  return 'badge badge-uploaded';
}
