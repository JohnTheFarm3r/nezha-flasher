// Checks for releases while the page is closed, and opens the page when a notification is clicked. It keeps no files.

import { announce } from './alerts.js';
import { fetchReleases } from './releases.js';

const pages = () => self.clients.matchAll({ type: 'window', includeUncontrolled: true });

self.addEventListener('install', () => self.skipWaiting());
self.addEventListener('activate', (e) => e.waitUntil(self.clients.claim()));

self.addEventListener('periodicsync', (e) => e.waitUntil((async () => {
  // An open page checks itself.
  if (!(await pages()).length) await announce(self.registration, await fetchReleases());
})()));

self.addEventListener('notificationclick', (e) => {
  e.notification.close();
  e.waitUntil((async () => {
    const [page] = await pages();
    await (page ? page.focus() : self.clients.openWindow('./'));
  })());
});
