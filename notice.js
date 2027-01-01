// Which new releases the update notice names.

import { beta, stable } from './state.js';
import { newerBuild } from './builds.js';
import { kernelUpdate, notice, saveNotice } from './settings.js';

if (!notice.since) {
  notice.since = new Date().toISOString();
  saveNotice();
}

// Keeps the LineageOS build and kernel read from the phone, for the times it is not connected or cannot tell.
export function rememberPhone(d) {
  if (!d.serial) return;
  if (d.os === 'lineage' && d.romBuild) Object.assign(notice, { serial: d.serial, romBuild: d.romBuild, kernel: d.kernel });
  else if (d.os === 'hyperos' && d.serial === notice.serial) Object.assign(notice, { serial: '', romBuild: '', kernel: '' });
  else return;
  saveNotice();
}

// The newest stable ROM and kernel, and a beta newer than those, when they are an update for the phone. With no phone
// read yet, a release counts when it was published after this page was first used. A release is named once, and not at
// all when it is downloaded already.
export function noticeReleases(d, downloaded) {
  if (d.os === 'hyperos') return [];  // LineageOS is not installed, so nothing is an update
  let phone = d, known = d.os === 'lineage' && !!d.romBuild;
  if (!known && notice.romBuild && (!d.serial || d.serial === notice.serial)) {
    phone = { ...d, serial: notice.serial, romBuild: notice.romBuild, kernel: notice.kernel };
    known = true;
  }
  return [stable('rom')[0], stable('kernel')[0], beta('rom'), beta('kernel')].filter((r) => {
    if (!r?.valid || notice.shown.includes(r.tag) || downloaded(r)) return false;
    if (!known) return r.publishedAt > notice.since;
    return r.kind === 'rom' ? newerBuild(r.build, phone.romBuild) : kernelUpdate(r, phone);
  });
}

// Tags of releases that are gone are dropped, so the list stays short.
export function markShown(news, releases) {
  notice.shown = notice.shown.filter((tag) => releases.some((r) => r.tag === tag)).concat(news.map((r) => r.tag));
  saveNotice();
}
