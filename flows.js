// What each job does, step by step. Each function reports through the job and throws to stop it.

import { PhoneError } from './usb.js';
import { JobError } from './job.js';
import { MODES, restartPhone } from './phone.js';
import { BOOT, DEVICE_DATA, FIRMWARE, LOGICAL, PRODUCT } from './partitions.js';
import { checkSizes, eraseData, flashImage, localImages, prepareImages, prepareLocal, prepareRom, startUpdate, updateSuper } from './flash.js';
import { Sha256, crc32 } from './sha256.js';
import { installedKernel, pendingFlash } from './settings.js';
import { bytes, duration } from './format.js';

const SIDELOAD_CANCEL = "Tap Cancel on the phone's ADB Sideload screen. The phone restarts after that.";
const NOT_STARTED = 'The phone was not started. Keep it connected and retry from the start.';
const FASTBOOT = ['bootloader', 'fastbootd'];
const FIRST_BOOT = 'The first boot after a clean install takes longer than usual.';

// ctx: { phones, files }. files is storage.js, or a stand-in in the tests.

function requirePhone(ctx) {
  const { phone } = ctx.phones;
  if (!phone) throw new JobError(ctx.phones.problem ? ctx.phones.problem + ' Then start again.' : 'Phone not found. Connect it with a USB cable.');
  return phone;
}

function checkPending(ctx, end) {
  const p = pendingFlash.of(requirePhone(ctx).info.serial);
  if (p) throw new JobError(`The last ${p.what} flash on this phone did not finish. Retry it ${end}.`);
}

// Progress often comes many times a second. The page shows it a few times a second.
function slowly(report) {
  let last = 0;
  return (...args) => {
    const now = Date.now();
    if (now - last < 150) return;
    last = now;
    report(...args);
  };
}

// ---------- files ----------

async function getPackage(job, ctx, p, sDown, sVerify) {
  const total = p.package.size, have = await ctx.files.savedBytes(p);
  if (have === total) {
    job.skip(sDown, 'Already downloaded');
  } else {
    job.begin(sDown);
    const start = Date.now();
    await ctx.files.download(p, job.abort.signal, slowly((done) => {
      const seconds = (Date.now() - start) / 1000, rate = (done - have) / seconds;
      const left = seconds > 3 && rate > 0 ? `, ${duration((total - done) / rate)} left` : '';
      job.progress(sDown, done / total, `${bytes(done)} of ${bytes(total)}${left}`);
    }), (l) => job.log(l));
    job.done(sDown, bytes(total));
  }
  if (sVerify >= 0) job.begin(sVerify);
  await ctx.files.verifyPackage(p, job.abort.signal, (part) => sVerify >= 0 && job.progress(sVerify, part, p.package.name));
  job.log(`${p.package.name}: SHA-256 matches, ${p.package.sha256}`);
  if (sVerify >= 0) job.done(sVerify, 'SHA-256 matches');
  return ctx.files.openPackage(p);
}

async function getGapps(job, ctx, gapps, step) {
  if (gapps.file) {
    job.done(step, gapps.file.name);
    return gapps.file;
  }
  job.begin(step);
  const p = await ctx.fetchGapps();
  const blob = await getPackage(job, ctx, p, step, -1);
  job.done(step, p.name);
  return Object.assign(blob, { name: p.name });
}

async function getRom(job, ctx, opt, s) {
  const blob = opt.release ? await getPackage(job, ctx, opt.release, s.down, s.verify) : opt.file;
  job.begin(s.check);
  const rom = await prepareRom(blob);
  job.log(`Partitions: ${[...rom.boot, ...rom.logical].map((im) => `${im.partition} (${bytes(im.size)})`).join(', ')}`);
  job.done(s.check, `${rom.boot.length + rom.logical.length} partitions`);
  return rom;
}

async function getFirmware(job, ctx, opt, s) {
  const list = [];
  for (const partition of FIRMWARE.keys()) {
    if (opt.modemOnly && partition !== 'modemfirmware') continue;
    list.push(...opt.release.images.filter((im) => im.partition === partition && (im.variant || '') === (partition === 'modemfirmware' ? opt.modem : '')));
  }
  if (list.length !== (opt.modemOnly ? 1 : FIRMWARE.size)) throw new JobError('Firmware package is incomplete');
  return getImages(job, ctx, opt.release, list, s);
}

