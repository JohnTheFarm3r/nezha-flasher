import test, { beforeEach } from 'node:test';
import assert from 'node:assert/strict';
import { B, block, rom, sha, system, zip } from './images.js';

const store = new Map();
globalThis.localStorage = { getItem: (k) => store.get(k) ?? null, setItem: (k, v) => store.set(k, String(v)), removeItem: (k) => store.delete(k) };
beforeEach(() => store.clear());

const flows = await import('../flows.js');
const { flashImage, prepareImages } = await import('../flash.js');
const { Job } = await import('../job.js');
const { PhoneError } = await import('../usb.js');
const { FIRMWARE } = await import('../partitions.js');
const { installedKernel, pendingFlash } = await import('../settings.js');

// A phone that changes its mode when it is told to and writes down every command.
function setup({ mode = 'android', vars = {}, info = {}, packages = {}, shell = () => '', fail = {}, sideload = async () => {} } = {}) {
  const log = [];
  const all = { product: 'nezha', 'current-slot': 'b', unlocked: 'yes', 'max-download-size': '0x10000000', 'has-slot:boot': 'yes', 'has-slot:system': 'yes', 'has-slot:vendor_dlkm': 'yes', ...vars };
  const phones = {
    problem: '', lock() {}, get info() {
      return phones.phone.info;
    }, async scan() {}, async drop() {
      phones.dropped = phones.phone;
      phones.phone = null;
    },
    enter(m) {
      phones.phone = { info: { mode: m, serial: 'TEST', romBuild: m === 'android' ? '20270101' : '', ...info }, io };
      return phones.phone;
    },
    async restart(job, target) {
      log.push('> ' + target);
      return phones.enter(target);
    },
    async waitFor(job, modes) {
      return phones.enter(modes[0]);
    },
  };
  const io = {
    getvar: async (v) => (v === 'is-userspace' ? (phones.phone.info.mode === 'fastbootd' ? 'yes' : 'no') : all[v] ?? ''),
    command: async (c) => {
      log.push(c);
      const e = fail[c]?.shift();
      if (e) throw e;
      return '';
    },
    download: async (d, sent) => {
      log.push('download ' + d.length);
      sent(d.length);
    },
    sideload: async (file) => {
      log.push('sideload ' + file.name);
      await sideload(file);
    },
    shell: async (c) => (log.push(c), shell(c)), service: async (s) => (log.push(s), ''), exec: async (c, onData) => onData(shell(c)), close: async () => {},
  };
  phones.enter(mode);
  const saved = {};
  const files = {
    savedBytes: async () => 0, download: async (p, signal, onProgress) => onProgress(p.package.size), verifyPackage: async () => {}, openPackage: async (p) => packages[p.tag],
    newBackup: async () => ({
      writer: async (name) => ({ write: async (d) => (saved[name] = Buffer.concat([saved[name] || Buffer.alloc(0), d])), close: async () => {} }),
      write: async (name, d) => (saved[name] = d),
    }),
  };
  const ctx = { phones, files, fetchGapps: async () => ({ tag: 'gapps-1', name: 'MindTheGapps.zip', package: { size: 1 } }) };
  return { ctx, log, saved, async run(flow, opt, answer) {
    const job = new Job('Test', () => job.choices.length && answer && setTimeout(job.choices[answer(job)]?.pick));
    await flows.runJob(job, ctx, flow, opt);
    return job;
  } };
}

const release = (tag, blob, more) => ({ tag, package: { size: blob.size, name: tag }, images: [], requiresRom: '', build: '', ...more });
const file = (name) => new File(['zip'], name);
const ROM = zip(rom);
const romRelease = release('rom-1', ROM);
const packages = { 'rom-1': ROM, 'gapps-1': new Blob(['gapps']) };
const flashed = (log) => log.filter((c) => /^(flash|erase|update-super|set_active|>|sideload|reboot|snapshot)/.test(c));
const ROM_COMMANDS = ['set_active:b', 'flash:boot_b', 'flash:vbmeta', '> fastbootd', 'update-super:super', 'flash:system_b'];

