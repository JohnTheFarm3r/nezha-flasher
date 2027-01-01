// The questions before something happens, and the update notices.

import { banner, dialog, eraseInput, h, icon, label as section, sub, table } from './ui.js';
import { S, app, extraUsed, firstInstall, gappsName, gappsFromFile, gappsUsed, label, picked } from './state.js';
import { LOGICAL } from './partitions.js';
import { romName } from './builds.js';
import { BETA_WARNING, replacesBootImages } from './releases.js';
import { settings } from './settings.js';
import { clearDownloads as clear, downloadsSize, importedZip } from './storage.js';
import { diag } from './logs.js';
import { bytes } from './format.js';
import { turnOff, turnOn } from './alerts.js';
import { VERSION } from './version.js';
import * as flows from './flows.js';
import { changelog as notes, chosenImages, openInstall } from './pages.js';

const phoneLine = (d) => ['Xiaomi 17 Ultra', d.serial, d.slot && 'Slot ' + d.slot.toUpperCase()].filter(Boolean).join(' · ');
const note = (glyph, text, tone = '') => h('p', { class: 'note ' + tone }, icon(glyph), h('span', {}, text));
const bare = (r, prefix) => label(r).replace(new RegExp(`^${prefix} `), '');

export const changelog = (r) => dialog({ glyph: 'document', title: label(r), text: r.kind === 'firmware' ? 'Xiaomi stock firmware' : 'Published ' + r.published, wide: true, body: notes(r), cancel: 'Close' });

export async function restart(d, mode, title) {
  const text = d.mode === 'sideload' ? 'In ADB sideload the phone restarts only after you tap Cancel on its screen. The tool tells you when.' : 'The phone restarts now. Apps that are open on it are closed.';
  if (await dialog({ glyph: 'power', title: `Restart to ${title}?`, text: phoneLine(d), body: note('power', text), cancel: 'Cancel', ok: 'Restart' })) app.startJob('Restart to ' + title, flows.restart, mode, { retry: false });
}

export async function eraseData(d) {
  const input = eraseInput();
  return !!(await dialog({
    glyph: 'erase', title: 'Erase all data?', text: phoneLine(d), danger: true, cancel: 'Keep my data', ok: 'Erase data', okKind: 'danger', check: () => input.querySelector('input').value.trim().toUpperCase() === 'ERASE',
    body: [sub("A clean install erases the phone's storage."), banner('warning', 'Apps, photos, messages and files on the phone are deleted and cannot be restored.', 'bad'), input],
  }));
}

export async function clearDownloads() {
  if (!(await dialog({ glyph: 'erase', title: 'Clear downloads?', text: bytes(S.downloads) + ' in this browser', danger: true, cancel: 'Cancel', ok: 'Clear downloads', okKind: 'danger',
    body: sub('Deletes the downloaded ROM, firmware, kernel and GApps files. The next install downloads them again.') }))) return;
  await clear();
  S.downloads = await downloadsSize();
  app.render();
}

// A beta is confirmed twice: its warning first, then the install.
const betaWarning = async (r) => !!(await dialog({ glyph: 'warning', title: r.kind === 'rom' ? 'Beta ROM' : 'Beta kernel', text: label(r), danger: true, body: banner('warning', BETA_WARNING, 'bad'), cancel: 'Cancel', ok: 'I understand, continue', okKind: 'danger' }));

const inRecovery = (d) => d.mode === 'recovery' || d.mode === 'sideload';

function installNote(d, logical) {
  const gapps = gappsUsed(), extra = extraUsed();
  const then = gapps || extra ? `, then to Lineage recovery to install ${[gapps && 'GApps', extra && 'the additional ZIP'].filter(Boolean).join(' and ')}, then starts Android.` : ', then starts Android.';
  return (d.mode === 'bootloader' ? 'The phone is already in the bootloader' : 'The phone restarts to the bootloader') + (logical === null ? ' for the flash' : logical ? ', then to fastbootd for the system partitions' : '') + then;
}

