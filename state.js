// What the page shows, and the facts derived from it.

import { installList, newBeta, ofKind } from './releases.js';
import { settings } from './settings.js';

export const S = {
  page: 'home', job: null, retry: null, backupJob: false,
  releases: [], fetching: false, fetchError: '', lastChecked: '', round: 0,
  tab: 'rom', pick: { rom: '', kernel: '', firmware: '' }, installMode: '', osSerial: '', os: '', region: '', modem: 'cn', modemManual: false,
  gappsOn: true, gappsTouched: false, clean: false, extraOn: true, modemOnly: false,
  localKind: 'zip', localZip: null, localFolder: null,
  backup: { deviceData: true, firmware: true, bootImages: false, system: false }, backupRoot: true, backupTouched: false, savedBackup: null,
  downloads: 0, importing: '', importError: {},
};

// Filled by app.js.
export const app = { phones: null, render() {}, go() {}, check() {}, startJob() {} };

export const phoneReady = (d) => !!d.mode && d.mode !== 'unauthorized';
export const label = (r) => r.label;
export const stable = (kind) => ofKind(S.releases, kind);
export const beta = (kind) => newBeta(S.releases, kind);
export const list = (kind) => (kind === 'firmware' ? stable('firmware') : installList(S.releases, kind));
// The release picked in a list, the first one until another is picked.
export const picked = (kind) => list(kind).find((r) => r.tag === S.pick[kind]) || list(kind)[0] || null;

const globalHardware = (region) => ['GL', 'GLOBAL'].includes(region.toUpperCase());

// Remembers which OS the phone runs. An install type picked by hand is dropped when that changes.
export function trackPhone(d) {
  if (!d.serial) return;
  if (d.serial !== S.osSerial) Object.assign(S, { osSerial: d.serial, os: '', installMode: '', region: '', modemManual: false });
  if (d.os && d.os !== S.os) Object.assign(S, { os: d.os, installMode: '' });
  if (d.region && d.region !== S.region) Object.assign(S, { region: d.region, modemManual: false });
  // Chinese hardware, or a device type not read yet, gets the Chinese modem.
  if (!S.modemManual) S.modem = globalHardware(S.region) ? 'global' : 'cn';
  if (d.mode === 'android') {
    if (!S.gappsTouched) S.gappsOn = d.gapps || installMode() === 'first';
    if (!S.backupTouched) S.backupRoot = d.root;
  }
}

export const modemBadge = (m) => (['CN', 'GL', 'GLOBAL'].includes(S.region.toUpperCase()) && (globalHardware(S.region) ? 'global' : 'cn') === m ? 'Matches this phone' : '');

// HyperOS needs a first install. LineageOS, or an OS not read yet, gets an update.
export const installMode = () => S.installMode || (S.os === 'hyperos' ? 'first' : 'update');
export const firstInstall = () => S.tab === 'rom' && installMode() === 'first';

export const gappsFromFile = () => settings.gappsSource === 'file';
export const gappsName = () => (gappsFromFile() ? settings.gappsFile || 'Your GApps ZIP' : 'MindTheGapps, latest');
export const gappsReady = () => !gappsFromFile() || !!settings.gappsFile;
// Kernel installs never include GApps.
export const gappsUsed = () => S.tab === 'gapps' || (S.tab !== 'kernel' && S.gappsOn);
export const extraUsed = () => settings.expert && !!settings.extraZip && S.extraOn && S.tab !== 'gapps';
