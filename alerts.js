// System notifications for new releases. Used by the page and by its service worker, so what was announced is kept in
// Cache storage, which both can read.

const STORE = 'alerts', SYNC = 'releases';
const KIND = { rom: 'ROM', kernel: 'kernel', firmware: 'firmware' };

const load = async () => {
  const saved = await (await caches.open(STORE)).match('state');
  return { on: false, asked: false, since: '', known: [], ...(saved ? await saved.json() : {}) };
};
const save = async (state) => (await caches.open(STORE)).put('state', new Response(JSON.stringify(state)));
// One at a time, so two tabs do not announce the same release.
const change = (edit) => navigator.locks.request(STORE, async () => {
  const state = await load(), result = await edit(state);
  await save(state);
  return result;
});

// Marks what the user sees in the page, so it is not announced later.
export const markSeen = (releases) => change((s) => {
  s.known = releases.filter((r) => r.valid).map((r) => r.tag);
});

// One notification for each release that was not there before. A release whose files are not ready yet comes later.
export const announce = (registration, releases) => change(async (s) => {
  if (!s.on) return [];
  const news = releases.filter((r) => r.valid && r.publishedAt > s.since && !s.known.includes(r.tag));
  for (const r of news) {
    await registration.showNotification(r.label, { body: `New ${r.beta ? 'beta ' : ''}${KIND[r.kind]} for the Xiaomi 17 Ultra`, tag: r.tag, icon: 'icon-192.png' });
    s.known.push(r.tag);
  }
  s.known = s.known.filter((tag) => releases.some((r) => r.tag === tag));
  return news.map((r) => r.tag);
});

// ---------- in the page ----------

// closed: the browser also checks while the page is closed. install: shows the browser's question to install the page.
export const alerts = { supported: false, on: false, asked: true, blocked: false, closed: false, install: null };
let registration = null;

async function refresh() {
  const s = await load();
  alerts.blocked = Notification.permission === 'denied';
  alerts.on = s.on && Notification.permission === 'granted';
  alerts.asked = s.asked;
  alerts.closed = false;
  if (!alerts.on) return;
  registration ||= await navigator.serviceWorker.register('sw.js', { type: 'module', updateViaCache: 'none' });
  await navigator.serviceWorker.ready;
  try {
    // Only allowed for an installed page. The browser decides how often it really checks.
    await registration.periodicSync.register(SYNC, { minInterval: 6 * 3600000 });
    alerts.closed = true;
  } catch {
    // Checks go on while the page is open.
  }
}

export async function startAlerts(onchange) {
  if (!window.Notification || !navigator.serviceWorker || !window.caches || !navigator.locks) return;
  alerts.supported = true;
  await refresh();
  if ('periodicSync' in ServiceWorkerRegistration.prototype) {
    addEventListener('beforeinstallprompt', (e) => {
      e.preventDefault();
      alerts.install = async () => {
        await e.prompt();
        alerts.install = null;
        onchange();
      };
      onchange();
    });
    addEventListener('appinstalled', async () => {
      await refresh();
      onchange();
    });
  }
}

export async function turnOn(releases) {
  const allowed = (await Notification.requestPermission()) === 'granted';
  await change((s) => {
    s.asked = true;
    s.on = allowed;
    // A release of the last day may still be waiting for its files.
    s.since = new Date(Date.now() - 86400000).toISOString();
    s.known = releases.filter((r) => r.valid).map((r) => r.tag);
  });
  await refresh();
  if (alerts.on) await registration.showNotification('Notifications are on', { body: 'You get one for each new ROM, kernel and firmware release.', tag: 'on', icon: 'icon-192.png' });
}

export async function turnOff() {
  await change((s) => {
    s.asked = true;
    s.on = false;
  });
  await registration?.periodicSync?.unregister(SYNC).catch(() => {});
  await refresh();
}

// Nothing is announced to someone who is looking at the page: it shows its own notice.
export async function releasesChecked(releases) {
  if (!alerts.on) return;
  if (!document.hidden && document.hasFocus()) await markSeen(releases);
  else await announce(registration, releases);
}