async function confirm(d, { rows, restartNote, romInstall, erase, beta, typeErase, title, ok, glyph }) {
  const input = typeErase && eraseInput();
  const yes = await dialog({
    glyph: erase ? 'erase' : glyph, title, text: phoneLine(d), danger: erase, cancel: 'Cancel', ok, okKind: erase || beta ? 'danger' : 'primary', check: input && (() => input.querySelector('input').value.trim().toUpperCase() === 'ERASE'),
    body: [table(rows), section('What happens'), restartNote && note('power', restartNote), note('usb', 'Keep this page open and the cable connected until the tool says it is finished.'),
      romInstall && !erase && note('check', 'Data is not erased.', 'good'), erase && banner('warning', 'All data on the phone will be erased. Apps, photos, messages and files cannot be restored.', 'bad'),
      beta && banner('warning', 'Beta release, flashed at your own risk.', 'bad'), input],
  });
  if (!yes) return false;
  diag(`User confirmed: ${title} ${rows.map((r) => r.join(': ')).join(', ')}. Phone ${d.serial} slot ${d.slot}`);
  return true;
}

export async function startInstall(d) {
  const { tab } = S, first = firstInstall(), r = tab === 'rom' || tab === 'kernel' ? picked(tab) : null, zip = tab === 'local' && S.localKind === 'zip';
  const gapps = gappsUsed(), extra = extraUsed(), fw = first && picked('firmware'), beta = !!r?.beta, clean = S.clean, { modem } = S;
  const local = tab === 'local' && (zip ? S.localZip : S.localFolder);
  if (beta && !(await betaWarning(r))) return;
  if (beta) diag('User accepted the beta warning for ' + r.tag);
  const q = { rows: [], glyph: 'download', ok: 'Install', beta, restartNote: installNote(d, null) };
  const gappsRow = ['GApps', gapps ? gappsName() : 'None'], rootRow = ['Root', 'Removed. Root again afterward.'];
  if (tab === 'gapps') {
    Object.assign(q, { title: 'Install GApps?', glyph: 'package', rows: [['GApps', gappsName()], ['Method', 'ADB sideload in Lineage recovery']],
      restartNote: inRecovery(d) ? 'The phone is already in recovery. Android is started when GApps are installed.' : 'The phone restarts to Lineage recovery, then starts Android.' });
  } else if (first) {
    Object.assign(q, { title: beta ? 'Start first install with a beta ROM?' : 'Start first install?', ok: beta ? 'Erase and install beta' : 'Erase and install', erase: true, typeErase: true, romInstall: true,
      rows: [['Firmware', bare(fw, 'Firmware')], ['Modem', modem === 'global' ? 'Global' : 'Chinese'], ['ROM', label(r)], gappsRow] });
  } else if (tab === 'rom') {
    Object.assign(q, { title: beta ? 'Install this beta ROM?' : 'Install this ROM?', ok: beta ? 'Install beta' : 'Install', erase: clean, romInstall: true, rows: [['ROM', label(r)], gappsRow, d.root && rootRow].filter(Boolean) });
  } else if (tab === 'kernel') {
    Object.assign(q, { title: beta ? 'Install this beta kernel?' : 'Install this kernel?', ok: beta ? 'Install beta' : 'Install', glyph: 'layers', rows: [['Kernel', label(r)], d.root && replacesBootImages(r) && rootRow].filter(Boolean) });
  } else {
    Object.assign(q, { title: zip ? 'Install this package?' : 'Flash these images?', ok: zip ? 'Install' : 'Flash', glyph: zip ? 'document' : 'folder', erase: zip && clean, romInstall: zip, rows: [[zip ? 'Package' : 'Folder', local.name], gappsRow] });
  }
  if (tab === 'kernel' || (tab === 'local' && !zip)) q.restartNote = installNote(d, chosenImages(d).some((p) => LOGICAL.includes(p)));
  if (extra) q.rows.push(['Additional ZIP', settings.extraZip]);
  if (!(await confirm(d, q))) return;

  // The imported ZIPs are opened when the job starts, also when it is retried.
  const opened = async (name, text) => (await importedZip(name)) || Promise.reject(new Error(text));
  const own = gappsFromFile();
  const ready = (flow, opt) => async (job, ctx) => flow(job, ctx, {
    ...opt, gapps: gapps ? (own ? { file: await opened('gapps', 'The selected GApps file was not found.') } : {}) : null,
    extra: extra ? await opened('extra', 'The additional ZIP was not found. Import it again in Settings. Nothing was flashed.') : null,
  });
  if (tab === 'gapps') app.startJob('Installing GApps', ready(flows.gappsOnly, {}));
  else if (first) app.startJob('First install', ready(flows.firstInstall, { firmware: { release: fw, modem }, release: r }));
  else if (tab === 'rom') app.startJob('Installing ' + label(r), ready(flows.romInstall, { release: r, wipe: clean }));
  else if (tab === 'kernel') app.startJob('Installing ' + label(r), ready(flows.imageFlash, { release: r }));
  else if (zip) app.startJob('Installing ROM package', ready(flows.romInstall, { file: local, wipe: clean }));
  else app.startJob('Flashing images', ready(flows.imageFlash, { files: local.files }));
}

