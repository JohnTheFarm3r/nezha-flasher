import test from 'node:test';
import assert from 'node:assert/strict';
import { splitImage } from '../sparse.js';
import { readPlan } from '../flash.js';
import { B, INFO, block, sparse } from './images.js';

// Writes a transfer the way the phone does.
function apply(disk, piece) {
  const d = Buffer.from(piece);
  let at = 28, b = 0;
  for (let i = 0; i < d.readUInt32LE(20); i++) {
    const type = d.readUInt16LE(at), n = d.readUInt32LE(at + 4), size = d.readUInt32LE(at + 8);
    if (type === 0xcac1) d.copy(disk, b * B, at + 12, at + size);
    if (type === 0xcac2) disk.fill(d.subarray(at + 12, at + 16), b * B, (b + n) * B);
    b += n;
    at += size;
  }
  assert.equal(at, d.length);
  assert.equal(b * B, disk.length);
}

test('a sparse image survives being split', async () => {
  const data = Buffer.concat([1, 2, 3, 4, 5, 6, 7].map(block));
  const image = sparse(20, [[0xcac1, 7, data], [0xcac2, 4, Buffer.from([9, 8, 7, 6])], [0xcac3, 5], [0xcac1, 4, data.subarray(0, 4 * B)]]);
  for (const limit of [B + 128, 3 * B, 1 << 20]) {
    const disk = Buffer.alloc(20 * B), r = await splitImage(new Blob([image]).stream(), image.length, limit);
    assert.equal(r.size, 20 * B);
    for await (const piece of r.pieces) {
      assert.ok(piece.length <= limit);
      apply(disk, piece);
    }
    const expected = Buffer.concat([data, Buffer.alloc(4 * B, Buffer.from([9, 8, 7, 6])), Buffer.alloc(5 * B), data.subarray(0, 4 * B)]);
    assert.ok(disk.equals(expected), 'limit ' + limit);
  }
});

test('a damaged image is refused', async () => {
  const image = sparse(5, [[0xcac1, 1, block(1)]]);
  await assert.rejects(splitImage(new Blob([image]).stream(), image.length, B));
  await assert.rejects(async () => { for await (const _ of (await splitImage(new Blob([image]).stream(), image.length, 1 << 20)).pieces); });
});

test('only known steps are accepted', () => {
  assert.deepEqual(readPlan(INFO), { boot: ['boot', 'vbmeta'], logical: ['system'] });
  for (const bad of ['flash abl', 'flash persist', 'erase userdata', 'flash --force system', 'flash boot']) assert.throws(() => readPlan(INFO + bad));
});
