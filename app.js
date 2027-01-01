import { createKey } from './adbkey.js';
import { Phones } from './phones.js';
import { MODES } from './phone.js';
import { S, app, trackPhone } from './state.js';
import { dialog, h, icon, pill, sub } from './ui.js';
import { KOFI, backup, connectButton, device, firmware, home, install, romIsNew, settingsPage } from './pages.js';
import { fetchGapps, fetchReleases } from './releases.js';
import { markShown, noticeReleases, rememberPhone } from './notice.js';
import { allowedModes, pendingFlash, settings } from './settings.js';
import * as storage from './storage.js';
import * as dialogs from './dialogs.js';
import { cleanLogs, diag } from './logs.js';
import { Job } from './job.js';
import { runJob } from './flows.js';
import { jobView, leaveJobView } from './jobview.js';
import { alerts, releasesChecked, startAlerts } from './alerts.js';
import { startBackground } from './background.js';
import { VERSION } from './version.js';

const side = document.getElementById('side'), main = document.getElementById('page');
const PAGES = { home, install, firmware, device, backup, settings: settingsPage };
const HOUR = 3600000;

async function key() {
  const saved = localStorage.getItem('adb-key');
  if (saved) return JSON.parse(saved);
  const created = await createKey();
  localStorage.setItem('adb-key', JSON.stringify(created));
  return created;
}

// ---------- drawing ----------

function phoneCard(d) {
  const { phones } = app;
  if (!d.mode) return h('section', { class: 'phone off' }, h('div', {}, h('em', {}, icon('usb')), h('span', {}, h('strong', {}, phones.silent && phones.problem ? 'Phone does not answer' : phones.opening ? 'Connecting' : 'No phone connected'),
    h('small', {}, phones.silent && phones.problem ? 'Unplug the cable and plug it in again.' : phones.opening ? 'Reading phone details' : 'Waiting for USB'))), !S.job?.automatic && connectButton(''));
  return h('section', { class: 'phone', title: `Xiaomi 17 Ultra ${d.serial}` }, h('div', {}, h('em', {}, icon('phone')), h('span', {}, h('strong', {}, 'Xiaomi 17 Ultra'), h('small', { class: 'mono' }, ['nezha', d.serial].filter(Boolean).join(' · ')))),
    h('div', { class: 'pills' }, d.mode === 'unauthorized' ? pill('Allow USB debugging', 'warn') : pill(MODES[d.mode], 'accent'), d.slot && pill('Slot ' + d.slot.toUpperCase()), d.unlocked === 'yes' && pill('Unlocked'), d.unlocked === 'no' && pill('Locked', 'warn')),
    phones.devices.length > 1 && sub(`${phones.devices.length} phones connected. Choose one in Restart modes.`, 'warn'));
}

function sidebar(d) {
  const busy = !!S.job?.running;
  const nav = (page, text, glyph, badge) => h('button', { type: 'button', class: 'nav' + (S.page === page && !S.job ? ' on' : ''), 'aria-current': S.page === page && !S.job && 'page', disabled: busy, title: text, onclick: () => app.go(page) },
    icon(glyph), h('span', {}, text), pill(badge, 'solid'));
  return [
    h('div', { class: 'brand' }, h('em', {}, icon('bolt')), h('span', {}, h('strong', {}, 'Xiaomi 17 Ultra Flasher'), h('small', {}, `LineageOS · v${VERSION}`))),
    phoneCard(d),
    h('nav', {}, h('h3', { class: 'label' }, 'Flash'), nav('home', 'Overview', 'home'), nav('install', 'Install', 'download', romIsNew(d) && 'Update'), nav('firmware', 'Firmware', 'chip'),
      h('h3', { class: 'label' }, 'Device'), nav('device', 'Restart modes', 'power'), nav('backup', 'Backup', 'save'),
      h('i'), h('a', { class: 'nav', href: KOFI, target: '_blank', rel: 'noopener', title: 'Support on Ko-fi' }, icon('heart'), h('span', {}, 'Support on Ko-fi')), nav('settings', 'Settings', 'settings')),
  ];
}

