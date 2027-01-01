import { PhoneError, UsbLink } from './usb.js';
import { Adb } from './adb.js';
import { Fastboot } from './fastboot.js';
import { PRODUCT } from './partitions.js';
import { romBuildOf } from './builds.js';

export const MODES = { android: 'Android', recovery: 'Recovery', sideload: 'Sideload', bootloader: 'Bootloader', fastbootd: 'FastbootD' };

// mode is '', 'unauthorized' or one of MODES. os is 'lineage', 'hyperos' or '' when it cannot be read.
export const noPhone = () => ({
  mode: '', serial: '', slot: '', unlocked: '', os: '', romVersion: '', romBuild: '', hyperosVersion: '', kernel: '', securityPatch: '', region: '',
  root: false, gapps: false, battery: '', anti: '',
});

const PROPERTIES = 'getprop ro.boot.slot_suffix; getprop ro.lineage.version; uname -r; getprop ro.build.version.security_patch; getprop ro.boot.hwc; getprop ro.boot.verifiedbootstate; command -v su || echo; getprop ro.mi.os.version.name; getprop ro.build.display.id';

// Recovery does not always offer a shell. The phone can be used without these details.
async function properties(io, mode) {
  try {
    return await io.shell(PROPERTIES);
  } catch (e) {
    if (mode === 'recovery' && e.kind === 'refused') return '';
    throw e;
  }
}

const notOurs = () => new PhoneError('model', 'This phone is not a Xiaomi 17 Ultra.');

// Opens a USB device and reads what it is. Nothing is changed on the phone.
export async function openPhone(device, key, onAuthorize, log) {
  const link = new UsbLink(device);
  await link.open();
  try {
    const info = { ...noPhone(), serial: device.serialNumber || '' };
    if (link.kind === 'fastboot') {
      const io = new Fastboot(link);
      if ((await io.getvar('product')) !== PRODUCT) throw notOurs();
      info.mode = (await io.getvar('is-userspace')) === 'yes' ? 'fastbootd' : 'bootloader';
      info.slot = await io.getvar('current-slot');
      info.unlocked = await io.getvar('unlocked');
      if (info.mode === 'bootloader') info.anti = await io.getvar('anti');
      return { device, io, info };
    }
    const io = await new Adb(link).connect(key, onAuthorize);
    if (io.properties['ro.product.device'] !== PRODUCT && io.properties['ro.product.name'] !== PRODUCT) throw notOurs();
    info.mode = io.mode === 'device' ? 'android' : io.mode;
    if (!MODES[info.mode]) throw new PhoneError('unsupported', `The phone is in an unknown mode (${io.mode}).`);
    if (info.mode !== 'sideload') {
      const v = (await properties(io, info.mode)).split('\n').map((l) => l.trim()).concat(Array(9).fill(''));
      Object.assign(info, {
        slot: v[0].replace('_', ''), romVersion: v[1], romBuild: romBuildOf(v[1]), kernel: v[2], securityPatch: v[3], region: v[4],
        unlocked: { orange: 'yes', green: 'no' }[v[5]] || '', root: !!v[6], hyperosVersion: v[7],
      });
      // Lineage sets ro.lineage.version in Android and its recovery, HyperOS sets ro.mi.os.version.name.
      if (v[1] || /lineage/i.test(v[8])) info.os = 'lineage';
      else if (v[7] || info.mode === 'android') info.os = 'hyperos';
      if (info.mode === 'android') {
        info.battery = (await io.shell('dumpsys battery | grep -m1 level')).match(/\d+/)?.[0] || '';
        info.gapps = (await io.shell('pm path com.google.android.gms')).includes('package:');
      }
    }
    return { device, io, info };
  } catch (e) {
    await link.close();
    throw e;
  } finally {
    log(`USB device opened: ${link.kind}`);
  }
}

const ADB_TARGET = { android: '', recovery: 'recovery', bootloader: 'bootloader', fastbootd: 'fastboot', sideload: 'sideload' };
const FASTBOOT_COMMAND = { android: 'reboot', recovery: 'reboot-recovery', bootloader: 'reboot-bootloader', fastbootd: 'reboot-fastboot' };

// The connection ends while the phone answers, so losing it means the restart began.
async function untilGone(action) {
  try {
    return { text: await action() };
  } catch (e) {
    if (e.kind === 'gone' || e.name === 'NetworkError' || e.name === 'NotFoundError' || e.name === 'AbortError') return { gone: true, text: '' };
    throw e;
  }
}

export async function restartPhone(phone, target, log) {
  const { io, info } = phone;
  if (info.mode === 'bootloader' || info.mode === 'fastbootd') {
    if (target === 'sideload') throw new PhoneError('order', 'Restart to recovery first.');
    log('fastboot ' + FASTBOOT_COMMAND[target]);
    await untilGone(() => io.command(FASTBOOT_COMMAND[target]));
    return;
  }
  const name = ADB_TARGET[target];
  // Android first gets the chance to close apps and shut down cleanly, like from the power menu. It does not allow that
  // for every target.
  if (info.mode === 'android' && target !== 'sideload') {
    const command = ('svc power reboot ' + name).trim();
    log('adb shell ' + command);
    const r = await untilGone(() => io.shell(command + ' 2>&1'));
    if (r.gone) return;
    const refused = /Failed to reboot|Exception|ecurity|usage/.test(r.text);
    for (let i = 0; i < 15 && !refused; i++) {
      const state = await untilGone(() => io.shell('getprop sys.shutdown.requested'));
      if (state.gone || state.text) return log('Android is shutting down');
      await new Promise((done) => setTimeout(done, 1000));
    }
    log((refused ? `Android does not allow a clean restart to ${name || 'Android'} over USB.` : 'The phone did not start shutting down.') +
      ` This is not a failure: it now restarts with adb reboot${name && ' ' + name} instead.`);
  }
  log(('adb reboot ' + name).trim());
  await untilGone(() => io.service('reboot:' + name));
}
