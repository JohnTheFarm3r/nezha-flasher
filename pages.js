// The pages. Each function returns what the page shows for the connected phone d.

import { alerts, turnOff, turnOn } from './alerts.js';
import { banner, button, card, choice, details, gap, h, header, icon, label as section, link, linkRow, listRow, numbered, pickFiles, pill, saveFile, segmented, site, sub, toggle } from './ui.js';
import { S, app, beta, extraUsed, firstInstall, gappsFromFile, gappsName, gappsReady, gappsUsed, installMode, label, list, modemBadge, phoneReady, picked, stable } from './state.js';
import { ADB, FASTBOOT } from './usb.js';
import { MODES } from './phone.js';
import { BOOT, FIRMWARE, LOGICAL } from './partitions.js';
import { deviceType, newerBuild, romName } from './builds.js';
import { BETA_WARNING, replacesBootImages } from './releases.js';
import { kernelInstalled, kernelUpdate, pendingFlash, saveSettings, settings } from './settings.js';
import { deleteBackup, importZip, importedZip, removeZip } from './storage.js';
import { storedZip } from './zip.js';
import { localImages } from './flash.js';
import { logsZip } from './logs.js';
import { bytes } from './format.js';
import { VERSION } from './version.js';
import * as dialogs from './dialogs.js';

export const KOFI = 'https://ko-fi.com/johnthefarmer';
const SOURCE = 'https://github.com/JohnTheFarm3r/nezha-flasher';
const ROOT_LOST = 'Root is removed. This replaces the boot images root is installed in. Root again afterward with the method you used.';

const set = (values) => {
  Object.assign(S, values);
  app.render();
};
const unlocked = (d) => ({ yes: 'Unlocked', no: 'Locked' })[d.unlocked] || '';
const shortKernel = (d) => d.kernel.split('-')[0];
const installed = (r, d) => (r.kind === 'rom' ? !!d.romBuild && r.build === d.romBuild : kernelInstalled(r, d));

export const connectPhone = () => app.phones.request([ADB, FASTBOOT]);
export const connectButton = (kind = 'primary') => button('Connect phone', connectPhone, { kind, glyph: 'usb', enabled: !!navigator.usb && !app.phones.opening });

export function pendingBanner() {
  const p = pendingFlash.get();
  return p && gap(
    banner('warning', `The last ${p.what} flash did not finish (started ${p.date}). Do not start Android on this phone. Flash it again from the start.`, 'bad'),
    S.retry && h('div', {}, button('Retry from the start', S.retry, { kind: 'primary' })));
}

function phoneHint(d) {
  if (d.mode === 'unauthorized') return banner('warning', 'Allow USB debugging on the phone.', 'warn');
  return gap(app.phones.problem ? banner('warning', app.phones.problem, 'warn') : banner('usb', 'Connect the phone with a USB cable. In Android, turn on USB debugging.'), h('div', {}, connectButton('')));
}

