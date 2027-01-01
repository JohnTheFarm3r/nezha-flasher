// USB access shared by adb and fastboot.

export class PhoneError extends Error {
  constructor(kind, message) {
    super(message);
    this.kind = kind;
  }
}

export const ADB = { classCode: 0xff, subclassCode: 0x42, protocolCode: 0x01 };
export const FASTBOOT = { classCode: 0xff, subclassCode: 0x42, protocolCode: 0x03 };

export function findInterface(device) {
  for (const configuration of device.configurations)
    for (const iface of configuration.interfaces)
      for (const alt of iface.alternates) {
        if (alt.interfaceClass !== 0xff || alt.interfaceSubclass !== 0x42) continue;
        const kind = alt.interfaceProtocol === 1 ? 'adb' : alt.interfaceProtocol === 3 ? 'fastboot' : '';
        const input = alt.endpoints.find((e) => e.type === 'bulk' && e.direction === 'in');
        const output = alt.endpoints.find((e) => e.type === 'bulk' && e.direction === 'out');
        if (kind && input && output)
          return { kind, configuration: configuration.configurationValue, number: iface.interfaceNumber, alternate: alt.alternateSetting, input, output };
      }
  return null;
}

// Rejects when the phone does not take or send data in time. The transfer itself ends when the device is closed.
export function withTimeout(promise, ms) {
  let timer;
  const late = new Promise((_, reject) => {
    timer = setTimeout(() => reject(new PhoneError('silent', 'The phone is connected but does not answer.')), ms);
  });
  return Promise.race([promise, late]).finally(() => clearTimeout(timer));
}

export class UsbLink {
  constructor(device) {
    this.device = device;
    this.found = findInterface(device);
    if (!this.found) throw new PhoneError('unsupported', 'This USB device has no adb or fastboot connection.');
    this.kind = this.found.kind;
    this.packet = this.found.input.packetSize;
  }

  async open() {
    try {
      await withTimeout(this.device.open(), 5000);
      if (this.device.configuration?.configurationValue !== this.found.configuration)
        await this.device.selectConfiguration(this.found.configuration);
      await withTimeout(this.device.claimInterface(this.found.number), 5000);
      if (this.found.alternate !== 0) await this.device.selectAlternateInterface(this.found.number, this.found.alternate);
    } catch (e) {
      await this.close();
      if (e instanceof PhoneError) throw e;
      if (e.name === 'NotFoundError') throw new PhoneError('gone', 'The phone was disconnected.');
      throw new PhoneError('busy', 'The browser cannot open the phone (' + e.message + ').');
    }
  }

  async write(data, ms = 5000) {
    const r = await withTimeout(this.device.transferOut(this.found.output.endpointNumber, data), ms);
    if (r.status !== 'ok') throw new PhoneError('silent', 'The phone did not take the data (' + r.status + ').');
  }

  // Reads one transfer of up to size bytes. ms 0 waits until the phone sends something or is disconnected.
  async read(size, ms = 5000) {
    const transfer = this.device.transferIn(this.found.input.endpointNumber, Math.ceil(size / this.packet) * this.packet);
    const r = await (ms ? withTimeout(transfer, ms) : transfer);
    if (r.status !== 'ok') throw new PhoneError('silent', 'Reading from the phone failed (' + r.status + ').');
    return new Uint8Array(r.data.buffer, r.data.byteOffset, r.data.byteLength);
  }

  async close() {
    try {
      await this.device.close();
    } catch {
      // Already gone.
    }
  }
}
