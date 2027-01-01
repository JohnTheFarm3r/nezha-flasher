// The RSA key a phone remembers this browser by, in the form adb uses.

const WORDS = 64;

const fromBase64Url = (s) => Uint8Array.from(atob(s.replace(/-/g, '+').replace(/_/g, '/')), (c) => c.charCodeAt(0));
const toBase64 = (bytes) => btoa(String.fromCharCode(...bytes));
const toBig = (bytes) => bytes.reduce((n, b) => (n << 8n) | BigInt(b), 0n);

function toBytes(n, size, littleEndian = false) {
  const out = new Uint8Array(size);
  for (let i = size - 1; i >= 0; i--, n >>= 8n) out[i] = Number(n & 255n);
  return littleEndian ? out.reverse() : out;
}

function power(base, exponent, modulus) {
  let result = 1n;
  base %= modulus;
  for (; exponent > 0n; exponent >>= 1n) {
    if (exponent & 1n) result = (result * base) % modulus;
    base = (base * base) % modulus;
  }
  return result;
}

export async function createKey() {
  const pair = await crypto.subtle.generateKey(
    { name: 'RSASSA-PKCS1-v1_5', modulusLength: 2048, publicExponent: new Uint8Array([1, 0, 1]), hash: 'SHA-1' }, true, ['sign', 'verify']);
  const { n, e, d } = await crypto.subtle.exportKey('jwk', pair.privateKey);
  return { n, e, d };
}

// Signs the phone's 20 byte token. adb uses the token as the finished SHA-1 digest, which Web Crypto cannot do.
export function signToken(key, token) {
  const prefix = [0x30, 0x21, 0x30, 0x09, 0x06, 0x05, 0x2b, 0x0e, 0x03, 0x02, 0x1a, 0x05, 0x00, 0x04, 0x14];
  const block = new Uint8Array(WORDS * 4).fill(0xff);
  block[0] = 0;
  block[1] = 1;
  block[block.length - token.length - prefix.length - 1] = 0;
  block.set(prefix, block.length - token.length - prefix.length);
  block.set(token, block.length - token.length);
  return toBytes(power(toBig(block), toBig(fromBase64Url(key.d)), toBig(fromBase64Url(key.n))), WORDS * 4);
}

// Android's own layout: word count, -1/n mod 2^32, modulus, R^2 mod n, exponent, all little endian.
export function publicKey(key, name) {
  const n = toBig(fromBase64Url(key.n));
  const word = 1n << 32n;
  let inverse = 1n;
  for (let i = 0; i < 5; i++) inverse = (inverse * (2n - n * inverse)) & (word - 1n);
  const out = new Uint8Array(4 + 4 + WORDS * 4 * 2 + 4);
  const view = new DataView(out.buffer);
  view.setUint32(0, WORDS, true);
  view.setUint32(4, Number((word - inverse) % word), true);
  out.set(toBytes(n, WORDS * 4, true), 8);
  out.set(toBytes((1n << BigInt(WORDS * 64)) % n, WORDS * 4, true), 8 + WORDS * 4);
  view.setUint32(8 + WORDS * 8, Number(toBig(fromBase64Url(key.e))), true);
  return toBase64(out) + ' ' + name;
}
