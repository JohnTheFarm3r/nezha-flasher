export function bytes(n) {
  if (n >= 2 ** 30) return (n / 2 ** 30).toFixed(1) + ' GB';
  if (n >= 2 ** 20) return Math.round(n / 2 ** 20) + ' MB';
  return n >= 1024 ? Math.round(n / 1024) + ' KB' : n + ' B';
}

export function duration(s) {
  if (s < 60) return Math.floor(s) + ' s';
  return s < 3600 ? Math.round(s / 60) + ' min' : `${Math.floor(s / 3600)} h ${Math.floor((s % 3600) / 60)} min`;
}
