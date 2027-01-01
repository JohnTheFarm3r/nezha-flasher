// The session log: phone state, every command and what was shown. The newest 30 are kept in this browser.

import { crc32 } from './sha256.js';
import { storedZip } from './zip.js';

const KEEP = 30;
const stamp = () => new Date().toLocaleString('sv').replace(' ', '-').replaceAll(':', '');
const name = stamp() + '.txt';
const lines = [];
let timer = 0;

const folder = async () => (await navigator.storage.getDirectory()).getDirectoryHandle('logs', { create: true });

async function flush() {
  timer = 0;
  try {
    const out = await (await (await folder()).getFileHandle(name, { create: true })).createWritable();
    await out.write(lines.join('\n') + '\n');
    await out.close();
  } catch {
    // The log is not worth stopping for.
  }
}

export function diag(text) {
  lines.push(`${new Date().toTimeString().slice(0, 8)}  ${text}`);
  timer ||= setTimeout(flush, 1500);
}

export async function cleanLogs() {
  const dir = await folder(), names = [];
  for await (const n of dir.keys()) names.push(n);
  for (const n of names.sort().slice(0, -KEEP)) await dir.removeEntry(n);
}

// All kept logs as one ZIP.
export async function logsZip() {
  await flush();
  const files = [];
  for await (const entry of (await folder()).values()) {
    if (!entry.name.endsWith('.txt')) continue;
    const data = new Uint8Array(await (await entry.getFile()).arrayBuffer());
    files.push({ name: entry.name, size: data.length, crc: crc32(data), data });
  }
  return { name: `nezha-flasher-logs-${stamp()}.zip`, blob: storedZip(files) };
}