async function getImages(job, ctx, release, list, s) {
  const blob = await getPackage(job, ctx, release, s.down, s.verify);
  job.begin(s.unpack);
  const images = await prepareImages(blob, list, job.abort.signal, slowly((part, file) => job.progress(s.unpack, part, file)));
  job.done(s.unpack, `${images.length} images checked`);
  return images;
}

// ---------- phone ----------

async function toBootloader(job, ctx) {
  const phone = requirePhone(ctx);
  return phone.info.mode === 'bootloader' ? phone : ctx.phones.restart(job, 'bootloader', { problem: 'The phone did not reach the bootloader.', hint: phone.info.mode === 'sideload' ? SIDELOAD_CANCEL : '' });
}

// Checks done in the bootloader before anything is written. Returns the active slot.
async function bootloaderChecks(job, { io }) {
  if ((await io.getvar('product')) !== PRODUCT) throw new JobError('This phone is not a Xiaomi 17 Ultra. Nothing was flashed.');
  if ((await io.getvar('is-userspace')) === 'yes') throw new JobError('The phone is not in bootloader fastboot. Nothing was flashed.');
  if ((await io.getvar('unlocked')) !== 'yes') throw new JobError('The bootloader is locked. This tool never unlocks or locks it. Nothing was flashed.');
  const slot = await io.getvar('current-slot');
  if (slot !== 'a' && slot !== 'b') throw new JobError('Could not read the active slot. Nothing was flashed.');
  job.log(`Product ${PRODUCT}, bootloader unlocked, active slot ${slot}`);
  return slot;
}

async function toFastbootd(job, ctx, slot) {
  const phone = await ctx.phones.restart(job, 'fastbootd', { problem: 'The phone did not reach fastbootd. It was not started.' });
  if ((await phone.io.getvar('product')) !== PRODUCT || (await phone.io.getvar('current-slot')) !== slot)
    throw new JobError('Phone or slot check failed in fastbootd. The phone was not started. Retry from the start.');
  return phone;
}

// The browser reports a phone that was unplugged during a transfer in its own way.
const lost = (e) => e.kind === 'gone' || e.name === 'NetworkError' || e.name === 'InvalidStateError';
const reason = (e) => (e.kind === 'silent' ? 'The phone stopped answering.' : lost(e) ? 'The phone was disconnected.' : e.message || String(e));

// Flashes single images. One that fails is tried once more, after the phone is back in the same mode.
async function flashList(job, ctx, step, images, slot, after) {
  job.begin(step);
  const { mode } = requirePhone(ctx).info;
  const total = images.reduce((n, im) => n + im.size, 0);
  let before = 0;
  for (const im of images) {
    for (let attempt = 1; ; attempt++) {
      let sent = 0;
      const show = slowly(() => job.progress(step, (before + Math.min(sent, im.size)) / total, im.partition));
      job.progress(step, before / total, im.partition);
      try {
        await flashImage(requirePhone(ctx).io, im, slot, (n) => show((sent += n)), (l) => job.log(l));
        break;
      } catch (e) {
        if (!(e instanceof PhoneError) && !lost(e)) throw e;
        job.log(reason(e));
        if (attempt === 2) throw new JobError(`Flashing ${im.partition} failed. ${after}`);
        job.log('Retrying ' + im.partition);
        if (e.kind === 'refused') continue;
        await ctx.phones.drop();
        await ctx.phones.scan();
        await ctx.phones.waitFor(job, [mode], { seconds: 30, problem: `Flashing ${im.partition} failed. ${after}` });
      }
    }
    before += im.size;
  }
  job.done(step, `${images.length} images`);
}

// The phone is in the bootloader. Leaves it in fastbootd.
async function flashRom(job, ctx, rom, slot, wipe, step) {
  job.begin(step);
  const all = [...rom.boot, ...rom.logical], total = all.reduce((n, im) => n + im.size, 0);
  const log = (l) => job.log(l);
  let sent = 0, name = '';
  const show = slowly(() => job.progress(step, sent / total, name));
  const flash = async (im) => {
    name = im.partition;
    await flashImage(requirePhone(ctx).io, im, slot, (n) => show((sent += n)), log);
  };
  try {
    await startUpdate(requirePhone(ctx).io, slot, log);
    for (const im of rom.boot) await flash(im);
    const { io } = await toFastbootd(job, ctx, slot);
    await updateSuper(io, rom, slot, wipe, log);
    for (const im of rom.logical) await flash(im);
    if (wipe) await eraseData(io, log, (part) => job.progress(step, -1, 'Erasing ' + part));
    const now = await io.getvar('current-slot');
    if (now !== slot) throw new JobError(`The active slot changed during flashing (${slot} to ${now}). The phone was not started. Retry from the start.`);
  } catch (e) {
    if (e instanceof JobError) throw e;
    job.log(reason(e));
    throw new JobError(`Flashing stopped before it finished. ${reason(e)} ${NOT_STARTED}`);
  }
  pendingFlash.clear();
  installedKernel.forget(requirePhone(ctx).info.serial);  // the ROM brings its own boot images and vendor_dlkm
  job.done(step, `${all.length} partitions written to slot ${slot}`);
}