export async function startFirmware(d) {
  const r = picked('firmware'), { modem, modemOnly } = S;
  const yes = await confirm(d, {
    title: modemOnly ? 'Flash modem?' : 'Flash firmware?', ok: 'Flash', glyph: 'chip',
    rows: [['Firmware', bare(r, 'Firmware')], ['Modem', modem === 'global' ? 'Global' : 'Chinese'], ['Writes', modemOnly ? 'modemfirmware, to both slots' : 'All 44 images, to both slots']],
    restartNote: d.mode === 'bootloader' ? 'The phone is already in the bootloader and stays there afterwards.' : 'The phone restarts to the bootloader and stays there afterwards.',
  });
  if (yes) app.startJob(modemOnly ? 'Flashing modem' : 'Flashing firmware', flows.firmwareFlash, { release: r, modem, modemOnly });
}

export async function startBackup(d) {
  const root = S.backupRoot, what = { ...S.backup };
  const yes = await confirm(d, {
    title: 'Start backup?', ok: 'Start backup', glyph: 'save', rows: [['Method', root ? 'Root in Android' : 'Lineage recovery'], ['Saved', 'In this browser, then as a ZIP']],
    restartNote: root ? '' : inRecovery(d) ? 'The phone is already in recovery. Android is started when the copy is done.' : 'The phone restarts to Lineage recovery for the copy, then starts Android.',
  });
  if (!yes) return;
  S.savedBackup = null;
  const name = 'Xiaomi17Ultra-backup-' + new Date().toLocaleString('sv').slice(0, 16).replace(' ', '-').replace(':', '');
  app.startJob('Backup', flows.backup, { root, ...what, name }, { retry: false, backup: true });
}

export async function updateNotice(d, news) {
  const betas = news.some((r) => r.beta), stable = news.some((r) => !r.beta), have = d.os === 'lineage' ? romName(d) : '';
  const yes = await dialog({
    glyph: 'download', title: stable && betas ? 'Update and beta update available' : betas ? 'Beta update available' : 'Update available', text: have ? 'This phone has ' + have : 'Published ' + news[0].published,
    body: table(news.map((r) => [r.beta ? (r.kind === 'rom' ? 'Beta ROM' : 'Beta kernel') : r.kind === 'rom' ? 'ROM' : 'Kernel', label(r)])), cancel: 'Later', ok: 'Go to Install',
  });
  if (yes) openInstall(news[0]);
}

export async function askAlerts() {
  const yes = await dialog({ glyph: 'bell', title: 'Get notified of new releases?', text: 'ROMs, kernels and firmware', cancel: 'Not now', ok: 'Turn on',
    body: sub('Your system shows a notification once for each new release. The browser asks for permission next. You can change this in Settings.') });
  await (yes ? turnOn(S.releases) : turnOff());
  app.render();
}

export const flasherUpdate = async (version) => !!(await dialog({ glyph: 'download', title: 'Flasher update available', text: `Version ${version}, you have ${VERSION}`, escape: false, ok: 'Load new version',
  body: sub('Load the new version before you go on. It may contain fixes or changes the flasher needs to work correctly.') }));