let timer = 0;
// Several changes at once are drawn once.
function render() {
  timer ||= setTimeout(draw, 30);
}

function draw() {
  timer = 0;
  const d = app.phones.info;
  trackPhone(d);
  const sideKey = JSON.stringify([d, S.page, S.job?.running, S.job?.automatic, !!S.job, app.phones.opening, app.phones.problem, app.phones.devices.length, S.round]);
  if (side.dataset.key !== sideKey) {
    side.dataset.key = sideKey;
    side.replaceChildren(...sidebar(d).filter(Boolean));
  }
  if (S.job) return jobView(main, closeJob);
  leaveJobView();
  const focus = document.activeElement?.textContent, inside = main.contains(document.activeElement);
  const content = h('div', { class: 'stack' }, PAGES[S.page](d));
  main.replaceChildren(content);
  if (inside && focus) [...main.querySelectorAll('button')].find((b) => b.textContent === focus)?.focus({ preventScroll: true });
  checkNotice();
}

app.render = render;
app.go = (page) => {
  if (S.job?.running) return;
  S.job = null;
  S.page = page;
  render();
  scrollTo(0, 0);
};

// ---------- releases and notices ----------

app.check = async (maxAge) => {
  if (S.fetching) return;
  S.fetching = true;
  render();
  try {
    S.releases = await fetchReleases(maxAge);
    S.fetchError = '';
    S.round++;
    releasesChecked(S.releases).catch((e) => diag('Notification failed: ' + e.message));
    diag(`Releases: ${S.releases.map((r) => r.tag + (r.valid ? '' : ` (${r.error})`)).join(', ')}`);
  } catch (e) {
    S.fetchError = e.message === 'Failed to fetch' ? 'GitHub cannot be reached. Check your internet connection.' : e.message;
    diag('Release check failed: ' + e.message);
  }
  S.lastChecked = new Date().toTimeString().slice(0, 5);
  S.fetching = false;
  lastCheck = Date.now();
  render();
};

let lastCheck = 0, noticeKey = '', newVersion = '', asking = false;

async function checkNotice() {
  const { phones } = app, d = phones.info;
  if (asking || S.job || dialog.open || phones.opening || document.hidden) return;
  if (newVersion) {
    asking = true;
    if (await dialogs.flasherUpdate(newVersion)) await loadNewVersion();
    asking = false;
    return;
  }
  rememberPhone(d);
  if (!S.round || !phones.looked) return;
  const now = [S.round, d.serial, d.os, d.romBuild, d.kernel].join('|');
  const ask = alerts.supported && !alerts.asked && !alerts.blocked;
  if (now === noticeKey && !ask) return;
  noticeKey = now;
  asking = true;
  try {
    const saved = new Set();
    for (const r of S.releases) if (r.valid && (await storage.savedBytes(r)) === r.package.size) saved.add(r.tag);
    const news = noticeReleases(d, (r) => saved.has(r.tag));
    if (news.length) {
      markShown(news, S.releases);
      diag('Update notice shown for ' + news.map((r) => r.tag).join(' '));
      await dialogs.updateNotice(d, news);
    }
    if (ask) await dialogs.askAlerts();
  } finally {
    asking = false;
  }
}
dialog.onclose = () => S.job || checkNotice();

async function checkVersion() {
  try {
    const r = await fetch('version.js?' + Date.now(), { cache: 'no-store' });
    const version = (await r.text()).match(/VERSION = '([\d.]+)'/)?.[1];
    const newer = (a, b) => a.split('.').map(Number).reduce((n, x, i) => n || x - (Number(b.split('.')[i]) || 0), 0) > 0;
    if (version && newer(version, VERSION)) {
      newVersion = version;
      render();
    }
  } catch {
    // Asked again later.
  }
}

