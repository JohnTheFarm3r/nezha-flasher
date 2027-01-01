// Finds phones over WebUSB and keeps the one in use open.

import { findInterface } from './usb.js';
import { MODES, noPhone, openPhone, restartPhone } from './phone.js';
import { JobError } from './job.js';

const NO_ANSWER = 'The phone is connected but does not answer. Unplug the cable and plug it in again.';
const BUSY = 'The phone is in use by another browser tab or program. Close other tabs with this page, the flasher and other Android tools, and stop adb. Then unplug the cable and plug it in again.';
const CONNECT = 'If the page does not find the phone after the restart, click Connect phone. The browser asks once for each mode.';
const AUTOMATIC = 'The page connects to the phone by itself after the restart.';
const PATIENCE = 30000;  // before Connect phone is offered for a mode that was allowed before
const NOT_FOUND = ' Click Connect phone and choose it. If it is not in the list, unplug the cable and plug it in again. On Windows, also check its driver.';

const wait = (ms) => new Promise((done) => setTimeout(done, ms));
const same = (a, b) => !a || !b || a.toLowerCase() === b.toLowerCase();

export class Phones {
  // allowed: the modes of a phone that the browser was allowed to use, get(serial) and add(serial, mode).
  constructor({ usb, key, log, onChange, allowed = { get: () => [], add() {} } }) {
    Object.assign(this, { usb, key, log, onChange, allowed, phone: null, opening: false, unauthorized: '', problem: '', locked: '', devices: [], looked: false });
    this.listeners = new Set();
  }

  get info() {
    return this.phone?.info || { ...noPhone(), mode: this.unauthorized ? 'unauthorized' : '', serial: this.unauthorized };
  }

  changed() {
    for (const l of [...this.listeners]) l();
    this.onChange();
  }

  async start() {
    this.usb.addEventListener('connect', (e) => this.open(e.device));
    this.usb.addEventListener('disconnect', (e) => {
      this.devices = this.devices.filter((d) => d !== e.device);
      if (this.phone?.device === e.device) {
        this.log('Phone disconnected');
        this.phone = null;
      }
      this.problem = '';
      this.changed();
    });
    await this.scan();
    this.looked = true;
    this.changed();
  }

  // Opens the first phone the browser may use.
  async scan() {
    const devices = (await this.usb.getDevices()).filter(findInterface);
    this.devices = devices;
    for (const d of devices) if (!this.phone && same(this.locked, d.serialNumber)) await this.open(d);
  }

  // Needs a click: the browser shows its list of phones.
  async request(filters) {
    try {
      await this.open(await this.usb.requestDevice({ filters }));
    } catch (e) {
      if (e.name === 'NotFoundError') return;  // the list was closed
      this.problem = e.message;
      this.changed();
    }
  }

  async open(device) {
    if (!findInterface(device)) return;
    if (!this.devices.includes(device)) this.devices = [...this.devices, device];
    if (this.opening || this.phone || !same(this.locked, device.serialNumber)) return this.changed();
    this.opening = true;
    this.problem = '';
    this.onOpening?.();
    this.changed();
    try {
      // Right after a restart, Windows can need a moment before the phone can be opened.
      for (let attempt = 1; ; attempt++) {
        try {
          this.phone = await openPhone(device, await this.key(), () => {
            this.unauthorized = device.serialNumber || '?';
            this.changed();
          }, () => {});
          break;
        } catch (e) {
          if (e.kind !== 'busy' || attempt === 4) throw e;
          await wait(800);
        }
      }
      const i = this.phone.info;
      this.allowed.add(i.serial, i.mode);
      this.log(`Phone: ${i.serial}, ${MODES[i.mode]}, slot ${i.slot}, rom ${i.romVersion}, kernel ${i.kernel}, patch ${i.securityPatch}, region ${i.region}, os ${i.os || 'unknown'}, ` +
        `unlocked ${i.unlocked}, root ${i.root}, gapps ${i.gapps}${i.anti && ', anti ' + i.anti}`);
    } catch (e) {
      this.log(`Phone not opened. ${e.kind || e.name}: ${e.message}`);
      this.silent = e.kind === 'silent';
      if (e.kind !== 'gone') this.problem = e.kind === 'busy' ? BUSY : e.kind === 'silent' ? NO_ANSWER : e.message;
    }
    this.opening = false;
    this.unauthorized = '';
    this.changed();
  }

