// Files in the browser's private storage for this page: downloads, imported ZIPs and backups.

import { FILES } from './releases.js';
import { sha256 } from './sha256.js';
import { readZip } from './zip.js';

const AT_ONCE = 3;

async function folder(...names) {
  let dir = await navigator.storage.getDirectory();
  for (const name of names) dir = await dir.getDirectoryHandle(name, { create: true });
  return dir;
}

async function fileOf(dir, piece) {
  try {
    const file = await (await dir.getFileHandle(piece.name)).getFile();
    return file.size === piece.size ? file : null;
  } catch {
    return null;
  }
}

async function write(dir, name, data) {
  const out = await (await dir.getFileHandle(name, { create: true })).createWritable();
  await out.write(data);
  await out.close();
}

// ---------- downloads ----------

// How much of a package is saved. Pieces are only saved after their check, and only as a whole.
export async function savedBytes(p) {
  const downloads = await folder('downloads');
  const dir = await downloads.getDirectoryHandle(p.tag).catch(() => null);
  if (!dir) return 0;
  const files = await Promise.all(p.pieces.map((piece) => fileOf(dir, piece)));
  return files.reduce((n, f) => n + (f?.size || 0), 0);
}

// The whole package as one file that is read from storage where it is needed.
export async function openPackage(p) {
  const dir = await folder('downloads', p.tag);
  const files = await Promise.all(p.pieces.map((piece) => fileOf(dir, piece)));
  if (files.includes(null)) throw new Error('The download is not complete. Start again to finish it.');
  return new Blob(files);
}

// Reads every piece again. A damaged one is deleted, so the next start downloads it again.
export async function verifyPackage(p, signal, onProgress) {
  const dir = await folder('downloads', p.tag);
  let done = 0;
  for (const piece of p.pieces) {
    signal.throwIfAborted();
    const file = await fileOf(dir, piece);
    if (!file || (await sha256(await file.arrayBuffer())) !== piece.sha256) {
      await dir.removeEntry(piece.name).catch(() => {});
      throw new Error('A part of the download is damaged and was deleted. Start again to download it.');
    }
    onProgress((done += piece.size) / p.package.size);
  }
}

async function fetchPiece(url, piece, signal, onBytes) {
  const r = await fetch(url, { signal });
  if (!r.ok) throw new Error(`GitHub answered with ${r.status}.`);
  const data = new Uint8Array(piece.size);
  let got = 0;
  try {
    for (const reader = r.body.getReader(); ;) {
      const { done, value } = await reader.read();
      if (done) break;
      if (got + value.length > piece.size) throw new Error('A file from GitHub has the wrong size.');
      data.set(value, got);
      got += value.length;
      onBytes(value.length);
    }
    if (got !== piece.size) throw new Error('The connection ended early.');
    if ((await sha256(data)) !== piece.sha256) throw new Error('A file from GitHub is damaged.');
    return data;
  } catch (e) {
    onBytes(-got);
    throw e;
  }
}

const full = (size) => new Error(`There is not enough disk space. ${(size / 1e9).toFixed(1)} GB are needed.`);

// Continues where an earlier download stopped.
export async function download(p, signal, onProgress, log) {
  await navigator.storage.persist?.();
  const dir = await folder('downloads', p.tag);
  const missing = [], count = p.pieces.length;
  let done = 0, ready = 0;
  for (const piece of p.pieces) {
    if (await fileOf(dir, piece)) done += piece.size;
    else missing.push(piece);
  }
  ready = count - missing.length;
  log(`Downloading ${p.package.name}${ready ? `, ${ready} of ${count} parts are here already` : `, ${count} parts`}`);
  onProgress(done);

  const stop = new AbortController();
  const both = AbortSignal.any([signal, stop.signal]);
  const worker = async () => {
    for (let piece; (piece = missing.shift());) {
      for (let attempt = 1; ; attempt++) {
        try {
          await write(dir, piece.name, await fetchPiece(FILES + p.path + '/' + piece.name, piece, both, (n) => onProgress((done += n))));
          log(`${piece.name} downloaded, SHA-256 matches (${++ready} of ${count})`);
          break;
        } catch (e) {
          if (both.aborted || e.name === 'QuotaExceededError' || attempt === 6) throw e;
          log(`${piece.name}: ${e.message} Trying again.`);
          await new Promise((next) => setTimeout(next, attempt * 2000));
        }
      }
    }
  };
  try {
    await Promise.all(Array.from({ length: AT_ONCE }, worker));
  } catch (e) {
    stop.abort();
    // Asking the browser for its free space first does not help: Brave always answers with 2 GB.
    throw e.name === 'QuotaExceededError' ? full(p.package.size) : e;
  }
}

