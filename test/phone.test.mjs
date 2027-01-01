import test from 'node:test';
import assert from 'node:assert/strict';
import crypto from 'node:crypto';
import { createKey, publicKey, signToken } from '../adbkey.js';
import { openPhone, restartPhone } from '../phone.js';
import { newerBuild, romBuildOf, romName } from '../builds.js';
import { fakeAdb, fakeFastboot } from './fake.js';

const key = await createKey();
const quiet = () => {};

test('the signature and the public key are the ones adb uses', () => {
  const token = crypto.randomBytes(20);
  const pub = crypto.createPublicKey({ key: { kty: 'RSA', n: key.n, e: key.e }, format: 'jwk' });
  const block = crypto.publicDecrypt(pub, signToken(key, token));
  assert.deepEqual(block.subarray(-20), token);
  assert.equal(block.length, 35);

  const raw = Buffer.from(publicKey(key, 'name').split(' ')[0], 'base64');
  const big = (b) => BigInt('0x' + Buffer.from(b).reverse().toString('hex'));
  const n = big(raw.subarray(8, 264));
  assert.equal(raw.length, 524);
  assert.equal(raw.readUInt32LE(0), 64);
  assert.equal(n, BigInt('0x' + Buffer.from(key.n, 'base64url').toString('hex')));
  assert.equal((n * BigInt(raw.readUInt32LE(4))) % (1n << 32n), (1n << 32n) - 1n);
  assert.equal(big(raw.subarray(264, 520)), (1n << 4096n) % n);
  assert.equal(raw.readUInt32LE(520), 65537);
});

test('a phone that knows the key', async () => {
  const phone = await openPhone(fakeAdb({ knows: true }), key, () => assert.fail('asked'), quiet);
  assert.equal(phone.info.mode, 'android');
  assert.equal(romName(phone.info), 'LineageOS 24.0 · 2027-01-01');
  assert.deepEqual({ ...phone.info, romVersion: '' }, {
    mode: 'android', serial: 'TEST', slot: 'a', unlocked: 'yes', os: 'lineage', romVersion: '', romBuild: '20270101', hyperosVersion: '', kernel: '6.12.92-android16',
    securityPatch: '2026-12-01', region: 'CN', root: false, gapps: true, battery: '80', anti: '',
  });
});

test('a phone that asks first', async () => {
  let asked = 0;
  await openPhone(fakeAdb({ knows: false }), key, () => asked++, quiet);
  assert.equal(asked, 1);
});

test('restart from Android', async () => {
  const device = fakeAdb({ knows: true });
  await restartPhone(await openPhone(device, key, quiet, quiet), 'bootloader', quiet);
  assert.ok(device.services.includes('shell:svc power reboot bootloader 2>&1'));
  assert.ok(!device.services.some((s) => s.startsWith('reboot:')));
});

test('restart that Android refuses falls back to adb reboot', async () => {
  const device = fakeAdb({ knows: true, refuses: true });
  await restartPhone(await openPhone(device, key, quiet, quiet), 'recovery', quiet);
  assert.equal(device.services.at(-1), 'reboot:recovery');
});

test('fastboot', async () => {
  const device = fakeFastboot();
  const phone = await openPhone(device, key, quiet, quiet);
  assert.equal(phone.info.mode, 'bootloader');
  assert.equal(phone.info.slot, 'a');
  await restartPhone(phone, 'fastbootd', quiet);
  assert.equal(device.commands.at(-1), 'reboot-fastboot');
});

test('another model and a stuck phone are reported', async () => {
  await assert.rejects(openPhone(fakeFastboot({ product: 'other' }), key, quiet, quiet), { kind: 'model' });
  await assert.rejects(openPhone(fakeFastboot({ stuck: true }), key, quiet, quiet), { kind: 'silent' });
});

test('ROM names', () => {
  assert.equal(romName({ os: 'lineage', romVersion: '24.0-20261228-UNOFFICIAL-V2-nezha' }), 'LineageOS 24.0 · 2026-12-28 V2');
  assert.equal(romName({ os: 'hyperos', hyperosVersion: 'OS4.0' }), 'HyperOS OS4.0');
  assert.equal(romBuildOf('24.0-20261228-UNOFFICIAL-V2-nezha'), '20261228-V2');
  assert.ok(newerBuild('20261228-V10', '20261228-V2') && newerBuild('20270101', '20261228-V2') && !newerBuild('20261228', '20261228-V2') && !newerBuild('20261228', '20261228'));
});
