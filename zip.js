// Reads single files out of a ZIP without unpacking it.

async function view(blob, from, to) {
  return new DataView(await blob.slice(from, to).arrayBuffer());
}

export async function readZip(blob) {
  const tail = await view(blob, Math.max(0, blob.size - 65557), blob.size);
  let end = tail.byteLength - 22;
  while (end >= 0 && tail.getUint32(end, true) !== 0x06054b50) end--;
  if (end < 0) throw new Error('The package cannot be read.');
  let size = tail.getUint32(end + 12, true), offset = tail.getUint32(end + 16, true);
  if (offset === 0xffffffff || size === 0xffffffff) {
    if (end < 20 || tail.getUint32(end - 20, true) !== 0x07064b50) throw new Error('The package cannot be read.');
    const at = Number(tail.getBigUint64(end - 20 + 8, true));
    const big = await view(blob, at, at + 56);
    size = Number(big.getBigUint64(40, true));
    offset = Number(big.getBigUint64(48, true));
  }
  const list = await view(blob, offset, offset + size);
  const entries = new Map();
  for (let p = 0; p + 46 <= list.byteLength && list.getUint32(p, true) === 0x02014b50;) {
    const nameLength = list.getUint16(p + 28, true), extraLength = list.getUint16(p + 30, true);
    const entry = { method: list.getUint16(p + 10, true), crc: list.getUint32(p + 16, true), packed: list.getUint32(p + 20, true), size: list.getUint32(p + 24, true), offset: list.getUint32(p + 42, true) };
    const name = new TextDecoder().decode(new Uint8Array(list.buffer, p + 46, nameLength));
    for (let e = p + 46 + nameLength, stop = e + extraLength; e + 4 <= stop; e += 4 + list.getUint16(e + 2, true)) {
      if (list.getUint16(e, true) !== 1) continue;
      let q = e + 4;
      for (const field of ['size', 'packed', 'offset'])
        if (entry[field] === 0xffffffff) {
          entry[field] = Number(list.getBigUint64(q, true));
          q += 8;
        }
    }
    entries.set(name, entry);
    p += 46 + nameLength + extraLength + list.getUint16(p + 32, true);
  }
  return {
    has: (name) => entries.has(name),
    size: (name) => entries.get(name).size,
    async stream(name) {
      const e = entries.get(name);
      if (!e) throw new Error(`The package has no ${name}.`);
      const head = await view(blob, e.offset, e.offset + 30);
      const start = e.offset + 30 + head.getUint16(26, true) + head.getUint16(28, true);
      const data = blob.slice(start, start + e.packed).stream();
      if (e.method === 0) return data;
      if (e.method !== 8) throw new Error(`${name} is packed in an unknown way.`);
      return data.pipeThrough(new DecompressionStream('deflate-raw'));
    },
    async text(name) {
      return new Response(await this.stream(name)).text();
    },
  };
}

// Hands out exactly as many bytes as asked for.
export class ByteReader {
  constructor(stream) {
    this.reader = stream.getReader();
    this.chunk = new Uint8Array(0);
    this.position = 0;
  }

  async into(target) {
    for (let done = 0; done < target.length;) {
      if (this.chunk.length === 0) {
        const r = await this.reader.read();
        if (r.done) throw new Error('An image in the package ends early.');
        this.chunk = r.value;
        continue;
      }
      const n = Math.min(this.chunk.length, target.length - done);
      target.set(this.chunk.subarray(0, n), done);
      this.chunk = this.chunk.subarray(n);
      done += n;
    }
    this.position += target.length;
    return target;
  }

  take(size) {
    return this.into(new Uint8Array(size));
  }
}

// One ZIP around files that stay where they are. files: { name, size, crc, data }, stored without compression.
export function storedZip(files) {
  const parts = [], list = [], now = new Date();
  const time = (now.getHours() << 11) | (now.getMinutes() << 5) | (now.getSeconds() >> 1);
  const date = ((now.getFullYear() - 1980) << 9) | ((now.getMonth() + 1) << 5) | now.getDate();
  let at = 0;
  const header = (size, fill) => {
    const v = new DataView(new ArrayBuffer(size));
    fill(v, (o, n) => v.setUint16(o, n, true), (o, n) => v.setUint32(o, n, true), (o, n) => v.setBigUint64(o, BigInt(n), true));
    return v.buffer;
  };
  for (const f of files) {
    const name = new TextEncoder().encode(f.name);
    const common = (o, u16, u32) => {
      u16(o, 45);
      u16(o + 2, 0x800);
      u16(o + 6, time);
      u16(o + 8, date);
      u32(o + 10, f.crc);
      u32(o + 14, 0xffffffff);
      u32(o + 18, 0xffffffff);
      u16(o + 22, name.length);
    };
    parts.push(header(30, (v, u16, u32) => {
      u32(0, 0x04034b50);
      common(4, u16, u32);
      u16(28, 20);
    }), name, header(20, (v, u16, u32, u64) => {
      u16(0, 1);
      u16(2, 16);
      u64(4, f.size);
      u64(12, f.size);
    }), f.data);
    const offset = at;
    list.push(header(46, (v, u16, u32) => {
      u32(0, 0x02014b50);
      u16(4, 45);
      common(6, u16, u32);
      u16(30, 28);
      u32(42, 0xffffffff);
    }), name, header(28, (v, u16, u32, u64) => {
      u16(0, 1);
      u16(2, 24);
      u64(4, f.size);
      u64(12, f.size);
      u64(20, offset);
    }));
    at += 50 + name.length + f.size;
  }
  const size = new Blob(list).size;
  return new Blob([...parts, ...list, header(98, (v, u16, u32, u64) => {
    u32(0, 0x06064b50);
    u64(4, 44);
    u16(12, 45);
    u16(14, 45);
    u64(24, files.length);
    u64(32, files.length);
    u64(40, size);
    u64(48, at);
    u32(56, 0x07064b50);
    u64(64, at + size);
    u32(72, 1);
    u32(76, 0x06054b50);
    u16(84, 0xffff);
    u16(86, 0xffff);
    u32(88, 0xffffffff);
    u32(92, 0xffffffff);
  })], { type: 'application/zip' });
}