// ---------- recovery ----------

async function toRecovery(job, ctx, step, what) {
  const { mode } = requirePhone(ctx).info;
  if (mode === 'recovery' || mode === 'sideload') return job.skip(step, 'Already in recovery');
  job.begin(step);
  await ctx.phones.restart(job, 'recovery', { seconds: 180, modes: ['recovery', 'sideload'], problem: `Recovery did not answer over USB. Install ${what} from recovery manually.` });
  job.done(step);
}

// Sends one ZIP from ADB sideload. The phone is back in recovery afterwards.
async function sideload(job, ctx, zip, step) {
  let phone = requirePhone(ctx);
  if (phone.info.mode !== 'sideload') phone = await ctx.phones.restart(job, 'sideload', { problem: 'Recovery did not enter ADB sideload.' });
  job.setHint('If the phone asks to install anyway, tap Yes on the phone.');
  job.log('adb sideload ' + zip.name);
  const start = Date.now(), show = slowly((part) => job.progress(step, part, `${Math.floor(part * 100)}%`));
  let served = 0;
  try {
    await phone.io.sideload(zip, (part) => {
      show(part);
      const now = Math.floor(part * 10) * 10;
      if (now > served) job.log(`serving: '${zip.name}' (~${(served = now)}%)`);
    });
    job.log(`Recovery installed ${zip.name} [${((Date.now() - start) / 1000).toFixed(3)}s]`);
  } finally {
    job.setHint('');
    await ctx.phones.drop();
  }
}

const backInRecovery = (job, ctx) => ctx.phones.waitFor(job, ['recovery'], { seconds: 60, problem: 'Recovery did not answer over USB.' });

async function startPhone(job, ctx) {
  await restartPhone(requirePhone(ctx), 'android', (l) => job.log(l));
  await ctx.phones.drop();
}

// Recovery can refuse a ZIP, and the flash before it is finished either way. So a failure is a question and never
// fails the job. False when the phone is left in ADB sideload.
async function sideloadExtra(job, ctx, zip, step) {
  job.begin(step, zip.name);
  for (;;) {
    let problem = '';
    try {
      await sideload(job, ctx, zip, step);
      job.done(step, zip.name);
      await backInRecovery(job, ctx);
      return '';
    } catch (e) {
      if (job.steps[step].state === 'done') throw e;
      problem = reason(e);
    }
    job.log(`${zip.name} was not installed. ${problem}`);
    const pick = await job.ask(`${zip.name} was not installed. ${problem} Everything before it is flashed. Check the ZIP and try again, keep the phone in ADB sideload to install a ZIP yourself, or start Android without it.`,
      ['Try again', 'Stay in sideload', 'Start Android']);
    if (!ctx.phones.phone) await ctx.phones.waitFor(job, ['recovery', 'sideload'], { seconds: 30, problem: 'Recovery did not answer over USB.' });
    const { mode } = requirePhone(ctx).info;
    if (pick === 0) {
      job.progress(step, -1, zip.name);
      continue;
    }
    job.failStep(step, 'Not installed');
    if (pick === 1) {
      if (mode === 'recovery') await ctx.phones.restart(job, 'sideload', { problem: 'Recovery did not enter ADB sideload.' });
      return { stay: true, note: `${zip.name} was not installed. The phone waits in ADB sideload for a ZIP from you. Start Android from Restart modes afterwards.` };
    }
    return { note: `${zip.name} was not installed.${mode === 'sideload' ? ' ' + SIDELOAD_CANCEL : ''}` };
  }
}

