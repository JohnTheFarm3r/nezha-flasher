// Writes images to the phone with fastboot, like fastboot update and fastboot flash do.

import { PhoneError } from './usb.js';
import { BOOT, LOGICAL, PRODUCT } from './partitions.js';
import { ByteReader, readZip } from './zip.js';
import { splitImage } from './sparse.js';
import { Sha256 } from './sha256.js';

const PIECE = 128 * 1024 * 1024;
const WRITE_TIME = 180000;
const ERASE_TIME = 30 * 60000;

// Returns the images to flash in the bootloader and in fastbootd.
export function readPlan(text) {
  const boot = [], logical = [];
  let fastbootd = false, updateSuper = false;
  for (const raw of text.split('\n')) {
    const line = raw.trim();
    if (!line || line.startsWith('#')) continue;
    const w = line.split(/\s+/), part = w.at(-1);
    const flash = w[0] === 'flash' && w.length >= 2 && w.slice(1, -1).every((f) => f === '--apply-vbmeta');
    if (flash && !fastbootd && BOOT.includes(part)) boot.push(part);
    else if (flash && updateSuper && LOGICAL.includes(part)) logical.push(part);
    else if (line === 'reboot fastboot' && !fastbootd) fastbootd = true;
    else if (line === 'update-super' && fastbootd) updateSuper = true;
    else if (!/^version 1$|^if-wipe erase (userdata|metadata)$/.test(w.join(' '))) throw new Error('The package asks for a step this tool does not allow: ' + line);
  }
  if (!boot.length || !logical.length) throw new Error('The package is not complete.');
  return { boot, logical };
}

// Opens a ROM package and checks it. Nothing is written to a phone.
export async function prepareRom(blob) {
  const zip = await readZip(blob);
  const info = await zip.text('android-info.txt');
  if (!info.split('\n').some((l) => l.trim() === 'require board=' + PRODUCT)) throw new Error('This package is not for the Xiaomi 17 Ultra.');
  const plan = readPlan(await zip.text('fastboot-info.txt'));
  const missing = [...plan.boot, ...plan.logical, 'super_empty'].find((name) => !zip.has(name + '.img'));
  if (missing) throw new Error(`The package has no ${missing}.img.`);
  const open = (names) => names.map((n) => ({ partition: n, file: n + '.img', size: zip.size(n + '.img'), stream: () => zip.stream(n + '.img') }));
  const superEmpty = new Uint8Array(await new Response(await zip.stream('super_empty.img')).arrayBuffer());
  return { boot: open(plan.boot), logical: open(plan.logical), superEmpty };
}

// Images of a kernel or firmware package, each compared with the package list.
export async function prepareImages(blob, list, signal, onProgress) {
  const zip = await readZip(blob);
  const total = list.reduce((n, im) => n + im.size, 0);
  const out = [];
  let done = 0;
  for (const im of list) {
    const wrong = new Error(`${im.file} does not match the package list.`);
    if (!zip.has(im.file) || zip.size(im.file) !== im.size) throw wrong;
    const hash = new Sha256();
    for (const reader = (await zip.stream(im.file)).getReader(); ;) {
      const r = await reader.read();
      if (r.done) break;
      signal.throwIfAborted();
      hash.update(r.value);
      onProgress((done += r.value.length) / total, im.file);
    }
    if (hash.length !== im.size || hash.hex() !== im.sha256) throw wrong;
    out.push({ partition: im.partition, file: im.file, size: im.size, stream: () => zip.stream(im.file) });
  }
  return out;
}

// The .img files of a folder that this page would flash, in flash order.
export function localImages(files) {
  const find = (name) => files.find((f) => f.name === name + '.img');
  return [...BOOT, ...LOGICAL].filter(find).map((partition) => ({ partition, data: find(partition) }));
}

export const prepareLocal = (images) => images.map((im) => ({ partition: im.partition, file: im.data.name, size: im.data.size, stream: async () => im.data.stream() }));

async function mostAtOnce(io) {
  const most = Number(await io.getvar('max-download-size'));
  if (!(most >= 1024 * 1024)) throw new PhoneError('protocol', 'The phone did not say how much it can receive at once.');
  return most - (most % 4096);
}

