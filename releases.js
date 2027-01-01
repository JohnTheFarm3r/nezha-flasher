// Releases on GitHub. Their files are read from copies in nezha-flasher-files, because GitHub does not let web pages
// read release files.

import { BOOT, FIRMWARE, LOGICAL, PRODUCT, firmwareSizeOk } from './partitions.js';
import { normalBuild } from './builds.js';

const API = 'https://api.github.com/repos/JohnTheFarm3r/nezha-flasher/releases?per_page=50';
export const FILES = 'https://raw.githubusercontent.com/JohnTheFarm3r/nezha-flasher-files/';

export const BETA_WARNING = 'This is a beta release for testing. Flash it at your own risk. I take no responsibility if your device is bricked, broken or loses data. You have been warned.';

const hex64 = (s) => /^[0-9a-f]{64}$/.test(s);
const plainName = (s) => typeof s === 'string' && /^[^/\\:*?"<>|]{1,128}$/.test(s) && s !== '.' && s !== '..';
const fileOk = (f) => plainName(f?.name) && hex64(f.sha256) && f.size > 0;

// Throws when a package is not one this page may flash.
export function checkPackage(p, kind) {
  if (p?.type !== kind) throw new Error('Package type does not match its release');
  if (p.device !== PRODUCT) throw new Error('Package is not for this phone');
  checkPieces(p);
  const images = p.images || [];
  for (const im of images) {
    if (!plainName(im.file) || !hex64(im.sha256) || !(im.size > 0)) throw new Error('Package image list is not valid');
    const allowed = kind === 'firmware' ? FIRMWARE.has(im.partition) : BOOT.includes(im.partition) || LOGICAL.includes(im.partition);
    if (!allowed) throw new Error('Package contains a partition this tool does not flash: ' + im.partition);
    if (kind === 'firmware' && !firmwareSizeOk(im.partition, im.variant || '', im.size)) throw new Error('Firmware image has an unexpected size: ' + im.file);
    if (kind !== 'firmware' && im.variant) throw new Error('Package image list is not valid');
  }
  if (kind !== 'rom' && !images.length) throw new Error('Package is empty');
  if (kind === 'firmware') {
    const has = (partition, variant) => images.some((im) => im.partition === partition && (im.variant || '') === variant);
    const complete = [...FIRMWARE.keys()].every((f) => (f === 'modemfirmware' ? has(f, 'cn') && has(f, 'global') : has(f, '')));
    if (!complete || images.length !== FIRMWARE.size + 1) throw new Error('Firmware package is incomplete');
  }
  return {
    valid: true, error: '', version: p.version || '', build: kind === 'rom' ? normalBuild(p.build || '') : p.build || '',
    requiresRom: normalBuild(p.requires_rom || ''), anti: p.anti ?? -1, package: p.package, pieces: p.pieces, images, files: p.files || 0,
  };
}

export function checkPieces(p) {
  if (!fileOk(p?.package)) throw new Error('Package description is not valid');
  if (!p.pieces?.length || !p.pieces.every((f) => fileOk(f) && /^\d{3}\.bin$/.test(f.name))) throw new Error('Package part list is not valid');
  if (p.pieces.reduce((n, f) => n + f.size, 0) !== p.package.size) throw new Error('Package part list is not complete');
}

const kindOf = (tag) => tag.match(/^(rom|kernel|firmware)-/)?.[1] || '';

async function index(path) {
  const r = await fetch(FILES + path + '/index.json', { cache: 'no-cache' });
  if (r.status === 404) return null;
  if (!r.ok) throw new Error(`GitHub answered with ${r.status}`);
  return r.json();
}

function limitMessage(r) {
  if (r.status !== 429 && !(r.status === 403 && r.headers.get('x-ratelimit-remaining') === '0')) return '';
  const reset = Number(r.headers.get('x-ratelimit-reset'));
  return reset ? `GitHub limit reached. Checks work again at ${new Date(reset * 1000).toTimeString().slice(0, 5)}.` : 'GitHub limit reached. Try again later.';
}

// Newest first. maxAge in seconds: a list checked within that time is used again without asking GitHub.
export async function fetchReleases(maxAge = 0) {
  let list, kept = null;
  try {
    kept = JSON.parse(localStorage.getItem('releases'));
  } catch {
    // Asked again below.
  }
  if (maxAge && kept && Date.now() - kept.time < maxAge * 1000) list = kept.list;
  else {
    const r = await fetch(API, { cache: 'no-cache' });
    if (!r.ok) throw new Error(limitMessage(r) || `GitHub answered with HTTP ${r.status}`);
    list = (await r.json()).filter((x) => !x.draft && kindOf(x.tag_name))
      .map((x) => ({ tag: x.tag_name, name: x.name || '', body: x.body || '', publishedAt: x.published_at, prerelease: x.prerelease }));
    globalThis.localStorage?.setItem('releases', JSON.stringify({ time: Date.now(), list }));
  }
  const all = await Promise.all(list.map(async (x) => {
    const kind = kindOf(x.tag), beta = x.prerelease || x.tag.endsWith('-beta');
    if (beta && kind === 'firmware') return null;
    const release = {
      tag: x.tag, path: x.tag, kind, beta, title: x.name || x.tag, label: (x.name || x.tag).replace(/^LOS /, 'LineageOS '), body: x.body,
      publishedAt: x.publishedAt, published: x.publishedAt.slice(0, 10), valid: false, error: '', images: [], anti: -1, build: '', version: '', requiresRom: '',
    };
    try {
      const p = await index(x.tag);
      if (!p) release.error = 'Its files are not ready for the browser yet. New releases take up to an hour.';
      else Object.assign(release, checkPackage(p, kind));
    } catch (e) {
      release.error = e.message;
    }
    return release;
  }));
  return all.filter(Boolean).sort((a, b) => b.publishedAt.localeCompare(a.publishedAt));
}

export async function fetchGapps() {
  const p = await index('gapps');
  if (p?.type !== 'gapps' || !/^[\w.-]+$/.test(p.version)) throw new Error('GApps were not found on GitHub.');
  p.package = { name: p.name, ...p.package };
  checkPieces(p);
  return { tag: 'gapps-' + p.version, path: 'gapps', label: p.name, name: p.name, package: p.package, pieces: p.pieces };
}

export const ofKind = (releases, kind) => releases.filter((r) => r.kind === kind && !r.beta);

// The stable releases, then the betas.
export const installList = (releases, kind) => [...ofKind(releases, kind), ...releases.filter((r) => r.kind === kind && r.beta)];

// The newest beta of a kind, when it is newer than every stable release of it.
export function newBeta(releases, kind) {
  const newest = releases.find((r) => r.kind === kind && r.valid);
  return newest?.beta ? newest : null;
}

export const replacesBootImages = (r) => r.images.some((im) => ['boot', 'init_boot', 'vendor_boot', 'vendor_kernel_boot'].includes(im.partition));
