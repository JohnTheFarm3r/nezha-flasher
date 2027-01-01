import { PhoneError, withTimeout } from './usb.js';
import { publicKey, signToken } from './adbkey.js';

const encoder = new TextEncoder();
const decoder = new TextDecoder();

const code = (name) => encoder.encode(name).reduceRight((n, c) => n * 256 + c, 0);
const CNXN = code('CNXN'), AUTH = code('AUTH'), OPEN = code('OPEN'), OKAY = code('OKAY'), WRTE = code('WRTE'), CLSE = code('CLSE');
const VERSION = 0x01000001, MAX_DATA = 1024 * 1024;
const BLOCK = 65536;
const KEY_NAME = 'nezha-flasher@browser';

export class Adb {
  constructor(link) {
    this.link = link;
    this.streams = new Map();
    this.nextId = 1;
    this.writing = Promise.resolve();
  }

  // onAuthorize runs when the phone shows its question about this browser. Returns mode and properties.
  async connect(key, onAuthorize) {
    await this.send(CNXN, VERSION, MAX_DATA, encoder.encode('host::features=cmd\0'));
    let signed = false, asked = false;
    for (;;) {
      const m = await this.receive(asked ? 0 : 8000);
      if (m.command === CNXN) {
        const banner = decoder.decode(m.data).replace(/\0.*$/s, '');
        const [mode, , properties = ''] = banner.split(':');
        this.mode = mode;
        this.properties = Object.fromEntries(properties.split(';').filter(Boolean).map((p) => p.split('=')));
        this.maxData = Math.min(m.arg1, MAX_DATA);
        this.listening = this.listen();
        return this;
      }
      if (m.command !== AUTH || m.arg0 !== 1) continue;  // leftovers of an earlier connection
      if (!signed) {
        signed = true;
        await this.send(AUTH, 2, 0, signToken(key, m.data));
      } else if (!asked) {
        asked = true;
        await this.send(AUTH, 3, 0, encoder.encode(publicKey(key, KEY_NAME) + '\0'));
        onAuthorize();
      }
    }
  }

  send(command, arg0, arg1, data = new Uint8Array(0)) {
    const head = new DataView(new ArrayBuffer(24));
    const sum = data.reduce((n, b) => (n + b) >>> 0, 0);
    [command, arg0, arg1, data.length, sum, (command ^ 0xffffffff) >>> 0].forEach((v, i) => head.setUint32(i * 4, v, true));
    const result = this.writing.then(async () => {
      await this.link.write(new Uint8Array(head.buffer));
      if (data.length) await this.link.write(data);
      // A transfer that fills its last packet ends with an empty one.
      if (data.length && data.length % this.link.packet === 0) await this.link.write(new Uint8Array(0));
    });
    this.writing = result.catch(() => {});
    return result;
  }

  async receive(ms) {
    for (;;) {
      const head = await this.link.read(24, ms);
      if (head.length !== 24) continue;
      const v = new DataView(head.buffer, head.byteOffset, 24);
      const command = v.getUint32(0, true), length = v.getUint32(12, true);
      if (v.getUint32(20, true) !== ((command ^ 0xffffffff) >>> 0) || length > MAX_DATA) continue;
      const data = new Uint8Array(length);
      for (let got = 0; got < length;) {
        const part = await this.link.read(length - got, 5000);
        data.set(part.subarray(0, length - got), got);
        got += part.length;
      }
      return { command, arg0: v.getUint32(4, true), arg1: v.getUint32(8, true), data };
    }
  }

  async listen() {
    try {
      for (;;) {
        const m = await this.receive(0);
        const stream = this.streams.get(m.arg1);
        if (!stream) {
          if (m.command === WRTE) await this.send(CLSE, 0, m.arg0);
          continue;
        }
        if (m.command === OKAY) {
          stream.remote = m.arg0;
          stream.accepted = true;
          stream.onTaken?.();
        } else if (m.command === WRTE) {
          // The phone sends more only after this answer, so data is never received faster than it is used.
          await stream.onData?.(m.data);
          await this.send(OKAY, m.arg1, m.arg0);
          if (stream.onData) continue;
          stream.text += stream.decoder.decode(m.data, { stream: true });
        } else if (m.command === CLSE) {
          this.streams.delete(m.arg1);
          if (stream.accepted) {
            await this.send(CLSE, m.arg1, m.arg0);
            stream.resolve(stream.text);
          } else {
            stream.reject(new PhoneError('refused', 'The phone refused the command.'));
          }
        }
      }
    } catch (e) {
      for (const s of this.streams.values()) s.reject(new PhoneError('gone', 'The phone was disconnected.'));
      this.streams.clear();
      this.lost = e;
    }
  }

