import test from 'node:test';
import assert from 'node:assert/strict';

const { fetchGapps } = await import('../releases.js');

test('the GApps description is read as it is published', async () => {
  const sha256 = 'a'.repeat(64), name = 'MindTheGapps-17.0.0-arm64-20261127_104311.zip';
  globalThis.fetch = async () => Response.json({ type: 'gapps', version: '17.0.0-arm64-20261127_104311', name, package: { size: 30, sha256 }, pieces: [{ name: '000.bin', size: 20, sha256 }, { name: '001.bin', size: 10, sha256 }] });
  const g = await fetchGapps();
  assert.equal(g.package.name, name);
  assert.equal(g.pieces.length, 2);
});
