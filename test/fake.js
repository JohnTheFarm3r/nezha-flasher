// Simulated phones with the same calls as a WebUSB device.

function device(protocol, onData, stuck) {
  const ready = [], readers = [];
  let gone = false;
  const lost = () => Object.assign(new PhoneGone('gone'), { kind: 'gone' });
  const d = {
    serialNumber: 'TEST', opened: false, configuration: { configurationValue: 1 },
    configurations: [{ configurationValue: 1, interfaces: [{ interfaceNumber: 0, alternates: [{
      alternateSetting: 0, interfaceClass: 0xff, interfaceSubclass: 0x42, interfaceProtocol: protocol,
      endpoints: [{ type: 'bulk', direction: 'in', endpointNumber: 1, packetSize: 512 }, { type: 'bulk', direction: 'out', endpointNumber: 1, packetSize: 512 }] }] }] }],
    open: async () => { gone = false; }, selectConfiguration: async () => {}, claimInterface: async () => {}, selectAlternateInterface: async () => {},
    close: async () => (globalThis.fakeClosed?.(), d.unplug()),
    unplug: () => {
      gone = true;
      readers.splice(0).forEach((r) => r.reject(lost()));
    },
    reply: (bytes) => (readers.length ? readers.shift().resolve(bytes) : ready.push(bytes)),
    transferOut: (_, data) => (stuck ? new Promise(() => {}) : (onData(d, new Uint8Array(data)), Promise.resolve({ status: 'ok' }))),
    transferIn: async () => {
      if (gone) throw lost();
      const bytes = ready.length ? ready.shift() : await new Promise((resolve, reject) => readers.push({ resolve, reject }));
      return { status: 'ok', data: new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength) };
    },
  };
  return d;
}
class PhoneGone extends Error {}

const enc = (s) => new TextEncoder().encode(s), dec = (b) => new TextDecoder().decode(b);

export function fakeFastboot({ product = 'nezha', stuck = false } = {}) {
  const vars = { product, 'is-userspace': 'no', 'current-slot': 'a', unlocked: 'yes' };
  const d = device(3, (self, data) => {
    const command = dec(data);
    d.commands.push(command);
    const name = command.replace('getvar:', '');
    self.reply(enc(!command.startsWith('getvar:') ? 'OKAY' : name in vars ? 'OKAY' + vars[name] : 'FAILunknown variable'));
  }, stuck);
  d.commands = [];
  return d;
}

// passes is how often recovery reads the whole ZIP, result what it reports. onZip gets every pass. shell(command) can
// answer a command with text or bytes.
export function fakeAdb({ knows = true, refuses = false, mode = 'device', passes = 2, result = 'DONEDONE', onZip, shell } = {}) {
  const word = (s) => new DataView(enc(s).buffer).getUint32(0, true);
  let head = null, tries = 0, zip = null;
  const send = (name, a, b, data = new Uint8Array(0)) => {
    const v = new DataView(new ArrayBuffer(24));
    [word(name), a, b, data.length, 0, (word(name) ^ 0xffffffff) >>> 0].forEach((x, i) => v.setUint32(i * 4, x, true));
    d.reply(new Uint8Array(v.buffer));
    if (data.length) d.reply(data);
  };
  const answers = (s) =>
    s.startsWith('shell:getprop ro.boot') ? '_a\n24.0-20270101-UNOFFICIAL-nezha\n6.12.92-android16\n2026-12-01\nCN\norange\n\n\nCP2A test-keys\n'
      : s.includes('battery') ? '  level: 80\n' : s.includes('pm path') ? 'package:/data/app/x\n'
      : s.includes('svc power') ? (refuses ? 'Failed to reboot: SecurityException\n' : '') : s.includes('shutdown.requested') ? '1\n' : '';
  const handle = (name, a, b, data) => {
    const online = () => send('CNXN', 0x01000001, 1 << 20, enc(mode + '::ro.product.name=nezha;ro.product.model=X;ro.product.device=nezha;features=cmd'));
    if (name === 'CNXN' && mode !== 'device') online();
    else if (name === 'CNXN') send('AUTH', 1, 0, new Uint8Array(20).fill(7));
    if (name === 'AUTH' && a === 2) knows ? online() : (tries++, send('AUTH', 1, 0, new Uint8Array(20).fill(8)));
    if (name === 'AUTH' && a === 3) online();
    if (name === 'OPEN') {
      const service = dec(data).replace('\0', '');
      d.services.push(service);
      send('OKAY', 9, a);
      if (service.startsWith('sideload-host:')) {
        const [, size, block] = service.split(':').map(Number);
        zip = { size, block, data: new Uint8Array(size), got: 0, pass: 1, next: Math.min(block, size) };
        return send('WRTE', 9, a, enc('00000000'));
      }
      const own = shell?.(service), out = typeof own === 'object' ? own : enc(own ?? answers(service));
      for (let at = 0; at < out.length; at += 1 << 20) send('WRTE', 9, a, out.slice(at, at + (1 << 20)));
      send('CLSE', 9, a);
    }
    if (name === 'WRTE') {
      zip.data.set(data, zip.got);
      zip.got += data.length;
      send('OKAY', 9, a);
      if (zip.got < zip.next) return;
      if (zip.got === zip.size) {
        onZip?.(zip.data.slice());
        if (zip.pass++ === passes) {
          send('WRTE', 9, a, enc(result));
          return send('CLSE', 9, a);
        }
        zip.got = 0;
      }
      zip.next = Math.min(zip.got + zip.block, zip.size);
      send('WRTE', 9, a, enc(String(zip.got / zip.block).padStart(8, '0')));
    }
  };
  const d = device(1, (self, data) => {
    if (!head && !data.length) return;  // the empty packet that ends a transfer
    if (!head) {
      const v = new DataView(data.buffer, data.byteOffset, 24);
      head = { name: dec(data.subarray(0, 4)), a: v.getUint32(4, true), b: v.getUint32(8, true), length: v.getUint32(12, true) };
      if (head.length) return;
      data = new Uint8Array(0);
    }
    const h = head;
    head = null;
    handle(h.name, h.a, h.b, data);
  });
  d.services = [];
  return d;
}