test('a ROM update sends the same commands as fastboot update', async () => {
  const p = setup({ packages });
  const job = await p.run(flows.romInstall, { release: romRelease });
  assert.equal(job.error, '');
  assert.deepEqual(p.log.slice(0, 13), ['> bootloader', 'set_active:b', 'download 4096', 'flash:boot_b', 'download 4096', 'flash:vbmeta', '> fastbootd', 'download 4096', 'update-super:super',
    'resize-logical-partition:system_b:0', 'resize-logical-partition:system_b:8192', 'download ' + system.length, 'flash:system_b']);
  assert.ok(!p.log.some((c) => c.startsWith('erase')));
  assert.equal(pendingFlash.get(), null);
  assert.ok(job.steps.every((s) => s.state === 'done'));
});

test('a clean install erases data, GApps and the additional ZIP follow', async () => {
  const p = setup({ packages });
  const job = await p.run(flows.romInstall, { file: ROM, wipe: true, gapps: {}, extra: file('root.zip') });
  assert.equal(job.error, '');
  assert.deepEqual(flashed(p.log), ['> bootloader', ...ROM_COMMANDS.slice(0, 4), 'update-super:super:wipe', 'flash:system_b', 'erase:userdata', 'erase:metadata',
    '> recovery', '> sideload', 'sideload MindTheGapps.zip', '> sideload', 'sideload root.zip', 'reboot:']);
});

test('nothing is written to the wrong or a locked phone', async () => {
  for (const vars of [{ product: 'other' }, { unlocked: 'no' }, { 'current-slot': '' }, { 'max-download-size': '' }, { 'max-download-size': '1024' }]) {
    const p = setup({ packages, vars });
    const job = await p.run(flows.romInstall, { release: romRelease, wipe: true });
    assert.ok(job.error);
    assert.deepEqual(p.log, ['> bootloader']);
    assert.equal(pendingFlash.get(), null);
  }
  const other = setup();
  assert.match((await other.run(flows.romInstall, { file: zip({ ...rom, 'android-info.txt': Buffer.from('require board=other\n') }) })).error, /not for the Xiaomi/);
  assert.deepEqual(other.log, []);
});

test('an interrupted flash is remembered and blocks starting Android', async () => {
  const p = setup({ packages, fail: { 'flash:system_b': [new PhoneError('gone', 'x')] } });
  const job = await p.run(flows.romInstall, { release: romRelease, gapps: {} });
  assert.match(job.error, /disconnected.*not started/);
  assert.equal(pendingFlash.of('test').what, 'ROM');
  assert.ok(!p.log.includes('> recovery'));
  for (const [flow, opt] of [[flows.restart, 'android'], [flows.gappsOnly, { gapps: {} }]]) {
    const q = setup({ mode: 'bootloader' });
    assert.match((await q.run(flow, opt)).error, /last ROM flash on this phone did not finish/);
    assert.deepEqual(q.log, []);
  }
});

// Real sizes, filled with one number each.
const images = [];
const firmware = {};
for (const [partition, size] of [...FIRMWARE, ['modemfirmware-global', 177156096]]) {
  const data = Buffer.alloc(size, images.length + 1), global = partition.endsWith('-global');
  firmware[partition + '.img'] = data;
  images.push({ file: partition + '.img', partition: partition.replace('-global', ''), variant: global ? 'global' : partition === 'modemfirmware' ? 'cn' : '', size, sha256: sha(data) });
}
const FW = zip(firmware);
const fw = release('firmware-1', FW, { images });
const allFirmware = [...FIRMWARE.keys()].map((p) => `flash:${p}_ab`);