// The end of an install: GApps and the additional ZIP from recovery when they are part of it, then Android.
async function finishInstall(job, ctx, { gapps, extra }, s, note) {
  let result = '';
  if (gapps || extra) await toRecovery(job, ctx, s.recovery, gapps ? 'GApps' : extra.name);
  if (gapps) {
    job.begin(s.gapps);
    try {
      await sideload(job, ctx, gapps, s.gapps);
    } catch (e) {
      throw e instanceof JobError ? e : new JobError(`GApps installation failed. ${reason(e)} The phone stays in recovery.`);
    }
    job.done(s.gapps, gapps.name);
    await backInRecovery(job, ctx);
  }
  if (extra) result = await sideloadExtra(job, ctx, extra, s.extra);
  if (result.stay) {
    job.skip(s.end, 'Not started');
    return result.note;
  }
  job.begin(s.end);
  await startPhone(job, ctx);
  job.done(s.end);
  return result ? result.note + (note && !result.note.includes(SIDELOAD_CANCEL) ? ' ' + note : '') : note;
}

function endSteps(job, opt, s) {
  if (opt.gapps || opt.extra) s.recovery = job.step('Restart to recovery');
  if (opt.gapps) s.gapps = job.step('Install GApps');
  if (opt.extra) s.extra = job.step('Install additional ZIP');
  s.end = job.step('Start Android');
}

async function begin(job, ctx, what, step, list) {
  job.lock();
  job.begin(step);
  const phone = await toBootloader(job, ctx);
  const slot = await bootloaderChecks(job, phone);
  await checkSizes(phone.io, list);
  job.done(step, 'Slot ' + slot);
  // Recorded before the first write, so an interrupted flash is never mistaken for a finished one.
  pendingFlash.set(phone.info.serial, what);
  return slot;
}

// ---------- jobs ----------
// gapps: null, {} for the latest MindTheGapps, or { file }. extra: null or a file.

export async function romInstall(job, ctx, opt) {
  const s = {};
  if (opt.release) {
    s.down = job.step('Download');
    s.verify = job.step('Verify download');
  }
  s.check = job.step('Check package');
  if (opt.gapps) s.get = job.step('Get GApps');
  s.boot = job.step('Restart to bootloader');
  s.flash = job.step(opt.wipe ? 'Erase data and flash ROM' : 'Flash ROM');
  endSteps(job, opt, s);

  requirePhone(ctx);
  const rom = await getRom(job, ctx, opt, s);
  const gapps = opt.gapps && (await getGapps(job, ctx, opt.gapps, s.get));
  const slot = await begin(job, ctx, 'ROM', s.boot, [...rom.boot, ...rom.logical]);
  await flashRom(job, ctx, rom, slot, opt.wipe, s.flash);
  return finishInstall(job, ctx, { gapps, extra: opt.extra }, s, opt.wipe ? FIRST_BOOT : 'The first boot after an update can take a little longer than usual.');
}

// A kernel release, or images from a folder.
export async function imageFlash(job, ctx, opt) {
  const s = {}, { release } = opt;
  if (release) {
    s.down = job.step('Download');
    s.verify = job.step('Verify download');
  }
  s.unpack = job.step('Check images');
  s.boot = job.step('Restart to bootloader');
  s.flashBoot = job.step('Flash boot images');
  s.fastbootd = job.step('Restart to fastbootd');
  s.flashLogical = job.step('Flash system partitions');
  if (opt.gapps) s.get = job.step('Get GApps');
  endSteps(job, opt, s);

  const { romBuild, serial } = requirePhone(ctx).info;  // read in Android, before the restart to the bootloader
  let images;
  if (release) {
    const need = release.requiresRom;
    if (need && !romBuild) throw new JobError(`This kernel needs the ROM build ${need}. Start Android first, so the installed ROM can be checked.`);
    if (need && romBuild !== need) throw new JobError(`This kernel needs the ROM build ${need}. Install that ROM first.`);
    images = await getImages(job, ctx, release, release.images, s);
  } else {
    job.begin(s.unpack);
    images = prepareLocal(localImages(opt.files));
    if (!images.length) throw new JobError('No flashable images found in the folder.');
    job.done(s.unpack, `${images.length} images`);
  }
  const inOrder = (names) => names.flatMap((n) => images.filter((im) => im.partition === n));
  const boot = inOrder(BOOT), logical = inOrder(LOGICAL);
  const gapps = opt.gapps && (await getGapps(job, ctx, opt.gapps, s.get));

  const slot = await begin(job, ctx, release ? 'Kernel' : 'Images', s.boot, images);
  if (boot.length) await flashList(job, ctx, s.flashBoot, boot, slot, NOT_STARTED);
  else job.skip(s.flashBoot, 'None in this package');
  if (logical.length) {
    job.begin(s.fastbootd);
    await toFastbootd(job, ctx, slot);
    job.done(s.fastbootd);
    await flashList(job, ctx, s.flashLogical, logical, slot, NOT_STARTED);
  } else {
    job.skip(s.fastbootd, 'Not needed');
    job.skip(s.flashLogical, 'None in this package');
  }
  pendingFlash.clear();
  if (release) installedKernel.set(serial, { tag: release.tag, uname: release.build, romBuild });
  else installedKernel.forget(serial);
  return finishInstall(job, ctx, { gapps, extra: opt.extra }, s, '');
}

