import test from 'node:test';
import assert from 'node:assert/strict';
import crypto from 'node:crypto';
import { createKey } from '../adbkey.js';
import { openPhone } from '../phone.js';
import { fakeAdb } from './fake.js';

const key = await createKey();
const quiet = () => {};
const open = (options) => openPhone(fakeAdb({ mode: 'sideload', ...options }), key, () => assert.fail('asked'), quiet);

test('recovery gets the ZIP exactly as it is', async () => {
  for (const size of [1, 65536, 65537, 5 * 1024 * 1024 + 7]) {
    const zip = crypto.randomBytes(size), got = [];
    let last = 0;
    const phone = await open({ onZip: (d) => got.push(d) });
    assert.equal(phone.info.mode, 'sideload');
    await phone.io.sideload(new Blob([zip]), (part) => (last = part));
    assert.equal(got.length, 2);
    for (const g of got) assert.ok(zip.equals(g), 'size ' + size);
    assert.equal(last, 1);
  }
});

test('a failure in recovery is reported', async () => {
  const phone = await open({ result: 'FAILFAIL' });
  await assert.rejects(phone.io.sideload(new Blob(['zip']), quiet), { kind: 'refused' });
});

test('a disconnect ends the transfer', async () => {
  const device = fakeAdb({ mode: 'sideload', onZip: () => device.unplug() });
  const phone = await openPhone(device, key, quiet, quiet);
  await assert.rejects(phone.io.sideload(new Blob(['zip']), quiet), { kind: 'gone' });
});