export function changelog(r) {
  const out = [];
  let shown = 0;
  for (const raw of r.body.split('\n')) {
    let line = raw.trim();
    if (!line || (r.beta && line.startsWith('>'))) continue;
    if (/^[-*] /.test(line)) {
      out.push(h('li', {}, line.slice(2)));
      shown++;
      continue;
    }
    line = line.replace(/^#+\s*/, '');
    if (line !== r.published && !label(r).includes(line)) out.push(h('h4', {}, line));
  }
  return h('div', { class: 'changelog' }, shown ? out : sub('No release notes.'), r.beta && banner('warning', BETA_WARNING, 'bad'));
}

// Opens the Install page with this ROM or kernel picked.
export function openInstall(r) {
  S.pick[r.kind] = r.tag;
  S.tab = r.kind;
  app.go('install');
}

// ---------- overview ----------

const isWindows = navigator.userAgent.includes('Windows');

function connectCard(d) {
  const step = (n, title, text) => h('li', {}, h('b', {}, n), h('span', {}, h('strong', {}, title), h('small', {}, text)));
  return h('section', { class: 'card connect' }, gap(
    h('h2', { class: 'big' }, 'Connect your Xiaomi 17 Ultra'),
    sub('In Android, recovery or fastboot. The browser asks once for each mode and remembers it.'),
    h('ol', {}, step('1', 'Turn on USB debugging in Android', 'In Developer options on the phone'), step('2', 'Connect the cable and click Connect phone', "Choose the phone in the browser's list"),
      step('3', 'Allow USB debugging on the phone', 'Tick Always allow from this computer')),
    !navigator.usb && banner('warning', 'This browser cannot use USB devices. Open this page in Chrome, Edge or Brave on a computer.', 'bad'),
    d.mode === 'unauthorized' ? banner('warning', 'The phone is connected. Allow USB debugging on the phone.', 'warn') : app.phones.problem && banner('warning', app.phones.problem, 'warn'),
    h('div', { class: 'buttons' }, connectButton(), isWindows && site('Get USB driver', 'https://developer.android.com/studio/run/win-usb'),
      isWindows && site('How to install it', 'https://developer.android.com/studio/run/oem-usb', 'ghost')),
    !isWindows && sub('On Linux, your user needs access to the phone: install android-sdk-platform-tools-common (Debian, Ubuntu) or android-udev (Arch), then plug the phone in again.')));
}

function latestTiles() {
  const tile = (name, kind) => {
    const r = stable(kind)[0] || (kind !== 'firmware' && beta(kind));
    return card(sub((r?.beta ? 'Latest beta ' : 'Latest ') + name), h('strong', {}, r ? label(r) : S.fetching ? 'Checking' : 'No release yet'),
      r && (kind === 'firmware' ? sub('Xiaomi stock firmware') : h('span', { class: 'sub mono' }, r.published)));
  };
  return h('div', { class: 'three' }, tile('ROM', 'rom'), tile('kernel', 'kernel'), tile('firmware', 'firmware'));
}

export const romIsNew = (d) => {
  const r = stable('rom')[0];
  return !!r?.valid && !!d.romBuild && newerBuild(r.build, d.romBuild);
};

function romHero(d) {
  const r = stable('rom')[0];
  if (!r) return card(sub('ROM'), h('h2', { class: 'big' }, S.fetching ? 'Checking for releases' : beta('rom') ? 'No stable ROM release yet' : 'No ROM release yet'));
  const isNew = romIsNew(d);
  const text = S.os === 'hyperos' ? 'Set up first install' : isNew ? 'Install update' : 'Install';
  return h('section', { class: 'card hero' },
    h('div', {}, h('div', { class: 'buttons' }, isNew ? pill('New ROM', 'solid') : installed(r, d) ? pill('Installed') : pill('ROM', 'accent'), h('span', { class: 'sub' }, 'Published ' + r.published)),
      h('h2', { class: 'big' }, label(r)), !r.valid && sub(r.error, 'warn')),
    h('div', { class: 'well' }, h('dl', { class: 'fields' }, [['Download', r.package ? bytes(r.package.size) : ''], ['Method', 'fastboot update'], ['GApps', d.mode === 'android' && !d.gapps ? 'Not on this phone' : gappsName()]]
      .map(([n, v]) => h('div', {}, h('dt', {}, n), h('dd', {}, v || 'Unknown')))),
    h('div', { class: 'buttons grow' }, button(text, () => openInstall(r), { kind: 'primary', enabled: r.valid }), button('Changelog', () => dialogs.changelog(r)))));
}

function betaCard(d) {
  const rows = [beta('rom'), beta('kernel')].filter(Boolean).map((r) => {
    const rom = r.kind === 'rom', has = installed(r, d);
    const update = rom ? !!d.romBuild && newerBuild(r.build, d.romBuild) : kernelUpdate(r, d);
    return linkRow({ glyph: rom ? 'download' : 'layers', title: rom ? 'Beta ROM' : 'Beta kernel', text: `${label(r)} · ${r.published}`, badge: has ? 'Installed' : update ? 'Beta update' : '', tone: has ? '' : 'warn', onclick: () => openInstall(r) });
  });
  return rows.length > 0 && card(section('Beta / testing'), h('div', { class: 'rows' }, rows));
}

export function home(d) {
  const ready = phoneReady(d);
  const head = header('Overview', S.fetching ? 'Checking for releases' : S.lastChecked ? 'Releases checked today at ' + S.lastChecked : 'Releases not checked yet',
    button(S.fetching ? 'Checking' : 'Check for updates', () => app.check(0), { enabled: !S.fetching, glyph: 'refresh' }));
  const top = [head, pendingBanner(), S.fetchError && banner('warning', S.fetchError, 'warn')];
  if (!ready) return [...top, connectCard(d), latestTiles(), betaCard(d)];
  const ker = stable('kernel')[0] || beta('kernel'), fw = stable('firmware')[0];
  const kerInstalled = ker && kernelInstalled(ker, d);
  // Firmware cannot be read from Lineage, only from HyperOS.
  const fwInstalled = fw && d.hyperosVersion && d.hyperosVersion.startsWith(fw.version);
  const rows = [['Mode', MODES[d.mode]], ['Active slot', d.slot.toUpperCase()], ['Bootloader', unlocked(d)], ['ROM', romName(d)], ['Security patch', d.securityPatch], ['Kernel', shortKernel(d)], ['Device type', deviceType(d.region)]];
  if (d.mode === 'android') rows.push(['Battery', d.battery && d.battery + '%']);
  return [...top, romHero(d), betaCard(d), h('div', { class: 'two even' },
    card(h('div', { class: 'between' }, h('h2', {}, 'This phone'), link('Restart modes', () => app.go('device'))), h('div', { class: 'lines' }, details(rows, ['Security patch', 'Kernel']))),
    card(h('h2', {}, 'Other releases'), h('div', { class: 'rows' },
      linkRow({ glyph: 'layers', title: 'Kernel', text: ker ? `${label(ker)} · ${ker.published}` : 'No release yet', badge: kerInstalled ? 'Installed' : ker?.beta ? 'Beta' : ker && kernelUpdate(ker, d) ? 'Update' : '',
        tone: kerInstalled ? '' : ker?.beta ? 'warn' : 'accent', onclick: () => (ker ? openInstall(ker) : ((S.tab = 'kernel'), app.go('install'))) }),
      linkRow({ glyph: 'chip', title: 'Firmware', text: fw ? `${label(fw)} · Xiaomi stock firmware` : 'No release yet', badge: fwInstalled ? 'Installed' : '', onclick: () => app.go('firmware') }),
      linkRow({ glyph: 'package', title: 'Google apps', text: d.mode !== 'android' ? 'Shown in Android' : d.gapps ? 'Found on this phone' : 'Not on this phone', badge: d.mode === 'android' && d.gapps ? 'Installed' : '',
        onclick: () => ((S.tab = 'gapps'), app.go('install')) }))))];
}

// ---------- install ----------

export const chosenImages = (d) => {
  if (S.tab === 'kernel') return (picked('kernel')?.images || []).map((im) => im.partition);
  return S.localFolder ? localImages(S.localFolder.files).map((im) => im.partition) : [];
};

function flashPlan(d) {
  const first = firstInstall(), gapps = gappsUsed();
  const getGapps = gappsFromFile() ? `Uses your GApps ZIP, ${gappsName()}` : 'Downloads the latest MindTheGapps and checks it';
  const checks = 'Restarts to the bootloader and checks the model, unlock state and slot';
  const rom = (erase) => (erase ? 'Erases data and flashes the ROM' : 'Flashes the ROM');
  const tail = [gapps && 'Restarts to recovery and installs GApps', extraUsed() && `${gapps ? 'Restarts recovery' : 'Restarts to recovery'} and installs ${settings.extraZip}`, 'Starts Android'];
  if (S.tab === 'gapps') return [getGapps, d.mode === 'recovery' || d.mode === 'sideload' ? 'Installs GApps with ADB sideload' : 'Restarts to recovery and installs GApps', 'Starts Android'];
  if (first) {
    const fw = picked('firmware');
    return ['Downloads, verifies and checks the firmware', 'Downloads and verifies the ROM', 'Checks the ROM', gapps && getGapps, checks,
      `Flashes ${fw ? label(fw) : 'the firmware'} with the ${S.modem === 'global' ? 'Global' : 'Chinese'} modem`, rom(true), ...tail].filter(Boolean);
  }
  if (S.tab === 'rom') return ['Downloads the ROM and verifies it', 'Checks the package', gapps && getGapps, checks, rom(S.clean), ...tail].filter(Boolean);
  if (S.tab === 'local' && S.localKind === 'zip') return ['Checks the package', gapps && getGapps, checks, rom(S.clean), ...tail].filter(Boolean);
  const names = chosenImages(d), boot = BOOT.filter((p) => names.includes(p)), logical = LOGICAL.filter((p) => names.includes(p));
  return [S.tab === 'kernel' && 'Downloads and verifies the kernel', S.tab === 'kernel' && 'Checks the images', gapps && getGapps, checks, boot.length > 0 && 'Flashes ' + boot.join(', '),
    logical.length > 0 && 'Restarts to fastbootd and flashes ' + logical.join(', '),
    S.tab === 'local' && !names.length && (S.localFolder ? 'No flashable images found in the chosen folder' : 'Flashes the images in the folder you choose'), ...tail].filter(Boolean);
}

function gappsCard(n, d, canSkip) {
  const note = !gappsReady() ? banner('warning', 'Choose your GApps ZIP in Settings, or switch back to MindTheGapps.', 'warn')
    : canSkip && !S.gappsOn ? sub('No GApps are installed by this run.')
      : S.tab === 'rom' && !firstInstall() && d.mode === 'android' && d.gapps ? sub('GApps are on this phone. They are installed again from recovery after the flash so they keep working.')
        : gappsFromFile() ? sub('Your ZIP is installed from recovery with ADB sideload.') : sub('The latest MindTheGapps for Android 17, checked with its SHA-256, installed from recovery.');
  return card(numbered(n, 'Google apps', d.mode !== 'android' ? '' : d.gapps ? 'Found on this phone' : 'Not on this phone'),
    h('div', { class: 'buttons' }, canSkip && segmented('Google apps', [[true, 'Install GApps'], [false, 'Skip']], S.gappsOn, (v) => set({ gappsOn: v, gappsTouched: true })),
      h('strong', { class: canSkip && !S.gappsOn ? 'faint' : '' }, gappsName()), !gappsFromFile() && pill('Recommended', 'accent'), link('Change in Settings', () => app.go('settings'))), note);
}

function releaseList(items, d, kind, max, subline) {
  return h('div', { class: 'rows boxed' }, items.slice(0, max).map((r, i) => {
    const badge = kind !== 'firmware' && installed(r, d) ? 'Installed' : r.beta ? 'Beta' : i === 0 ? 'Latest' : '';
    return listRow({ title: label(r), text: r.valid ? subline(r) : r.error, on: picked(kind) === r, enabled: r.valid, badge, tone: { Latest: 'solid', Beta: 'warn' }[badge],
      onclick: () => set({ pick: { ...S.pick, [kind]: r.tag } }) });
  }));
}
const empty = (items) => !items.length && sub(S.fetching ? 'Loading releases' : S.fetchError || 'No releases yet.');

const modemChoices = (titles, texts) => h('div', { class: 'pair' }, ['cn', 'global'].map((m, i) => choice(titles[i], texts[i], S.modem === m, () => set({ modem: m, modemManual: true }), modemBadge(m))));

async function pickLocal() {
  if (S.localKind === 'zip') {
    const [file] = await pickFiles({ accept: '.zip' });
    if (file) set({ localZip: file });
    return;
  }
  if (window.showDirectoryPicker) {
    let dir;
    try {
      dir = await window.showDirectoryPicker();
    } catch {
      return;  // closed
    }
    const files = [];
    for await (const entry of dir.values()) if (entry.kind === 'file') files.push(await entry.getFile());
    return set({ localFolder: { name: dir.name, files } });
  }
  const all = await pickFiles({ folder: true });
  // Only the folder itself, not the folders in it.
  if (all.length) set({ localFolder: { name: all[0].webkitRelativePath.split('/')[0], files: all.filter((f) => f.webkitRelativePath.split('/').length === 2) } });
}

const pathBox = (glyph, name, none, text, onclick, enabled = true) => h('div', { class: 'path' }, icon(glyph), h('span', { class: name ? 'mono' : 'faint' }, name || none), button(text, onclick, { enabled }));

function installLeft(d) {
  const { tab } = S;
  if (tab === 'gapps')
    return [gappsCard('1', d, false), banner('info', 'The phone restarts to Lineage recovery and installs the ZIP with ADB sideload.' + (d.mode === 'android' && d.gapps ? ' The GApps on this phone are replaced with this version.' : ''))];
  if (tab === 'local') {
    const zip = S.localKind === 'zip', images = S.localFolder && localImages(S.localFolder.files).map((im) => im.partition);
    return [card(numbered('1', 'Source'), h('div', { class: 'pair' },
      choice('ROM package', 'A full fastboot ZIP, flashed like fastboot update.', zip, () => set({ localKind: 'zip' })),
      choice('Folder with images', 'The .img files the tool knows, like boot.img or vendor_dlkm.img.', !zip, () => set({ localKind: 'folder' }))),
    zip ? pathBox('document', S.localZip?.name, 'No ZIP chosen', 'Choose ZIP', pickLocal) : pathBox('folder', S.localFolder?.name, 'No folder chosen', 'Choose folder', pickLocal),
    !zip && images && (images.length ? gap(sub('Will flash'), h('div', { class: 'chips' }, images.map((n) => h('span', {}, n)))) : banner('warning', 'No flashable images in this folder.', 'warn'))),
    gappsCard('2', d, true)];
  }
  const first = firstInstall(), items = list(tab), stables = items.filter((r) => !r.beta), betas = items.filter((r) => r.beta), r = picked(tab);
  const line = (x) => `${x.published} · ${bytes(x.package.size)}`;
  const type = [choice('Update', 'A newer LineageOS build, or the same one again.', !first, () => setMode('update'), S.os === 'lineage' ? 'Runs LineageOS' : ''),
    choice('First install', 'Coming from HyperOS. Erases all data.', first, () => setMode('first'), S.os === 'hyperos' ? 'Runs HyperOS' : '')];
  const match = r?.requiresRom && d.romBuild === r.requiresRom;
  return [
    tab === 'rom' && card(numbered('1', 'Install type'), h('div', { class: 'pair' }, S.os === 'hyperos' ? type.reverse() : type)),
    card(numbered(tab === 'rom' ? '2' : '1', tab === 'rom' ? 'ROM build' : 'Kernel build'), empty(items), stables.length > 0 && releaseList(stables, d, tab, 6, line),
      betas.length > 0 && gap(section('Beta / testing'), releaseList(betas, d, tab, 6, line))),
    first && card(numbered('3', 'Firmware and modem', d.region && 'Device type: ' + deviceType(d.region)), modemChoices(['Chinese modem', 'Global modem'], ['OS4.0.4.0', 'OS4.0.8.0']),
      list('firmware').length ? releaseList(list('firmware'), d, 'firmware', 3, () => 'Xiaomi stock firmware') : sub(S.fetching ? 'Loading releases' : 'No firmware release yet.')),
    tab === 'rom' && gappsCard(first ? '4' : '3', d, true),
    r?.requiresRom && banner(match ? 'check' : 'warning', `Needs ROM build ${r.requiresRom}. ` + (match ? 'This phone has it.' : d.romBuild ? `This phone has ${d.romBuild}. Install the matching ROM first.` : 'Start Android to check the installed ROM.'), match ? 'good' : 'warn'),
    r && card(section('Changelog'), h('strong', {}, `${label(r)} · ${r.published}`), changelog(r)),
  ];
}

function setMode(mode) {
  S.installMode = mode;
  const d = app.phones.info;
  if (!S.gappsTouched && d.mode === 'android') S.gappsOn = mode === 'first' || d.gapps;
  app.render();
}

async function setClean(on, input) {
  if (on) {
    input.checked = false;
    on = await dialogs.eraseData(app.phones.info);
  }
  set({ clean: on });
}

export function install(d) {
  const first = firstInstall(), { tab } = S, r = tab === 'rom' || tab === 'kernel' ? picked(tab) : null;
  const plan = (tab === 'rom' || tab === 'kernel') && !r ? [] : flashPlan(d);
  const romLike = (tab === 'rom' && !first) || (tab === 'local' && S.localKind === 'zip');
  const rootLost = d.root && (tab === 'rom' ? !first : tab === 'kernel' && r && replacesBootImages(r));
  let can = phoneReady(d) && !(gappsUsed() && !gappsReady()) && !S.importing && !S.job;
  if (r || tab === 'rom' || tab === 'kernel') can = can && !!r?.valid;
  if (first) can = can && !!picked('firmware')?.valid;
  if (tab === 'local') can = can && (S.localKind === 'zip' ? !!S.localZip : chosenImages(d).length > 0);
  return [
    header('Install', 'Pick what to flash. The plan lists every step.', segmented('Install', [['rom', 'ROM'], ['kernel', 'Kernel'], ['local', 'From this PC'], ['gapps', 'GApps only']], tab, (v) => set({ tab: v }))),
    pendingBanner(),
    h('div', { class: 'two' }, h('div', { class: 'column' }, installLeft(d)), h('div', { class: 'column' },
      card(section('Flash plan'), plan.length ? h('ol', { class: 'plan' }, plan.map((p) => h('li', {}, p))) : sub(tab === 'kernel' ? 'No kernel build to install.' : 'No ROM build to install.'),
        (romLike || first) && h('hr'),
        first ? banner('warning', 'All data will be erased. Required when coming from HyperOS. Back up first if you have any important files or apps.', 'bad')
          : romLike && (S.clean ? banner('warning', 'All data on the phone will be erased. Back up first if you have any important files or apps.', 'bad') : h('p', { class: 'kept' }, icon('check'), 'Data is not erased')),
        romLike && toggle('Clean install', 'Erase all data. Asks to confirm.', S.clean, setClean, S.clean),
        settings.expert && settings.extraZip && tab !== 'gapps' && plan.length > 0 && toggle('Additional ZIP', settings.extraZip, S.extraOn, (v) => set({ extraOn: v })),
        rootLost && banner('info', ROOT_LOST, 'warn')),
      !phoneReady(d) && phoneHint(d),
      button(tab === 'gapps' ? 'Review and install GApps' : first ? 'Review first install' : 'Review and install', () => dialogs.startInstall(d), { kind: 'primary large', enabled: can, id: 'start' }))),
  ];
}

// ---------- firmware ----------

export function firmware(d) {
  const r = picked('firmware'), names = S.modemOnly ? ['modemfirmware'] : [...FIRMWARE.keys()];
  return [
    header('Firmware', 'Bootloader, modem and other low-level images, written to both slots.'),
    pendingBanner(),
    h('div', { class: 'two' }, h('div', { class: 'column' },
      card(h('h2', {}, 'Package'), empty(list('firmware')), list('firmware').length > 0 && releaseList(list('firmware'), d, 'firmware', 4, () => `Xiaomi stock firmware · ${FIRMWARE.size} images`)),
      card(h('div', { class: 'between' }, h('h2', {}, 'Modem'), d.region && h('span', { class: 'sub' }, 'Device type: ' + deviceType(d.region))), modemChoices(['Chinese', 'Global'], ['OS4.0.4.0 modem', 'OS4.0.8.0 modem'])),
      card(h('h2', {}, S.modemOnly ? 'Image in this run' : 'Images in this package'), h('div', { class: 'chips' }, names.map((n) => h('span', { class: n === 'modemfirmware' ? 'on' : '' }, n))),
        sub(S.modemOnly ? 'Only modemfirmware is written, to both slots, in the variant chosen above.' : `All ${names.length} images are written to both slots, in this order. modemfirmware is the variant chosen above.`))),
    h('div', { class: 'column' },
      card(section('Anti-rollback'), h('h2', { class: 'big' }, r && r.anti >= 0 ? 'Level ' + r.anti : 'Level unknown'), sub('in this package' + (d.mode === 'bootloader' && d.anti ? `, phone is at level ${d.anti}` : '')),
        sub('The phone and each firmware package report an anti-rollback level. Whether Xiaomi enforces it, and whether a downgrade is safe, is not known and this tool cannot check it.'),
        sub('Before downgrading firmware or the OS, check with the community that it is safe.')),
      card(toggle('Modem only', 'Flash only modemfirmware', S.modemOnly, (v) => set({ modemOnly: v }))),
      sub('The phone stays in the bootloader afterwards.'),
      !phoneReady(d) && phoneHint(d),
      button(S.modemOnly ? 'Review and flash modem' : 'Review and flash firmware', () => dialogs.startFirmware(d), { kind: 'primary large', enabled: phoneReady(d) && !!r?.valid, id: 'start' }))),
  ];
}

// ---------- backup ----------

export function savedBackupCard() {
  const b = S.savedBackup;
  return b && card(section('Finished backup'), h('strong', {}, b.name), sub(`${b.files.length - 1} partitions, ${bytes(b.size)}. It stays in this browser until you delete it or start another one.`),
    h('div', { class: 'buttons' }, button('Save backup', () => saveFile(storedZip(b.files), b.name + '.zip'), { kind: 'primary', glyph: 'save', id: 'save-backup' }), button('Delete', async () => {
      await deleteBackup();
      set({ savedBackup: null });
    })));
}

export function backup(d) {
  const row = (key, title, text, badge, tone) => h('label', { class: 'check' }, h('input', { type: 'checkbox', checked: S.backup[key], onchange: (e) => set({ backup: { ...S.backup, [key]: e.target.checked } }) }),
    h('span', {}, h('strong', {}, title), h('small', {}, text)), pill(badge, tone));
  return [
    header('Backup', 'Copies partitions from the phone to this PC. Nothing on the phone is changed.'),
    d.mode !== 'android' ? banner('info', 'With root, the backup runs in Android. Without root, the tool restarts the phone to Lineage recovery and copies from there.')
      : d.root ? banner('check', 'Root is installed. The phone will ask you to allow it.', 'good') : banner('warning', 'No root found on this phone. Use Lineage recovery.', 'warn'),
    h('div', { class: 'two' }, h('div', { class: 'column' },
      card(h('h2', {}, 'What to back up'), h('div', { class: 'lines' }, row('deviceData', 'Device data', 'persist, modemst1, modemst2, fsg, fsc', 'Unique to this phone', 'accent'),
        row('firmware', 'Firmware', FIRMWARE.size + ' firmware partitions of the active slot'), row('bootImages', 'Boot images', 'boot, init_boot, vendor_boot, dtbo, recovery, vbmeta and more'),
        row('system', 'System partitions', 'system, vendor, product, odm and more', 'Over 10 GB'))),
      savedBackupCard()),
    h('div', { class: 'column' },
      card(section('Method'), segmented('Method', [[true, 'Root in Android'], [false, 'Lineage recovery']], S.backupRoot, (v) => set({ backupRoot: v, backupTouched: true })),
        sub(S.backupRoot ? 'Runs in Android. The phone asks you to allow root access.' : 'The phone restarts to Lineage recovery, the partitions are copied, then it starts Android.')),
      card(section('Save to'), sub('The copies are kept in this browser first. When they match the phone, you save them as one ZIP. This needs the space twice until you delete the copy here.')),
      !phoneReady(d) && phoneHint(d),
      button('Start backup', () => dialogs.startBackup(d), { kind: 'primary large', enabled: phoneReady(d) && Object.values(S.backup).some(Boolean), id: 'start' }))),
  ];
}

// ---------- restart modes ----------

const TILES = [['android', 'System', 'Start Android', 'phone'], ['recovery', 'Recovery', 'Lineage recovery', 'repair'], ['bootloader', 'Bootloader', 'Fastboot for boot images and firmware', 'bolt'],
  ['fastbootd', 'FastbootD', 'Fastboot for system partitions', 'layers'], ['sideload', 'Sideload', 'Recovery ADB sideload', 'download']];

export function device(d) {
  const { phones } = app, ready = phoneReady(d);
  const rows = [['Model', 'Xiaomi 17 Ultra (nezha)'], ['Serial', d.serial], ['Mode', MODES[d.mode]], ['Active slot', d.slot.toUpperCase()], ['ROM', romName(d)], ['Security patch', d.securityPatch], ['Kernel', shortKernel(d)],
    ['Bootloader', unlocked(d)], ['Device type', deviceType(d.region)]];
  if (d.mode === 'android') rows.push(['GApps', d.gapps ? 'Installed' : 'Not found'], ['Root', d.root ? 'Found' : 'Not found'], ['Battery', d.battery && d.battery + '%']);
  if (d.mode === 'bootloader') rows.push(['Anti-rollback', d.anti]);
  return [
    header('Restart modes', 'Restart the phone into another mode. Each restart asks you to confirm.'),
    pendingBanner(),
    phones.devices.length > 1 && card(h('h2', {}, 'Several phones are connected. Choose the one to use.'), h('div', { class: 'rows boxed' }, phones.devices.map((x) =>
      listRow({ title: x.productName || 'Phone', text: 'Serial ' + x.serialNumber, on: phones.phone?.device === x, onclick: () => phones.select(x) })))),
    h('div', { class: 'tiles' }, TILES.map(([mode, title, text, glyph]) => {
      const current = d.mode === mode;
      return h('button', { type: 'button', class: 'tile' + (current ? ' current' : ''), disabled: !ready || current, onclick: () => dialogs.restart(d, mode, title), 'data-mode': mode },
        h('div', { class: 'between' }, icon(glyph), current && pill('Current', 'solid')), h('strong', {}, title), h('small', {}, current ? 'Current mode' : text));
    })),
    ready ? card(h('div', { class: 'between' }, h('h2', {}, 'Phone details'), button('Copy', () => navigator.clipboard.writeText(rows.map(([n, v]) => `${n}: ${v || 'Unknown'}`).join('\n')), { glyph: 'copy' })),
      h('div', { class: 'columns' }, details(rows, ['Serial', 'Security patch', 'Kernel']))) : phoneHint(d),
  ];
}

// ---------- settings ----------

async function importInto(slot, accept, key) {
  const [file] = await pickFiles({ accept });
  if (!file) return;
  set({ importing: slot, importError: {} });
  try {
    await importZip(slot, file);
    settings[key] = (await importedZip(slot)).name;
    saveSettings();
  } catch (e) {
    S.importError = { [slot]: e.message };
  }
  set({ importing: '' });
}

async function removeImported(slot, key) {
  await removeZip(slot);
  settings[key] = '';
  saveSettings();
  set({ importError: {} });
}

function alertsText() {
  if (alerts.blocked) return 'Blocked in the browser. Allow notifications for this page in its site settings.';
  return 'A system notification, once per release, ' + (alerts.closed ? 'also while this page is closed. The browser decides how often it checks.' : 'while this page is open, also in a background tab.');
}

export function settingsPage() {
  const change = (key, value) => {
    settings[key] = value;
    saveSettings();
    app.render();
  };
  const row = (title, text, ...right) => h('div', { class: 'setting' }, h('div', {}, h('strong', {}, title), sub(text)), right);
  const zipBox = (slot, key, none, accept, first) => gap(
    pathBox(slot === 'extra' ? 'package' : 'document', S.importing === slot ? 'Importing' : settings[key], none, settings[key] ? 'Replace' : first, () => importInto(slot, accept, key), !S.importing),
    S.importError[slot] && sub(S.importError[slot], 'warn'),
    settings[key] && !S.importing && h('div', {}, button('Remove', () => removeImported(slot, key))));
  const block = (title, ...children) => h('div', { class: 'column' }, section(title), card(children));
  return [
    header('Settings', 'Changes are saved as you make them.'),
    h('div', { class: 'column narrow' },
      block('Updates', toggle('Check for releases when the page opens', 'ROM, kernel and firmware releases from GitHub', settings.checkOnStart, (v) => change('checkOnStart', v)),
        alerts.supported && [h('hr'), toggle('Notify about new releases', alertsText(), alerts.on, async (v) => {
          await (v ? turnOn(S.releases) : turnOff());
          app.render();
        })],
        alerts.on && !alerts.closed && alerts.install && [h('hr'), row('Install as an app', 'The browser can then also check while this page is closed.', button('Install', alerts.install))]),
      block('GApps', choice('MindTheGapps', 'The latest release for Android 17, downloaded and checked with its SHA-256.', !gappsFromFile(), () => change('gappsSource', 'latest'), 'Recommended'),
        choice('Other', 'A GApps ZIP from this PC. It is sideloaded instead of MindTheGapps on every install. This page keeps its own copy.', gappsFromFile(), () => change('gappsSource', 'file')),
        gappsFromFile() && zipBox('gapps', 'gappsFile', 'No file chosen. Installs with GApps cannot start without it.', '.zip', 'Choose file')),
      block('Storage', row('Downloaded releases', S.downloads ? `${bytes(S.downloads)} in this browser. Reused by the next install of the same release.` : 'Nothing downloaded.',
        button('Clear downloads', dialogs.clearDownloads, { enabled: S.downloads > 0 }))),
      block('Expert', toggle('Expert settings', '', settings.expert, (v) => change('expert', v)),
        settings.expert && [h('hr'), row('Additional ZIP', 'A ZIP that recovery can install, such as a root method or a mod. It is sideloaded after GApps, before Android starts. This page keeps its own copy.'),
          zipBox('extra', 'extraZip', 'No ZIP imported', '.zip,.apk', 'Import ZIP')]),
      block('Diagnostics', row('Session logs', 'Phone state, every command and its output. The newest 30 logs are kept in this browser.', button('Save logs', saveLogs))),
      block('About', h('div', { class: 'lines' }, details([['Version', VERSION], ['Made by', 'JohnTheFarm3r'], ['Source code', h('a', { href: SOURCE + '/tree/web', target: '_blank', rel: 'noopener' }, 'github.com/JohnTheFarm3r/nezha-flasher')],
        ['Support', h('a', { href: KOFI, target: '_blank', rel: 'noopener' }, 'ko-fi.com/johnthefarmer')], ['adb and fastboot', 'Part of this page'], ['License', 'GPL-3.0']], ['Version'])))),
  ];
}

export async function saveLogs() {
  const { blob, name } = await logsZip();
  saveFile(blob, name);
}