const FIRMWARE_FAILED = 'Do not restart the phone. Keep it connected and retry from the start.';

// opt: { release, modem: 'cn' or 'global', modemOnly }
export async function firmwareFlash(job, ctx, opt) {
  const s = {
    down: job.step('Download'), verify: job.step('Verify download'), unpack: job.step('Check images'), boot: job.step('Restart to bootloader'),
    flash: job.step(opt.modemOnly ? 'Flash modem' : 'Flash firmware'),
  };
  requirePhone(ctx);
  const images = await getFirmware(job, ctx, opt, s);
  await begin(job, ctx, opt.modemOnly ? 'Modem' : 'Firmware', s.boot, images);
  await flashList(job, ctx, s.flash, images, 'ab', FIRMWARE_FAILED);
  pendingFlash.clear();
  return 'The phone stays in the bootloader. Install the ROM or restart it from Restart modes.';
}

// Coming from HyperOS: firmware with the chosen modem, then the ROM with erased data, without a restart in between.
export async function firstInstall(job, ctx, { firmware, ...opt }) {
  const f = { down: job.step('Download firmware'), verify: job.step('Verify firmware'), unpack: job.step('Check firmware') };
  const s = { down: job.step('Download ROM'), verify: job.step('Verify ROM'), check: job.step('Check ROM') };
  if (opt.gapps) s.get = job.step('Get GApps');
  s.boot = job.step('Restart to bootloader');
  s.firmware = job.step('Flash firmware');
  s.flash = job.step('Erase data and flash ROM');
  endSteps(job, opt, s);

  requirePhone(ctx);
  const images = await getFirmware(job, ctx, firmware, f);
  const rom = await getRom(job, ctx, opt, s);
  const gapps = opt.gapps && (await getGapps(job, ctx, opt.gapps, s.get));
  const slot = await begin(job, ctx, 'First install', s.boot, [...images, ...rom.boot, ...rom.logical]);
  await flashList(job, ctx, s.firmware, images, 'ab', FIRMWARE_FAILED);
  await flashRom(job, ctx, rom, slot, true, s.flash);
  return finishInstall(job, ctx, { gapps, extra: opt.extra }, s, FIRST_BOOT);
}

export async function gappsOnly(job, ctx, opt) {
  const s = { get: job.step('Get GApps') };
  endSteps(job, { gapps: true }, s);
  checkPending(ctx, 'first');
  const gapps = await getGapps(job, ctx, opt.gapps, s.get);
  job.lock();
  return finishInstall(job, ctx, { gapps }, s, '');
}

export async function restart(job, ctx, target) {
  const s = job.step('Restart to ' + MODES[target]);
  const { mode } = requirePhone(ctx).info;
  if (target === 'android') checkPending(ctx, 'before starting Android');
  job.begin(s);
  if (target === 'sideload' && mode === 'sideload') {
    job.done(s, 'Already in Sideload');
    return '';
  }
  if (target === 'android') {
    // Android is not waited for.
    await startPhone(job, ctx);
    return mode === 'sideload' ? SIDELOAD_CANCEL : '';
  }
  if (target === 'sideload' && FASTBOOT.includes(mode)) throw new JobError('Restart to recovery first.');
  await ctx.phones.restart(job, target, { hint: mode === 'sideload' ? SIDELOAD_CANCEL : '' });
  return '';
}