  // Opens a service and returns everything it wrote until the phone closed it.
  service(name, ms = 15000) {
    if (this.lost) return Promise.reject(new PhoneError('gone', 'The phone was disconnected.'));
    const id = this.nextId++;
    return new Promise((resolve, reject) => {
      const timer = setTimeout(() => {
        this.streams.delete(id);
        reject(new PhoneError('silent', 'The phone is connected but does not answer.'));
      }, ms);
      const end = (done) => (value) => {
        clearTimeout(timer);
        done(value);
      };
      this.streams.set(id, { text: '', decoder: new TextDecoder(), remote: 0, accepted: false, resolve: end(resolve), reject: end(reject) });
      this.send(OPEN, id, 0, encoder.encode(name + '\0')).catch((e) => {
        this.streams.delete(id);
        end(reject)(e);
      });
    });
  }

  // Sends a ZIP to recovery in ADB sideload. Recovery asks for the blocks it wants and reports when it is done.
  sideload(blob, onProgress) {
    if (this.lost) return Promise.reject(new PhoneError('gone', 'The phone was disconnected.'));
    const id = this.nextId++;
    return new Promise((resolve, reject) => {
      const stream = { accepted: false, resolve: () => busy.then(() => reject(new PhoneError('gone', 'Recovery ended the transfer.')), reject), reject };
      let asked = '', busy = Promise.resolve(), sent = 0, cache = new Uint8Array(0), cacheAt = 0;
      const write = async (data) => {
        const taken = new Promise((done) => (stream.onTaken = done));
        await this.send(WRTE, id, stream.remote, data);
        await withTimeout(taken, 60000);
      };
      const answer = async (request) => {
        if (request === 'DONEDONE') return resolve();
        if (request === 'FAILFAIL') throw new PhoneError('refused', 'Recovery did not install it.');
        const at = Number(request) * BLOCK;
        if (!/^\d{8}$/.test(request) || at >= blob.size) throw new PhoneError('protocol', 'Unexpected answer from recovery.');
        const end = Math.min(at + BLOCK, blob.size);
        if (at < cacheAt || end > cacheAt + cache.length) {
          cache = new Uint8Array(await blob.slice(at, at + 64 * BLOCK).arrayBuffer());
          cacheAt = at;
        }
        for (let from = at; from < end; from += this.maxData) await write(cache.subarray(from - cacheAt, Math.min(from + this.maxData, end) - cacheAt));
        sent += end - at;
        onProgress(Math.min(1, sent / blob.size));
      };
      stream.onData = (data) => {
        asked += decoder.decode(data);
        for (; asked.length >= 8; asked = asked.slice(8)) {
          const request = asked.slice(0, 8);
          busy = busy.then(() => answer(request));
          busy.catch(reject);
        }
      };
      this.streams.set(id, stream);
      this.send(OPEN, id, 0, encoder.encode(`sideload-host:${blob.size}:${BLOCK}\0`)).catch(reject);
    });
  }

  // Runs a command and hands its output to onData as it is, without a terminal in between.
  exec(command, onData) {
    if (this.lost) return Promise.reject(new PhoneError('gone', 'The phone was disconnected.'));
    const id = this.nextId++;
    return new Promise((resolve, reject) => {
      this.streams.set(id, { accepted: false, text: '', onData: (data) => Promise.resolve(onData(data)).catch(reject), resolve, reject });
      this.send(OPEN, id, 0, encoder.encode(`exec:${command}\0`)).catch(reject);
    });
  }

  async shell(command, ms) {
    return (await this.service('shell:' + command, ms)).replace(/\r/g, '').trim();
  }

  close() {
    return this.link.close();
  }
}