  // Lets go of the phone, so that it can restart or another tab can use it.
  async drop() {
    const { phone } = this;
    this.phone = null;
    await phone?.io.close();
    this.changed();
  }

  async select(device) {
    await this.drop();
    await this.open(device);
  }

  // While a job runs, no other phone is used.
  lock(serial) {
    this.locked = serial;
  }

  // Waits until the phone is connected in one of the modes. The phone that restarted was dropped before.
  async waitFor(job, modes, { seconds, problem, resend, hint = '' }) {
    const found = () => (this.phone && modes.includes(this.phone.info.mode) ? this.phone : null);
    const start = Date.now();
    let elsewhere = 0, resent = false, late = false, stopped = false, lastScan = Date.now();
    // Recovery and its sideload are one device for the browser.
    const before = this.allowed.get(this.locked || this.lastSerial || ''), one = (m) => (m === 'sideload' ? 'recovery' : m);
    const known = modes.some((m) => before.some((b) => one(b) === one(m)));
    const usual = () => {
      job.automatic = known && Date.now() - start < PATIENCE;
      return [hint, job.automatic ? AUTOMATIC : CONNECT].filter(Boolean).join(' ');
    };
    job.waiting = true;
    job.setHint(usual());
    try {
      while (!found()) {
        job.check();
        if (stopped) throw new JobError(problem);
        await new Promise((next) => {
          const done = () => {
            clearTimeout(timer);
            this.listeners.delete(done);
            next();
          };
          const timer = setTimeout(done, 1000);
          this.listeners.add(done);
        });
        if (found()) break;
        if (!this.phone && !this.opening && Date.now() - lastScan > 8000) {
          lastScan = Date.now();
          await this.scan();
        }
        // In sideload the phone restarts only after Cancel is tapped on it.
        const mode = this.phone?.info.mode;
        elsewhere = mode && mode !== 'sideload' ? elsewhere || Date.now() : 0;
        if (resend && !resent && elsewhere && Date.now() - elsewhere > 15000) {
          job.log(`The phone is still in ${MODES[mode]}. Restarting it again`);
          resent = true;
          const again = this.phone;
          await resend(again);
          if (this.phone === again) await this.drop();
        }
        if (this.problem) job.setHint(this.problem, true);
        else if (this.unauthorized) job.setHint('Allow USB debugging on the phone.');
        else job.setHint(usual());
        if (!late && Date.now() - start > seconds * 1000) {
          late = true;
          job.ask(problem + NOT_FOUND, ['Stop']).then(() => (stopped = true));
        }
      }
      const { mode, slot } = this.phone.info;
      job.log(`Connected: ${MODES[mode]}${slot ? ', slot ' + slot : ''} [${((Date.now() - start) / 1000).toFixed(3)}s]`);
      return this.phone;
    } finally {
      job.waiting = false;
      job.automatic = false;
      job.prompt = '';
      job.choices = [];
      job.setHint('');
    }
  }

  async restart(job, target, { seconds = 120, problem = `The phone did not reach ${MODES[target]}.`, modes = [target], hint } = {}) {
    const again = async (phone) => {
      // Fastboot has no restart into sideload.
      if (target === 'sideload' && phone.info.mode !== 'recovery') return;
      await restartPhone(phone, target, (l) => job.log(l));
    };
    this.lastSerial = this.phone.info.serial;
    await again(this.phone);
    await this.drop();
    return this.waitFor(job, modes, { seconds, problem, resend: again, hint });
  }
}
