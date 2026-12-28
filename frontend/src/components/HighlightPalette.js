export const SOURCE_COLORS = [
  { bg: '#E3EFE9', border: '#8AB09F', text: '#243E35', dot: '#3D6B59' },
  { bg: '#F5ECDC', border: '#C9AE82', text: '#5C431C', dot: '#9A7842' },
  { bg: '#F4E4E6', border: '#C7969C', text: '#632B32', dot: '#96545D' },
  { bg: '#E1EFF0', border: '#83B0B4', text: '#1E4A4E', dot: '#447A7F' },
  { bg: '#F6EAE2', border: '#CBA187', text: '#613C24', dot: '#996A4C' },
  { bg: '#E9EDF2', border: '#99A7B5', text: '#2E3B49', dot: '#5B6C7D' },
  { bg: '#E4ECF5', border: '#8AA6C4', text: '#233D5A', dot: '#4A6D94' },
  { bg: '#ECE8F4', border: '#A79CC2', text: '#3E335A', dot: '#6E6191' },
];

// Distinct cool indigo/violet/blue-slate palette reserved strictly for semantic highlights
export const SEMANTIC_COLORS = [
  { bg: '#EAE8F7', border: '#8E84C8', text: '#342B66', dot: '#5B4FA3' },
  { bg: '#E5EEF9', border: '#7FA3CF', text: '#1E3F66', dot: '#3B6EA8' },
  { bg: '#EDE7F3', border: '#A58BBE', text: '#472B61', dot: '#765199' },
  { bg: '#E3F0F6', border: '#7BAEC4', text: '#1D495C', dot: '#3A7C99' },
  { bg: '#EEEAF5', border: '#9E93C4', text: '#3A315E', dot: '#665A99' },
  { bg: '#E7ECF8', border: '#899BC9', text: '#263866', dot: '#4963A6' },
];

export function getSourceColor(colorIndex = 0) {
  const idx = Math.abs(Number(colorIndex) || 0) % SOURCE_COLORS.length;
  return SOURCE_COLORS[idx];
}

export function getSemanticColor(colorIndex = 0) {
  const idx = Math.abs(Number(colorIndex) || 0) % SEMANTIC_COLORS.length;
  return SEMANTIC_COLORS[idx];
}

export function formatSourceTypeLabel(sourceType) {
  if (sourceType === 'arxiv_open_access') return 'arXiv';
  if (sourceType === 'openalex_open_access' || sourceType === 'online_open_access') return 'Open Access';
  if (sourceType === 'synthetic_demo') return 'Demo fixture';
  return 'Uploaded';
}
