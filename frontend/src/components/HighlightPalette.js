export const SOURCE_COLORS = [
  { bg: '#E3EFE9', border: '#8AB09F', text: '#243E35', dot: '#3D6B59' },
  { bg: '#E4ECF5', border: '#8AA6C4', text: '#233D5A', dot: '#4A6D94' },
  { bg: '#F5ECDC', border: '#C9AE82', text: '#5C431C', dot: '#9A7842' },
  { bg: '#F4E4E6', border: '#C7969C', text: '#632B32', dot: '#96545D' },
  { bg: '#ECE8F4', border: '#A79CC2', text: '#3E335A', dot: '#6E6191' },
  { bg: '#E1EFF0', border: '#83B0B4', text: '#1E4A4E', dot: '#447A7F' },
  { bg: '#F6EAE2', border: '#CBA187', text: '#613C24', dot: '#996A4C' },
  { bg: '#E9EDF2', border: '#99A7B5', text: '#2E3B49', dot: '#5B6C7D' },
];

export function getSourceColor(colorIndex = 0) {
  const idx = Math.abs(Number(colorIndex) || 0) % SOURCE_COLORS.length;
  return SOURCE_COLORS[idx];
}

export function formatSourceTypeLabel(sourceType) {
  if (sourceType === 'arxiv_open_access') return 'arXiv';
  if (sourceType === 'openalex_open_access' || sourceType === 'online_open_access') return 'Open Access';
  if (sourceType === 'synthetic_demo') return 'Demo fixture';
  return 'Uploaded';
}