// Before the first write: every image outside super has to fit into one transfer.
export async function checkSizes(io, images) {
  const most = await mostAtOnce(io);
  const large = images.find((im) => !LOGICAL.includes(im.partition) && im.size > most);
  if (large) throw new PhoneError('refused', `${large.file} is too large for the phone. Nothing was flashed.`);
}

// Runs one command and writes its result and time to the log, the way fastboot prints it.
async function logged(log, text, run) {
  const start = Date.now(), line = (result) => `${text.padEnd(46)} ${result} [${((Date.now() - start) / 1000).toFixed(3).padStart(7)}s]`;
  try {
    const result = await run();
    log(line('OKAY'));
    return result;
  } catch (e) {
    log(line('FAILED') + (e.kind === 'refused' ? ` (remote: '${e.message}')` : ''));
    throw e;
  }
}
const kb = (data) => `(${Math.floor(data.length / 1024)} KB)`;
const showInfo = (io, log) => (io.onInfo = (text) => text && log('(bootloader) ' + text));

// slot is "a", "b", or "ab" for firmware, which goes to both slots at once.
export async function flashImage(io, im, slot, onSent, log) {
  const logical = LOGICAL.includes(im.partition);
  const slotted = slot === 'ab' || (await io.getvar('has-slot:' + im.partition)) === 'yes';
  const target = slotted ? `${im.partition}_${slot}` : im.partition;
  log(`fastboot flash ${target} ${im.file}`);
  showInfo(io, log);
  if (!logical) {
    // Sent as it is, also when it is a sparse image. checkSizes made sure that it fits.
    const data = await new ByteReader(await im.stream()).take(im.size);
    await logged(log, `Sending '${target}' ${kb(data)}`, () => io.download(data, onSent));
    await logged(log, `Writing '${target}'`, () => io.command('flash:' + target, WRITE_TIME));
    return;
  }
  const split = await splitImage(await im.stream(), im.size, Math.min(await mostAtOnce(io), PIECE));
  await logged(log, `Resizing '${target}'`, () => io.command(`resize-logical-partition:${target}:${split.size}`, WRITE_TIME));
  let part = 0;
  for await (const piece of split.pieces) {
    part++;
    await logged(log, `Sending '${target}' part ${part} ${kb(piece)}`, () => io.download(piece, onSent));
    await logged(log, `Writing '${target}' part ${part}`, () => io.command('flash:' + target, WRITE_TIME));
  }
}

export async function startUpdate(io, slot, log) {
  const snapshot = await io.getvar('snapshot-update-status');
  if (snapshot && snapshot !== 'none') {
    log('fastboot snapshot-update cancel');
    await logged(log, 'Cancelling the unfinished system update', () => io.command('snapshot-update:cancel', WRITE_TIME));
  }
  log(`fastboot set_active ${slot}`);
  await logged(log, `Setting current slot to '${slot}'`, () => io.command('set_active:' + slot));
}

// Lays out the system partitions anew. With wipe, nothing of the old layout stays.
export async function updateSuper(io, rom, slot, wipe, log) {
  showInfo(io, log);
  const name = (await io.getvar('super-partition-name')) || 'super';
  log(`fastboot update-super ${name}${wipe ? ' wipe' : ''}`);
  await logged(log, `Sending '${name}' ${kb(rom.superEmpty)}`, () => io.download(rom.superEmpty, () => {}));
  await logged(log, 'Updating super partition', () => io.command(`update-super:${name}${wipe ? ':wipe' : ''}`, WRITE_TIME));
  for (const { partition } of rom.logical) await logged(log, `Resizing '${partition}_${slot}'`, () => io.command(`resize-logical-partition:${partition}_${slot}:0`, WRITE_TIME));
}

// Android formats both again when it starts.
export async function eraseData(io, log, onPart) {
  for (const name of ['userdata', 'metadata']) {
    log('fastboot erase ' + name);
    onPart(name);
    await logged(log, `Erasing '${name}'`, () => io.command('erase:' + name, ERASE_TIME));
  }
}