// opt: { root, deviceData, firmware, bootImages, system }. Copies partitions, nothing on the phone is changed.
export async function backup(job, ctx, opt) {
  const sAccess = job.step(opt.root ? 'Get root access' : 'Restart to recovery');
  const sList = job.step('Find partitions'), sCopy = job.step('Copy partitions'), sCheck = job.step('Verify copies');
  const sBack = opt.root ? -1 : job.step('Start Android');
  const shell = (command, ms) => requirePhone(ctx).io.shell(opt.root ? `su -c '${command}'` : command, ms);

  const { mode } = requirePhone(ctx).info;
  job.begin(sAccess);
  if (opt.root) {
    if (mode !== 'android') throw new JobError('Start Android on the phone first.');
    job.setHint('Allow root access for Shell on the phone.');
    if (!(await shell('id', 90000)).includes('uid=0')) throw new JobError('Root access was not granted. Use the Lineage recovery method instead.');
    job.setHint('');
  } else {
    if (mode !== 'recovery') await ctx.phones.restart(job, 'recovery', { seconds: 180, problem: 'Recovery did not answer over USB.', hint: mode === 'sideload' ? SIDELOAD_CANCEL : '' });
    const id = await shell('id').catch((e) => {
      if (e.kind === 'refused') return '';
      throw e;
    });
    if (!id.includes('uid=0')) throw new JobError('Recovery does not give root access over USB.');
  }
  job.done(sAccess);

  job.begin(sList);
  const slot = await shell('getprop ro.boot.slot_suffix');
  const paths = new Map();
  const add = (list, folder, suffix) => list.forEach((n) => paths.set(n + suffix, `/dev/block/${folder}/${n}${suffix}`));
  if (opt.deviceData) add(DEVICE_DATA, 'by-name', '');
  if (opt.firmware) add([...FIRMWARE.keys()], 'by-name', slot);
  if (opt.bootImages) add(BOOT, 'by-name', slot);
  if (opt.system) add(LOGICAL, 'mapper', slot);
  const parts = [];
  for (const [name, path] of paths) {
    job.check();
    const size = Number(await shell(`blockdev --getsize64 ${path} 2>/dev/null`));
    if (size > 0) parts.push({ name, path, size });
    else job.log('Not present on this phone: ' + name);
  }
  if (!parts.length) throw new JobError('No partitions found to back up.');
  const total = parts.reduce((n, p) => n + p.size, 0);
  job.done(sList, `${parts.length} partitions, ${bytes(total)}`);

  job.begin(sCopy);
  const store = await ctx.files.newBackup();
  let before = 0;
  for (const p of parts) {
    job.check();
    job.log('Copying ' + p.name);
    const out = await store.writer(p.name + '.img');
    const hash = new Sha256(), show = slowly((n) => job.progress(sCopy, (before + n) / total, `${p.name}, ${bytes(before + n)} of ${bytes(total)}`));
    p.crc = 0;
    const command = `dd if=${p.path} bs=4194304 2>/dev/null`;
    await requirePhone(ctx).io.exec(opt.root ? `su -c '${command}'` : command, async (data) => {
      job.check();
      hash.update(data);
      p.crc = crc32(data, p.crc);
      await out.write(data);
      show(hash.length);
    });
    await out.close();
    if (hash.length !== p.size) throw new JobError(`Copy of ${p.name} is incomplete.`);
    p.sha256 = hash.hex();
    before += p.size;
  }
  job.done(sCopy, bytes(total));

  job.begin(sCheck);
  for (const [i, p] of parts.entries()) {
    job.check();
    job.progress(sCheck, i / parts.length, p.name);
    if ((await shell('sha256sum ' + p.path, 10 * 60000)).slice(0, 64) !== p.sha256) throw new JobError(`The copy of ${p.name} does not match the phone.`);
  }
  const sums = new TextEncoder().encode(parts.map((p) => `${p.sha256}  ${p.name}.img\n`).join(''));
  await store.write('SHA256SUMS.txt', sums);
  const files = parts.map((p) => ({ name: p.name + '.img', size: p.size, crc: p.crc })).concat({ name: 'SHA256SUMS.txt', size: sums.length, crc: crc32(sums) });
  await store.write('backup.json', JSON.stringify({ name: opt.name, files }));
  job.done(sCheck, 'All copies match the phone');
  if (sBack >= 0) {
    job.begin(sBack);
    await startPhone(job, ctx);
    job.done(sBack);
  }
  return 'Save the backup as a file below.';
}

// Runs one of the jobs above with the phone kept the same until the end.
export async function runJob(job, ctx, flow, opt) {
  ctx.phones.lock(ctx.phones.info.serial);
  try {
    job.finish('', await flow(job, ctx, opt));
  } catch (e) {
    const cancelled = job.cancelled;
    job.diag(`${e.kind || e.name}: ${e.message}`);
    job.finish(cancelled ? 'Cancelled' : reason(e));
    // A connection that failed in the middle of something is opened anew.
    await ctx.phones.drop();
    await ctx.phones.scan().catch(() => {});
  } finally {
    ctx.phones.lock('');
  }
}

