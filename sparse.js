// Android sparse images: a list of chunks that say which blocks of a partition get which data.

import { ByteReader } from './zip.js';

const MAGIC = 0xed26ff3a;
const RAW = 0xcac1, FILL = 0xcac2, SKIP = 0xcac3, CRC = 0xcac4;
const BLOCK = 4096;

// One transfer to the phone, built up chunk by chunk. It covers the whole partition and skips what other transfers write.
class Piece {
  constructor(limit, blockSize, totalBlocks) {
    Object.assign(this, { buffer: new Uint8Array(limit), blockSize, totalBlocks });
    this.view = new DataView(this.buffer.buffer);
  }

  start(block) {
    this.length = 28;
    this.chunks = 0;
    this.block = 0;
    this.data = 0;
    if (block > 0) this.head(SKIP, block, 0);
    return this;
  }

  // Room for data, leaving space for a last skip chunk.
  room() {
    return this.buffer.length - this.length - 24;
  }

  head(type, blocks, size) {
    this.view.setUint16(this.length, type, true);
    this.view.setUint16(this.length + 2, 0, true);
    this.view.setUint32(this.length + 4, blocks, true);
    this.view.setUint32(this.length + 8, 12 + size, true);
    this.length += 12;
    this.chunks++;
    this.block += blocks;
    if (type !== SKIP) this.data++;
    const at = this.length;
    this.length += size;
    return this.buffer.subarray(at, at + size);
  }

  finish() {
    if (this.block < this.totalBlocks) this.head(SKIP, this.totalBlocks - this.block, 0);
    const v = this.view;
    v.setUint32(0, MAGIC, true);
    v.setUint16(4, 1, true);
    v.setUint16(6, 0, true);
    v.setUint16(8, 28, true);
    v.setUint16(10, 12, true);
    v.setUint32(12, this.blockSize, true);
    v.setUint32(16, this.totalBlocks, true);
    v.setUint32(20, this.chunks, true);
    v.setUint32(24, 0, true);
    return this.buffer.subarray(0, this.length);
  }
}

// Reads an image and returns its size on the phone and its transfers of up to limit bytes. Every transfer reuses the
// same memory, so one has to be sent before the next is asked for.
export async function splitImage(stream, size, limit) {
  const reader = new ByteReader(stream);
  const first = await reader.take(28);
  const v = new DataView(first.buffer);
  if (v.getUint32(0, true) !== MAGIC) return { sparse: false, size, pieces: rawPieces(reader, first, size, limit) };
  const blockSize = v.getUint32(12, true), totalBlocks = v.getUint32(16, true), chunks = v.getUint32(20, true);
  if (v.getUint16(4, true) !== 1 || v.getUint16(8, true) !== 28 || v.getUint16(10, true) !== 12 || !blockSize || blockSize % 4)
    throw new Error('A system image has an unknown format.');
  if (limit < blockSize + 128) throw new Error('The phone cannot receive enough data at once.');
  return { sparse: true, size: blockSize * totalBlocks, pieces: sparsePieces(reader, chunks, new Piece(limit, blockSize, totalBlocks)) };
}

async function* sparsePieces(reader, chunks, piece) {
  const { blockSize, totalBlocks } = piece;
  piece.start(0);
  let block = 0;
  for (let i = 0; i < chunks; i++) {
    const v = new DataView((await reader.take(12)).buffer);
    const type = v.getUint16(0, true), total = v.getUint32(8, true);
    let blocks = v.getUint32(4, true);
    const expected = { [RAW]: blocks * blockSize, [FILL]: 4, [SKIP]: 0, [CRC]: 4 }[type];
    if (expected === undefined || total !== 12 + expected || (type !== CRC && block + blocks > totalBlocks)) throw new Error('A system image is damaged.');
    if (type === CRC) {
      await reader.take(4);
      continue;
    }
    const value = type === FILL ? await reader.take(4) : null;
    while (blocks > 0) {
      const needed = type === RAW ? 12 + blockSize : type === FILL ? 16 : 12;
      if (piece.room() < needed) {
        yield piece.finish();
        piece.start(block);
      }
      const n = type === RAW ? Math.min(blocks, Math.floor((piece.room() - 12) / blockSize)) : blocks;
      const target = piece.head(type, n, type === RAW ? n * blockSize : type === FILL ? 4 : 0);
      if (type === RAW) await reader.into(target);
      else if (value) target.set(value);
      block += n;
      blocks -= n;
    }
  }
  if (block !== totalBlocks) throw new Error('A system image is damaged.');
  if (piece.data > 0) yield piece.finish();
}

async function* rawPieces(reader, first, size, limit) {
  if (size <= limit) {
    const all = new Uint8Array(size);
    all.set(first.subarray(0, size));
    await reader.into(all.subarray(28));
    yield all;
    return;
  }
  if (size % BLOCK) throw new Error('An image has an unusual size.');
  const piece = new Piece(limit, BLOCK, size / BLOCK);
  for (let block = 0; block < size / BLOCK;) {
    piece.start(block);
    const n = Math.min(size / BLOCK - block, Math.floor((piece.room() - 12) / BLOCK));
    const target = piece.head(RAW, n, n * BLOCK);
    const have = block === 0 ? 28 : 0;
    target.set(first.subarray(0, have));
    await reader.into(target.subarray(have));
    block += n;
    yield piece.finish();
  }
}
