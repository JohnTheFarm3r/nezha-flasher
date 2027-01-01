// ROM builds: YYYYMMDD, or YYYYMMDD-V2, -V3 and so on for later builds of the same date.

function datedBuild(text) {
  const date = text.slice(0, 8);
  if (!/^\d{8}$/.test(date)) return '';
  const later = text.slice(8).split('-').find((w) => /^[Vv]\d{1,3}$/.test(w) && Number(w.slice(1)) > 1);
  return later ? `${date}-V${Number(later.slice(1))}` : date;
}

// "24.0-20261228-UNOFFICIAL-V2-nezha" gives "20261228-V2".
export function romBuildOf(version) {
  const dash = version.indexOf('-');
  return dash < 0 ? '' : datedBuild(version.slice(dash + 1));
}

export const normalBuild = (build) => datedBuild(build) || build;

export function newerBuild(a, b) {
  const later = (s) => Number(s.match(/-V(\d+)$/)?.[1] || 1);
  const da = a.slice(0, 8), db = b.slice(0, 8);
  return da !== db ? da > db : later(a) > later(b);
}

// "LineageOS 24.0 · 2026-12-28 V2", or "HyperOS OS4.0...".
export function romName(info) {
  if (info.os === 'hyperos') return ('HyperOS ' + info.hyperosVersion).trim();
  if (info.os !== 'lineage') return '';
  const version = info.romVersion.split('-')[0], b = romBuildOf(info.romVersion);
  if (!version) return 'LineageOS';
  return `LineageOS ${version}` + (b ? ` · ${b.slice(0, 4)}-${b.slice(4, 6)}-${b.slice(6, 8)}${b.length > 9 ? ' ' + b.slice(9) : ''}` : '');
}

export function deviceType(region) {
  const r = region.toUpperCase();
  return r === 'CN' ? 'Chinese (CN)' : r === 'GL' || r === 'GLOBAL' ? `Global (${region})` : region;
}
