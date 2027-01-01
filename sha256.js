// SHA-256 and CRC-32 of data that arrives in pieces. The browser's own SHA-256 needs everything at once.

const K = new Int32Array(64);
const START = new Int32Array(8);
for (let n = 2, i = 0; i < 64; n++) {
  let prime = true;
  for (let d = 2; d * d <= n; d++) if (n % d === 0) prime = false;
  if (!prime) continue;
  const part = (x) => Math.floor((x - Math.floor(x)) * 4294967296);
  if (i < 8) START[i] = part(Math.sqrt(n));
  K[i++] = part(Math.cbrt(n));
}

export class Sha256 {
  constructor() {
    this.h = START.slice();
    this.w = new Int32Array(64);
    this.rest = new Uint8Array(64);
    this.used = 0;
    this.length = 0;
  }

  update(data) {
    this.length += data.length;
    let at = 0;
    if (this.used) {
      at = Math.min(64 - this.used, data.length);
      this.rest.set(data.subarray(0, at), this.used);
      this.used += at;
      if (this.used < 64) return this;
      this.blocks(this.rest, 0, 64);
      this.used = 0;
    }
    const end = at + ((data.length - at) & ~63);
    this.blocks(data, at, end);
    this.rest.set(data.subarray(end));
    this.used = data.length - end;
    return this;
  }

  blocks(d, at, end) {
    const { h, w } = this;
    let [a, b, c, e, f, g, i, j] = [h[0], h[1], h[2], h[4], h[5], h[6], h[7], h[3]];
    for (; at < end; at += 64) {
      for (let t = 0, p = at; t < 16; t++, p += 4) w[t] = (d[p] << 24) | (d[p + 1] << 16) | (d[p + 2] << 8) | d[p + 3];
      for (let t = 16; t < 64; t++) {
        const x = w[t - 15], y = w[t - 2];
        w[t] = (w[t - 16] + w[t - 7] + (((x >>> 7) | (x << 25)) ^ ((x >>> 18) | (x << 14)) ^ (x >>> 3)) + (((y >>> 17) | (y << 15)) ^ ((y >>> 19) | (y << 13)) ^ (y >>> 10))) | 0;
      }
      for (let t = 0; t < 64; t++) {
        const t1 = (i + (((e >>> 6) | (e << 26)) ^ ((e >>> 11) | (e << 21)) ^ ((e >>> 25) | (e << 7))) + ((e & f) ^ (~e & g)) + K[t] + w[t]) | 0;
        const t2 = ((((a >>> 2) | (a << 30)) ^ ((a >>> 13) | (a << 19)) ^ ((a >>> 22) | (a << 10))) + ((a & b) ^ (a & c) ^ (b & c))) | 0;
        i = g; g = f; f = e; e = (j + t1) | 0; j = c; c = b; b = a; a = (t1 + t2) | 0;
      }
      a = h[0] = (h[0] + a) | 0; b = h[1] = (h[1] + b) | 0; c = h[2] = (h[2] + c) | 0; j = h[3] = (h[3] + j) | 0;
      e = h[4] = (h[4] + e) | 0; f = h[5] = (h[5] + f) | 0; g = h[6] = (h[6] + g) | 0; i = h[7] = (h[7] + i) | 0;
    }
  }

  hex() {
    const bits = this.length * 8, end = new Uint8Array(this.used < 56 ? 64 - this.used : 128 - this.used);
    end[0] = 0x80;
    const v = new DataView(end.buffer);
    v.setUint32(end.length - 8, Math.floor(bits / 4294967296));
    v.setUint32(end.length - 4, bits >>> 0);
    this.update(end);
    return Array.from(this.h, (x) => (x >>> 0).toString(16).padStart(8, '0')).join('');
  }
}

const CRC = new Uint32Array(256).map((_, n) => {
  for (let k = 0; k < 8; k++) n = n & 1 ? 0xedb88320 ^ (n >>> 1) : n >>> 1;
  return n;
});

export function crc32(data, before = 0) {
  let c = ~before;
  for (let i = 0; i < data.length; i++) c = CRC[(c ^ data[i]) & 255] ^ (c >>> 8);
  return ~c >>> 0;
}

export async function sha256(data) {
  return Array.from(new Uint8Array(await crypto.subtle.digest('SHA-256', data)), (b) => b.toString(16).padStart(2, '0')).join('');
}