// The browser keeps the page's files for a while, so each one is fetched anew first.
async function loadNewVersion() {
  const files = performance.getEntriesByType('resource').map((e) => e.name.split('?')[0]).filter((u) => u.startsWith(location.origin));
  await Promise.all([...new Set([location.href.split(/[?#]/)[0], ...files])].map((u) => fetch(u, { cache: 'reload' }).catch(() => {})));
  location.reload();
}

// With notifications on, an open page goes on checking, also in the background.
setInterval(() => {
  if (alerts.on && !S.job?.running && Date.now() - lastCheck > HOUR / 2) app.check(0);
}, 60000);

// ---------- jobs ----------

let awake = null;
// Keeps the computer from sleeping. The browser lets go of it whenever the page is not visible.
async function keepAwake() {
  if (!S.job?.running || document.hidden || (awake && !awake.released)) return;
  try {
    awake = await navigator.wakeLock?.request('screen');
  } catch {
    // The job does not depend on it.
  }
}

app.startJob = (title, flow, opt, { retry = true, backup: isBackup = false } = {}) => {
  const launch = async () => {
    if (S.job?.running) return;
    const job = new Job(title, render, diag);
    S.job = job;
    S.backupJob = isBackup;
    scrollTo(0, 0);
    diag('Job started: ' + title);
    keepAwake();
    render();
    await runJob(job, { phones: app.phones, files: storage, fetchGapps }, flow, opt);
    awake?.release();
    awake = null;
    if (isBackup) S.savedBackup = await storage.savedBackup();
    S.downloads = await storage.downloadsSize();
    render();
  };
  S.retry = retry ? launch : null;
  return launch();
};

function closeJob(page) {
  S.job = null;
  if (!pendingFlash.get()) S.retry = null;
  if (page) S.page = page;
  render();
}

// ---------- start ----------

// Only one tab can use the phone. The one that connects asks the others to let go of it.
const tabs = new BroadcastChannel('phone');
app.phones = new Phones({ usb: navigator.usb, key, log: diag, onChange: render, allowed: allowedModes });
app.phones.onOpening = () => tabs.postMessage('release');
tabs.onmessage = async () => {
  if (!app.phones.phone || S.job?.running) return;
  await app.phones.drop();
  app.phones.problem = 'The phone is used in another tab now.';
  render();
};

window.addEventListener('beforeunload', (e) => S.job?.running && e.preventDefault());
// The browser can keep the phone reserved after a page is closed or reloaded, so it is released first.
window.addEventListener('pagehide', () => app.phones.phone?.io.close());
window.addEventListener('pageshow', (e) => e.persisted && location.reload());
document.addEventListener('visibilitychange', () => {
  if (document.hidden) return;
  keepAwake();
  if (S.job) return;
  if (Date.now() - lastCheck > HOUR && settings.checkOnStart) {
    checkVersion();
    app.check(0);
  }
  render();
});
window.addEventListener('unhandledrejection', (e) => diag(`Unexpected: ${e.reason?.stack || e.reason}`));

diag(`LOS Xiaomi 17 Ultra Flasher for browsers ${VERSION}, ${navigator.userAgent}`);
startBackground();
// Written by the first version of this page.
if (localStorage.getItem('unfinished')) pendingFlash.set(localStorage.getItem('unfinished'), 'ROM');
for (const old of ['unfinished', 'gapps', 'extra']) localStorage.removeItem(old);
render();
if (navigator.usb) app.phones.start();
else app.phones.looked = true;
await storage.moveOldFiles().catch((e) => diag('Old files were not moved: ' + e.message));
// The browser may have deleted its copies of the imported ZIPs.
for (const [slot, name] of [['gapps', 'gappsFile'], ['extra', 'extraZip']]) if (settings[name] && !(await storage.importedZip(slot))) settings[name] = '';
S.downloads = await storage.downloadsSize();
S.savedBackup = await storage.savedBackup();
cleanLogs();
await startAlerts(render).catch((e) => diag('Notifications are not available: ' + e.message));
checkVersion();
if (settings.checkOnStart) await app.check(300);
render();
