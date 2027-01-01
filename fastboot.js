import { PhoneError } from './usb.js';

const encoder = new TextEncoder();
const decoder = new TextDecoder();
const CHUNK = 1024 * 1024;

export class Fastboot {
  constructor(link) {
    this.link = link;
    this.queue = Promise.resolve();
    this.onInfo = null;  // gets every message the phone sends while it works on a command
  }

  // One command at a time. Returns the text after OKAY, throws with the phone's own text after FAIL.
  command(text, ms = 5000) {
    const run = async () => {
      await this.link.write(encoder.encode(text), ms);
      for (;;) {
        const answer = decoder.decode(await this.link.read(256, ms));
        const head = answer.slice(0, 4);
        const rest = answer.slice(4);
        if (head === 'OKAY') return rest;
        if (head === 'FAIL') throw new PhoneError('refused', rest || 'The phone refused the command.');
        if (head === 'INFO' || head === 'TEXT') this.onInfo?.(rest.trim());
        else throw new PhoneError('protocol', 'Unexpected answer from the phone.');
      }
    };
    const result = this.queue.then(run);
    this.queue = result.catch(() => {});
    return result;
  }

  // Sends data into the phone's memory, for the command that follows.
  download(data, onSent) {
    const run = async () => {
      await this.link.write(encoder.encode('download:' + data.length.toString(16).padStart(8, '0')));
      const ready = decoder.decode(await this.link.read(256));
      if (ready.startsWith('FAIL')) throw new PhoneError('refused', ready.slice(4) || 'The phone refused the data.');
      if (ready.slice(0, 4) !== 'DATA' || parseInt(ready.slice(4, 12), 16) !== data.length) throw new PhoneError('protocol', 'Unexpected answer from the phone.');
      for (let at = 0; at < data.length; at += CHUNK) {
        const part = data.subarray(at, at + CHUNK);
        await this.link.write(part, 20000);
        onSent(part.length);
      }
      const end = decoder.decode(await this.link.read(256, 30000));
      if (!end.startsWith('OKAY')) throw new PhoneError('refused', end.slice(4) || 'The phone did not take the data.');
    };
    const result = this.queue.then(run);
    this.queue = result.catch(() => {});
    return result;
  }

  // Empty when the phone does not know the variable.
  async getvar(name) {
    try {
      return (await this.command('getvar:' + name)).trim();
    } catch (e) {
      if (e.kind === 'refused') return '';
      throw e;
    }
  }

  close() {
    return this.link.close();
  }
}