test('first install: firmware, erased data and ROM without a restart in between', async () => {
  const p = setup({ packages: { ...packages, 'firmware-1': FW }, info: { os: 'hyperos' } });
  const job = await p.run(flows.firstInstall, { firmware: { release: fw, modem: 'global' }, release: romRelease, gapps: {} });
  assert.equal(job.error, '');
  assert.deepEqual(flashed(p.log), ['> bootloader', ...allFirmware, ...ROM_COMMANDS.slice(0, 4), 'update-super:super:wipe', 'flash:system_b', 'erase:userdata', 'erase:metadata',
    '> recovery', '> sideload', 'sideload MindTheGapps.zip', 'reboot:']);
  const sent = p.log.filter((c) => c.startsWith('download')).slice(0, 44);
  assert.deepEqual(sent, [...FIRMWARE].map(([n, size]) => 'download ' + (n === 'modemfirmware' ? 177156096 : size)));
});

test('firmware alone stays in the bootloader, modem only writes one image', async () => {
  const p = setup({ packages: { 'firmware-1': FW } });
  assert.equal((await p.run(flows.firmwareFlash, { release: fw, modem: 'cn' })).error, '');
  assert.deepEqual(flashed(p.log), ['> bootloader', ...allFirmware]);
  const m = setup({ packages: { 'firmware-1': FW }, mode: 'bootloader' });
  assert.equal((await m.run(flows.firmwareFlash, { release: fw, modem: 'cn', modemOnly: true })).error, '');
  assert.deepEqual(m.log, ['download 176959488', 'flash:modemfirmware_ab']);
});

test('a sparse image in the firmware is sent as it is', async () => {
  const size = 33018052, data = Buffer.concat([system, Buffer.alloc(size - system.length)]), blob = zip({ 'vm-bootsys.img': data });
  const im = await prepareImages(blob, [{ partition: 'vm-bootsys', file: 'vm-bootsys.img', size, sha256: sha(data) }], new AbortController().signal, () => {});
  const sent = [];
  await flashImage({ getvar: async () => '', command: async (c) => sent.push(c), download: async (d) => sent.push(sha(d)) }, im[0], 'ab', () => {}, () => {});
  assert.deepEqual(sent, [sha(data), 'flash:vm-bootsys_ab']);
});

test('a changed firmware image stops before the phone restarts', async () => {
  const bad = { ...fw, images: images.map((im) => (im.partition === 'tz' ? { ...im, sha256: sha('x') } : im)) };
  const p = setup({ packages: { 'firmware-1': FW } });
  assert.match((await p.run(flows.firmwareFlash, { release: bad, modem: 'cn' })).error, /tz.img does not match/);
  assert.deepEqual(p.log, []);
});

test('an image that fails is tried once more, then the job stops', async () => {
  const no = () => new PhoneError('refused', 'write failed');
  const once = setup({ packages: { 'firmware-1': FW }, fail: { 'flash:modemfirmware_ab': [no()] } });
  assert.equal((await once.run(flows.firmwareFlash, { release: fw, modem: 'cn', modemOnly: true })).error, '');
  const twice = setup({ packages: { 'firmware-1': FW }, fail: { 'flash:modemfirmware_ab': [no(), no()] } });
  assert.match((await twice.run(flows.firmwareFlash, { release: fw, modem: 'cn', modemOnly: true })).error, /Do not restart the phone/);
  assert.equal(pendingFlash.get().what, 'Modem');
});

test('a kernel goes to the bootloader and fastbootd and is remembered', async () => {
  const data = { 'boot.img': block(7), 'vbmeta.img': block(8), 'vendor_dlkm.img': block(9) };
  const K = zip(data);
  const kernel = release('kernel-1', K, { build: '6.12-test', images: Object.entries(data).map(([f, d]) => ({ file: f, partition: f.slice(0, -4), variant: '', size: d.length, sha256: sha(d) })) });
  const p = setup({ packages: { 'kernel-1': K } });
  assert.equal((await p.run(flows.imageFlash, { release: kernel })).error, '');
  assert.deepEqual(flashed(p.log), ['> bootloader', 'flash:vbmeta', 'flash:boot_b', '> fastbootd', 'flash:vendor_dlkm_b', 'reboot']);
  assert.deepEqual(installedKernel.get('TEST'), { tag: 'kernel-1', uname: '6.12-test', romBuild: '20270101' });
  const other = setup({ packages: { 'kernel-1': K } });
  assert.match((await other.run(flows.imageFlash, { release: { ...kernel, requiresRom: '20261201' } })).error, /needs the ROM build 20261201/);
  assert.deepEqual(other.log, []);
});

