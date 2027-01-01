// Small packages for the tests.

import zlib from 'node:zlib';
import crypto from 'node:crypto';

export const B = 4096;
export const block = (n) => Buffer.alloc(B, n);
export const sha = (d) => crypto.createHash('sha256').update(d).digest('hex');

export function sparse(total, chunks) {
  const head = Buffer.alloc(28);
  [[0, 0xed26ff3a], [12, B], [16, total], [20, chunks.length]].forEach(([at, v]) => head.writeUInt32LE(v, at));
  [[4, 1], [8, 28], [10, 12]].forEach(([at, v]) => head.writeUInt16LE(v, at));
  return Buffer.concat([head, ...chunks.map(([type, blocks, data = Buffer.alloc(0)]) => {
    const c = Buffer.alloc(12);
    c.writeUInt16LE(type, 0);
    c.writeUInt32LE(blocks, 4);
    c.writeUInt32LE(12 + data.length, 8);
    return Buffer.concat([c, data]);
  })]);
}

export function zip(files) {
  const parts = [], list = [];
  let at = 0;
  for (const [name, data] of Object.entries(files)) {
    const packed = zlib.deflateRawSync(data, { level: 1 }), head = Buffer.alloc(30), entry = Buffer.alloc(46);
    head.writeUInt32LE(0x04034b50, 0);
    head.writeUInt16LE(name.length, 26);
    entry.writeUInt32LE(0x02014b50, 0);
    entry.writeUInt16LE(8, 10);
    entry.writeUInt32LE(packed.length, 20);
    entry.writeUInt32LE(data.length, 24);
    entry.writeUInt16LE(name.length, 28);
    entry.writeUInt32LE(at, 42);
    parts.push(head, Buffer.from(name), packed);
    list.push(entry, Buffer.from(name));
    at += 30 + name.length + packed.length;
  }
  const dir = Buffer.concat(list), end = Buffer.alloc(22);
  end.writeUInt32LE(0x06054b50, 0);
  end.writeUInt32LE(dir.length, 12);
  end.writeUInt32LE(at, 16);
  return new Blob([...parts, dir, end]);
}

export const INFO = 'version 1\nflash boot\nflash --apply-vbmeta vbmeta\nreboot fastboot\nupdate-super\nflash system\nif-wipe erase userdata\n';
export const system = sparse(2, [[0xcac1, 2, Buffer.concat([block(1), block(2)])]]);
export const rom = {
  'android-info.txt': Buffer.from('require board=nezha\n'), 'fastboot-info.txt': Buffer.from(INFO), 'boot.img': block(3), 'vbmeta.img': block(4),
  'system.img': system, 'super_empty.img': block(5),
};
