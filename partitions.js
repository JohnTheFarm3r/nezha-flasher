// Every partition this page may write. Nothing outside these lists is ever flashed.

export const PRODUCT = 'nezha';

// Written in the bootloader, to the current slot, in this order.
export const BOOT = ['vbmeta', 'vbmeta_system', 'boot', 'init_boot', 'vendor_boot', 'dtbo', 'recovery', 'pvmfw', 'vendor_kernel_boot'];

// Written in fastbootd, to the current slot.
export const LOGICAL = ['system', 'system_ext', 'product', 'vendor', 'odm', 'system_dlkm', 'vendor_dlkm', 'odm_dlkm'];

// Firmware images, flash order and exact sizes of OS4.0.4.0.XPACNXM. Each is flashed as <partition>_ab.
export const FIRMWARE = new Map(Object.entries({
  abl: 335872, xbl: 1186784, xbl_config: 393256, multiimgqti: 12088, multiimgoem: 32768, tme_seq_patch: 4864, tme_fw: 207936, tme_config: 43760,
  xbl_ac_config: 44388, uefi: 2793272, aop: 421652, aop_config: 28568, tz: 4229516, hyp: 1531512, modem: 167772160, modemfirmware: 176959488,
  bluetooth: 8388608, dsp: 77594624, keymaster: 3363272, spuservice: 90568, devcfg: 57192, qupfw: 64720, uefisecapp: 201160, imagefv: 6299648,
  shrm: 183072, cpucp: 454284, idmanager: 65992, featenabler: 105440, xbl_ramdump: 896920, cpucp_dtb: 12088, soccp: 8388608, soccp_debug: 72480,
  soccp_dcd: 20328, pdp: 376696, pdp_cdb: 12088, tz_ac_config: 64868, hyp_ac_config: 77156, dcp: 8388608, tz_qti_config: 138596,
  secretkeeper: 1053128, 'vm-bootsys': 33018052, qtvm_dtbo: 5242880, pvmfw: 1048576, countrycode: 1048576,
}));

// modemfirmware has two variants: OS4.0.4.0 Chinese and OS4.0.8.0 Global.
const MODEM = { cn: 176959488, global: 177156096 };

export function firmwareSizeOk(partition, variant, size) {
  if (partition === 'modemfirmware') return Object.hasOwn(MODEM, variant) && size === MODEM[variant];
  return !variant && FIRMWARE.get(partition) === size;
}

// Partitions unique to each phone. Backup only.
export const DEVICE_DATA = ['persist', 'modemst1', 'modemst2', 'fsg', 'fsc'];
