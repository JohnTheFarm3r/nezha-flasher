// What the page remembers in this browser.

const read = (name, fallback) => {
  try {
    return JSON.parse(localStorage.getItem(name)) ?? fallback;
  } catch {
    return fallback;
  }
};
const write = (name, value) => localStorage.setItem(name, JSON.stringify(value));

export const settings = {
  checkOnStart: true, gappsSource: 'latest', gappsFile: '', expert: false, extraZip: '', ...read('settings', {}),
};
export const saveSettings = () => write('settings', settings);

// Written before the first partition is changed and removed after success.
export const pendingFlash = {
  get: () => read('pending', null),
  set: (serial, what) => write('pending', { serial, what, date: new Date().toLocaleDateString('sv') }),
  clear: () => localStorage.removeItem('pending'),
  of: (serial) => {
    const p = read('pending', null);
    return p && p.serial.toLowerCase() === serial.toLowerCase() ? p : null;
  },
};

// Kernel release this page installed on a phone. The kernel version alone cannot tell releases apart.
export const installedKernel = {
  get: (serial) => read('kernels', {})[serial] || null,
  set: (serial, k) => write('kernels', { ...read('kernels', {}), [serial]: k }),
  forget: (serial) => {
    const all = read('kernels', {});
    delete all[serial];
    write('kernels', all);
  },
};

export function kernelInstalled(r, d) {
  const k = installedKernel.get(d.serial);
  return !!k && !!d.kernel && k.tag === r.tag && k.uname === d.kernel && k.romBuild === d.romBuild;
}

// Only claims what can be known. A kernel older than the ROM is not an update, the ROM brings its own.
export function kernelUpdate(r, d) {
  return !kernelInstalled(r, d) && !!d.kernel && r.build !== d.kernel && r.version.replaceAll('-', '') >= d.romBuild.slice(0, 8) &&
    (!r.requiresRom || r.requiresRom === d.romBuild);
}

// What the update notice knows from earlier visits.
export const notice = { since: '', shown: [], serial: '', romBuild: '', kernel: '', ...read('notice', {}) };
export const saveNotice = () => write('notice', notice);