async function sizeOf(dir) {
  let size = 0;
  for await (const entry of dir.values()) size += entry.kind === 'file' ? (await entry.getFile()).size : await sizeOf(entry);
  return size;
}

export const downloadsSize = async () => sizeOf(await folder('downloads'));

export async function clearDownloads() {
  const dir = await folder('downloads');
  for await (const name of dir.keys()) await dir.removeEntry(name, { recursive: true });
}

// The first browser version kept its downloads and the additional ZIP elsewhere.
export async function moveOldFiles() {
  const root = await navigator.storage.getDirectory();
  await root.removeEntry('extra-zip', { recursive: true }).catch(() => {});
  const old = await root.getDirectoryHandle('roms').catch(() => null);
  if (!old) return;
  const downloads = await folder('downloads');
  for await (const [tag, dir] of old.entries()) {
    const to = await downloads.getDirectoryHandle(tag, { create: true });
    for await (const [name, file] of dir.entries()) if (file.move) await file.move(to, name);
  }
  await root.removeEntry('roms', { recursive: true });
}

// ---------- imported ZIPs ----------

// slot is "gapps" or "extra". Only one ZIP is kept in each.
export async function importedZip(slot) {
  for await (const entry of (await folder('imported', slot)).values()) if (!entry.name.endsWith('.crswap')) return entry.getFile();
  return null;
}

export async function importZip(slot, file) {
  const installer = 'META-INF/com/google/android/update-binary';
  let zip;
  try {
    zip = await readZip(file);
  } catch {
    throw new Error('This file is not a ZIP.');
  }
  if (!zip.has(installer) && !zip.has('payload.bin')) throw new Error(`Recovery cannot install this ZIP. It has no ${installer}.`);
  const dir = await folder('imported', slot);
  try {
    await write(dir, file.name, file);
  } catch (e) {
    throw e.name === 'QuotaExceededError' ? full(file.size) : new Error('The ZIP could not be copied.');
  }
  for await (const name of dir.keys()) if (name !== file.name) await dir.removeEntry(name);
}

export async function removeZip(slot) {
  const dir = await folder('imported', slot);
  for await (const name of dir.keys()) await dir.removeEntry(name);
}

// ---------- backups ----------

// Only the newest backup is kept here. The user saves it as a file.
export async function newBackup() {
  const root = await navigator.storage.getDirectory();
  await root.removeEntry('backup', { recursive: true }).catch(() => {});
  await navigator.storage.persist?.();
  const dir = await folder('backup');
  return {
    writer: async (name) => (await dir.getFileHandle(name, { create: true })).createWritable(),
    read: async (name) => (await dir.getFileHandle(name)).getFile(),
    write: (name, text) => write(dir, name, text),
  };
}

// The finished backup, or null.
export async function savedBackup() {
  const dir = await folder('backup');
  try {
    const list = JSON.parse(await (await (await dir.getFileHandle('backup.json')).getFile()).text());
    const files = await Promise.all(list.files.map(async (f) => ({ ...f, data: await (await dir.getFileHandle(f.name)).getFile() })));
    return { name: list.name, files, size: files.reduce((n, f) => n + f.size, 0) };
  } catch {
    return null;
  }
}

export const deleteBackup = async () => (await navigator.storage.getDirectory()).removeEntry('backup', { recursive: true }).catch(() => {});