test('images from a folder, unknown files are left alone', async () => {
  const p = setup({ mode: 'bootloader' });
  const list = [['notes.txt', 'x'], ['abl.img', 'x'], ['system.img', system], ['boot.img', block(1)]].map(([n, d]) => new File([d], n));
  assert.equal((await p.run(flows.imageFlash, { files: list })).error, '');
  assert.deepEqual(flashed(p.log), ['flash:boot_b', '> fastbootd', 'flash:system_b', 'reboot']);
  const none = setup();
  assert.match((await none.run(flows.imageFlash, { files: list.slice(0, 2) })).error, /No flashable images/);
  assert.deepEqual(none.log, []);
});

test('an additional ZIP that fails is a question and never fails the job', async () => {
  const failing = { sideload: async () => { throw new PhoneError('refused', 'Recovery did not install it.'); } };
  const start = setup({ packages, ...failing });
  const a = await start.run(flows.romInstall, { release: romRelease, extra: file('root.zip') }, () => 2);
  assert.ok(a.success);
  assert.match(a.note, /root.zip was not installed/);
  assert.equal(start.log.at(-1), 'reboot:');
  const stay = setup({ packages, ...failing });
  const b = await stay.run(flows.romInstall, { release: romRelease, extra: file('root.zip') }, () => 1);
  assert.match(b.note, /waits in ADB sideload/);
  assert.equal(stay.log.at(-1), '> sideload');
  let tries = 0;
  const again = setup({ packages, sideload: async () => { if (tries++ === 0) throw new PhoneError('refused', 'no'); } });
  const c = await again.run(flows.romInstall, { release: romRelease, extra: file('root.zip') }, () => 0);
  assert.equal(c.note, 'The first boot after an update can take a little longer than usual.');
  assert.equal(tries, 2);
});

test('a job that is cancelled while it downloads writes nothing', async () => {
  const p = setup({ packages });
  p.ctx.files.download = async (_, signal) => {
    job.cancel();
    signal.throwIfAborted();
  };
  const job = new Job('Test');
  await flows.runJob(job, p.ctx, flows.romInstall, { release: romRelease });
  assert.equal(job.error, 'Cancelled');
  assert.deepEqual(p.log, []);
});

test('backup copies and compares', async () => {
  const data = Buffer.alloc(3 * B, 5);
  const shell = (wrong) => (c) => (c.includes('blockdev') ? (c.includes('fsc') ? '' : String(data.length)) : c.includes('dd if') ? data : c.includes('sha256sum') ? sha(wrong ? 'x' : data) + '  f'
    : c.includes('slot_suffix') ? '_b' : 'uid=0(root)');
  const p = setup({ shell: shell(false) });
  const job = await p.run(flows.backup, { root: true, deviceData: true, bootImages: true, name: 'Backup' });
  assert.equal(job.error, '');
  assert.ok(p.saved['persist.img'].equals(data) && p.saved['boot_b.img'] && !p.saved['fsc.img']);
  assert.ok(!p.log.some((c) => /^(flash|erase|>)/.test(c)));
  assert.match((await setup({ shell: shell(true) }).run(flows.backup, { root: true, deviceData: true })).error, /does not match the phone/);
  assert.match((await setup({ shell: () => 'uid=2000' }).run(flows.backup, { root: false, deviceData: true })).error, /does not give root/);
});
