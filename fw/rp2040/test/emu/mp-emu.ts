// machprog's Werkzeug firmware in rp2040js (github.com/wokwi/rp2040js), with
// the targets on its pins, served to machprog over TCP (host/mpemu.c):
//
//   the board      the real boot ROM, a QSPI flash model (the app runs from
//                  it; its unique ID is the serial number), watchdog restarts
//   USB            a HID host: enumeration, then SET_REPORT and GET_REPORT
//                  on the control endpoint, as Linux's hidraw does them
//   the socket     a SPI NOR flash (W25Q32) on A-D (SS 19, MOSI 17, MISO 15,
//                  SCK 13), and a Sechs module on A/B (SCL 19, SDA 17, open
//                  drain with pull-ups)
//   the header     a JTAG chain on pins 1-4 (TCK 0, TDI 1, TDO 2, TMS 3): an
//                  ECP5 with IDCODE, BYPASS, a USER register and a bitstream
//                  load with its status; and a CH32V003's SWIO on pin 1: the
//                  pulse widths checked against the windows measured on an
//                  LS10, the debug module's DATA0, DMCONTROL, CFGR
//
// The emulator runs one core (the firmware's MP_SINGLE_CORE build).
import fs from 'fs';
import net from 'net';
import { Simulator } from '../src/simulator.js';
import { RPSSI } from '../src/peripherals/ssi.js';
import { BasePeripheral } from '../src/peripherals/peripheral.js';
import { GPIOPinState } from '../src/gpio-pin.js';
import { createSetupPacket } from '../src/usb/setup.js';
import { DataDirection, SetupRecipient, SetupType } from '../src/usb/interfaces.js';
import { bootromB1 } from './bootrom.js';

const warn = console.warn;
console.warn = (...a: unknown[]) => { if (!String(a[0]).startsWith('Read from invalid SIO')) warn(...a); };

// ---- the board's own flash (as test/emu of the Toolbelt) ----

const CHIP = 4 * 1024 * 1024;

class FlashChip {
  constructor(public mem: Uint8Array) {}
  active = false;
  frame: number[] = [];
  begin() { this.active = true; this.frame = []; }
  addr() { return ((this.frame[1] << 16) | (this.frame[2] << 8) | this.frame[3]) % CHIP; }
  byte(v: number): number {
    this.frame.push(v);
    const n = this.frame.length - 1, cmd = this.frame[0];
    switch (cmd) {
      case 0x9f: return n >= 1 && n <= 3 ? [0xef, 0x40, 0x16][n - 1] : 0;
      case 0x05: return 0;
      case 0x35: return 0x02;
      case 0x03: return n >= 4 ? this.mem[(this.addr() + n - 4) % CHIP] : 0;
      case 0x0b: return n >= 5 ? this.mem[(this.addr() + n - 5) % CHIP] : 0;
      case 0x4b: return n >= 5 ? [0xe6, 0x60, 0x58, 0x38, 0x83, 0x1a, 0x2b, 0x21][(n - 5) & 7] : 0;
      default: return 0;
    }
  }
  end() { this.active = false; }
}

class IOQSPI extends BasePeripheral {
  regs = new Uint32Array(0x40);
  constructor(rp: any, public chip: FlashChip) { super(rp, 'IO_QSPI'); }
  readUint32(o: number) { return this.regs[(o & 0xff) >> 2]; }
  writeUint32(o: number, v: number) {
    this.regs[(o & 0xff) >> 2] = v;
    if ((o & 0xff) === 0x0c) {
      const low = ((v >> 8) & 3) === 2;
      if (low && !this.chip.active) this.chip.begin();
      else if (!low && this.chip.active) this.chip.end();
    }
  }
}

class FlashSSI extends RPSSI {
  fifo: number[] = [];
  constructor(rp: any, public chip: FlashChip) { super(rp, 'SSI'); }
  readUint32(o: number) {
    switch (o) {
      case 0x60: return this.fifo.shift() ?? 0;
      case 0x20: return 0;
      case 0x24: return this.fifo.length;
      case 0x28: return 0x06 | (this.fifo.length ? 0x08 : 0);
    }
    return super.readUint32(o);
  }
  writeUint32(o: number, v: number) {
    if (o === 0x60) { this.fifo.push(this.chip.active ? this.chip.byte(v & 0xff) : 0); return; }
    if (o === 0x08 && !(v & 1)) this.fifo = [];
    super.writeUint32(o, v);
  }
}

// ---- pins ----

type Pin = any;
const driven = (p: Pin) => p.value === GPIOPinState.Low || p.value === GPIOPinState.High;
const high = (p: Pin) => p.value === GPIOPinState.High;
const low = (p: Pin) => p.value === GPIOPinState.Low;

// ---- USB: a HID host on the control endpoint ----

interface Xfer {
  setup: Uint8Array; dirIn: boolean; wLength: number;
  out: Uint8Array; outOff: number; inBuf: number[];
  stage: 'data' | 'status'; done: boolean; ok: boolean; onDone?: () => void;
  outArmed: number;       // the device armed EP0 OUT (the status stage) early: its size, or -1
}

const SETTLE_NS = 100_000;

export class HIDHost {
  cur: Xfer | null = null;
  connected = false;
  configDesc: number[] = [];
  product = '';
  serial = '';
  transfers = 0;

  constructor(readonly usb: any) {
    usb.onUSBEnabled = () => usb.resetDevice();
    usb.onResetReceived = () => this.enumerate();
    usb.onEndpointWrite = (ep: number, buf: Uint8Array) => this.onWrite(ep, buf);
    usb.onEndpointRead = (ep: number, size: number) => this.onRead(ep, size);
  }

  control(bmType: number, bRequest: number, wValue: number, wIndex: number,
          wLength: number, out?: Uint8Array, onDone?: () => void): Xfer {
    const dirIn = (bmType & 0x80) !== 0;
    const setup = createSetupPacket({
      dataDirection: dirIn ? DataDirection.DeviceToHost : DataDirection.HostToDevice,
      type: (bmType >> 5) & 3, recipient: bmType & 0x1f, bRequest, wValue, wIndex, wLength,
    });
    const x: Xfer = { setup, dirIn, wLength, out: out ?? new Uint8Array(0), outOff: 0, inBuf: [],
                      stage: dirIn && wLength ? 'data' : (!dirIn && wLength ? 'data' : 'status'),
                      done: false, ok: false, onDone, outArmed: -1 };
    this.cur = x;
    this.transfers++;
    this.usb.sendSetupPacket(setup);
    return x;
  }

  // a transfer is over when its status stage is handed to the device; the
  // device takes it a moment later: the next transfer waits for that
  private finish(x: Xfer, ok: boolean) {
    if (this.cur === x) this.cur = null;
    const a = this.usb.rp2040.clock.createAlarm(() => {
      x.done = true; x.ok = ok;
      x.onDone?.();
    });
    a.schedule(SETTLE_NS);
  }

  private onWrite(ep: number, buf: Uint8Array) {
    const x = this.cur;
    if (ep !== 0 || !x) return;
    if (x.dirIn && x.stage === 'data') {
      x.inBuf.push(...buf);
      if (buf.length < 64 || x.inBuf.length >= x.wLength) {
        x.stage = 'status';
        // TinyUSB arms the status stage's OUT before the data goes out
        if (x.outArmed >= 0) this.statusOut(x);
      }
    } else if (!x.dirIn && x.stage === 'status' && buf.length === 0) {
      this.finish(x, true);                       // the status stage: a ZLP in
    }
  }

  private onRead(ep: number, size: number) {
    const x = this.cur;
    if (ep !== 0) return;
    if (!x) { this.usb.endpointReadDone(0, new Uint8Array(0)); return; }
    if (!x.dirIn && x.stage === 'data') {
      const n = Math.min(size, 64, x.out.length - x.outOff);
      const chunk = x.out.subarray(x.outOff, x.outOff + n);
      x.outOff += n;
      if (x.outOff >= x.out.length) x.stage = 'status';
      this.usb.endpointReadDone(0, chunk);
    } else if (x.dirIn && x.stage === 'status') {
      this.statusOut(x);
    } else if (x.dirIn) {
      x.outArmed = size;
    }
  }

  private statusOut(x: Xfer) {
    this.usb.endpointReadDone(0, new Uint8Array(0));     // the status stage: a ZLP out
    this.finish(x, true);
  }

  private str(index: number, then: (s: string) => void) {
    const x = this.control(0x80, 6, 0x0300 | index, 0x0409, 255, undefined, () => {
      const b = x.inBuf;
      let s = '';
      for (let i = 2; i + 1 < b.length; i += 2) s += String.fromCharCode(b[i] | (b[i + 1] << 8));
      then(s);
    });
  }

  private enumerate() {
    this.connected = false;
    this.control(0x00, 5, 1, 0, 0, undefined, () => {                  // SET_ADDRESS
      const d = this.control(0x80, 6, 0x0100, 0, 18, undefined, () => {  // device
        const dev = d.inBuf;
        const c = this.control(0x80, 6, 0x0200, 0, 255, undefined, () => {   // configuration
          this.configDesc = c.inBuf;
          this.str(dev[15], (p) => {
            this.product = p;
            this.str(dev[16], (s) => {
              this.serial = s;
              this.control(0x00, 9, 1, 0, 0, undefined, () => { this.connected = true; });
            });
          });
        });
      });
    });
  }

  // as hidraw: HIDIOCSFEATURE / HIDIOCGFEATURE, interface 0
  setFeature(report: Uint8Array) { return this.control(0x21, 0x09, 0x0300 | report[0], 0, report.length, report); }
  getFeature(id: number, len: number) { return this.control(0xa1, 0x01, 0x0300 | id, 0, len); }
}

// ---- JTAG: a chain of TAPs (as host/test/jtagsim.h) ----

const NEXT = [[1, 0], [1, 2], [3, 9], [4, 5], [4, 5], [6, 8], [6, 7], [4, 8],
              [1, 2], [10, 0], [11, 12], [11, 12], [13, 15], [13, 14], [11, 15], [1, 2]];
const S = { RESET: 0, IDLE: 1, DRCAP: 3, DRSH: 4, DRUP: 8, IRCAP: 10, IRSH: 11, IRUP: 15 };

export class Tap {
  state = S.RESET; ir = 0; irSh = 0;
  sh: number[] = [0]; head = 0;
  user: number[];
  cfgHash = 2166136261; cfgBits = 0; cfgWant = 0;
  idle = 0; cycles = 0; userUpdates = 0;
  constructor(public irlen: number, public idcode: number, public iIdcode: number, public iUser = -1,
              public userLen = 0, public iCfg = -1, public iStatus = -1) {
    this.user = new Array(userLen).fill(0);
    this.ir = idcode ? iIdcode : (1 << irlen) - 1;
  }
  out(): number {
    if (this.state === S.DRSH) return this.sh[this.head];
    if (this.state === S.IRSH) return this.irSh & 1;
    return 1;
  }
  private capture() {
    let len = 1, v: number[] = [0];
    if (this.idcode && this.ir === this.iIdcode) { len = 32; v = bits(this.idcode, 32); }
    else if (this.ir === this.iUser) { len = this.userLen; v = this.user.slice(); }
    else if (this.ir === this.iStatus) {
      len = 32;
      v = bits(((this.cfgHash === this.cfgWant ? 1 : 0) | (this.cfgBits << 8)) >>> 0, 32);
    }
    this.sh = v.slice(0, len); this.head = 0;
  }
  edge(tms: number, tdi: number) {
    this.cycles++;
    switch (this.state) {
      case S.IDLE: this.idle++; break;
      case S.DRCAP: this.capture(); break;
      case S.DRSH:
        if (this.ir === this.iCfg) { this.cfgHash = Math.imul(this.cfgHash ^ tdi, 16777619) >>> 0; this.cfgBits++; }
        this.sh[this.head] = tdi; this.head = (this.head + 1) % this.sh.length; break;
      case S.DRUP:
        if (this.ir === this.iUser) {
          for (let i = 0; i < this.sh.length; i++) this.user[i] = this.sh[(this.head + i) % this.sh.length];
          this.userUpdates++;
        }
        break;
      case S.IRCAP: this.irSh = 1; break;
      case S.IRSH: this.irSh = (this.irSh >>> 1) | (tdi << (this.irlen - 1)); break;
      case S.IRUP: this.ir = this.irSh & ((1 << this.irlen) - 1); break;
    }
    this.state = NEXT[this.state][tms];
    if (this.state === S.RESET) this.ir = this.idcode ? this.iIdcode : (1 << this.irlen) - 1;
  }
}

function bits(v: number, n: number) { const r: number[] = []; for (let i = 0; i < n; i++) r.push((v >>> i) & 1); return r; }

export class JtagChain {
  tck = false;
  edges = 0;
  lastRise = -1; minPeriod = 1e12;     // ns between rising TCK edges, in a burst
  clock?: any;
  constructor(public taps: Tap[]) {}
  attach(g: Pin[]) {
    g[2].setInputValue(true);
    g[0].addListener(() => {
      if (!driven(g[0])) { this.tck = false; return; }
      const h = high(g[0]);
      if (h && !this.tck) {
        // the rising edge: every TAP samples TMS and TDI (an undriven TMS
        // reads 1, as the pull-up of an FPGA's TMS)
        const tms = driven(g[3]) ? (high(g[3]) ? 1 : 0) : 1;
        const tdi = driven(g[1]) ? (high(g[1]) ? 1 : 0) : 1;
        const outs = this.taps.map((t) => t.out());
        this.taps.forEach((t, i) => t.edge(tms, i ? outs[i - 1] : tdi));
        this.edges++;
        const now = this.clock?.nanos ?? 0;
        if (this.lastRise >= 0 && now - this.lastRise < 1e6) this.minPeriod = Math.min(this.minPeriod, now - this.lastRise);
        this.lastRise = now;
      } else if (!h && this.tck) {
        // the falling edge: TDO changes
        const n = this.taps.length;
        g[2].setInputValue(n ? this.taps[n - 1].out() === 1 : true);
      }
      this.tck = h;
    });
  }
}

// ---- the socket: a SPI NOR flash (mode 0) ----

export class SpiNor {
  mem = new Uint8Array(4 * 1024 * 1024).fill(0xff);
  sel = false; sck = false;
  frame: number[] = []; inBits = 0; inByte = 0; outByte = 0xff; outBit = 7;
  wel = false; busy = 0; strays = 0; programs = 0; erases = 0; reads = 0;
  clock?: any; lastRise = -1; minPeriod = 1e12;   // ns between rising SCK edges within a byte
  page: number[] = []; pageAddr = 0;
  constructor(public ss: number, public mosi: number, public miso: number, public sckPin: number) {}
  addr() { return ((this.frame[1] << 16) | (this.frame[2] << 8) | this.frame[3]) % this.mem.length; }
  // the byte to send in slot n (the frame holds the n bytes before it)
  respond(n: number): number {
    const cmd = this.frame[0];
    switch (cmd) {
      case 0x9f: return n >= 1 && n <= 3 ? [0xef, 0x40, 0x16][n - 1] : 0xff;
      case 0x05: if (this.busy) { this.busy--; return 0x03; } return this.wel ? 0x02 : 0x00;
      case 0x03: if (n >= 4) { this.reads++; return this.mem[(this.addr() + n - 4) % this.mem.length]; } return 0xff;
      case 0x0b: return n >= 5 ? this.mem[(this.addr() + n - 5) % this.mem.length] : 0xff;
      default: return 0xff;
    }
  }
  private setMiso(g: Pin[]) {
    const p = g[this.miso];
    if (this.sel) p.setInputValue(((this.outByte >> this.outBit) & 1) === 1);
    else p.setInputValue(!p.pulldownEnabled);
  }
  private end() {
    const cmd = this.frame[0];
    if (cmd === 0x06) this.wel = true;
    else if (cmd === 0x04) this.wel = false;
    else if (cmd === 0x02 && this.frame.length > 4 && this.wel) {
      const a = this.addr();
      for (let i = 0; i < this.frame.length - 4; i++) {
        const at = (a & ~0xff) | ((a + i) & 0xff);
        this.mem[at] &= this.frame[4 + i];
      }
      this.programs++; this.wel = false; this.busy = 2;
    } else if ((cmd === 0x20 || cmd === 0x52 || cmd === 0xd8) && this.frame.length === 4 && this.wel) {
      const size = cmd === 0x20 ? 4096 : cmd === 0x52 ? 32768 : 65536;
      const a = this.addr() & ~(size - 1);
      this.mem.fill(0xff, a, a + size);
      this.erases++; this.wel = false; this.busy = 5;
    } else if ((cmd === 0xc7 || cmd === 0x60) && this.wel) {
      this.mem.fill(0xff); this.erases++; this.wel = false; this.busy = 20;
    }
  }
  attach(g: Pin[]) {
    const update = () => {
      const s = driven(g[this.ss]) ? low(g[this.ss]) : false;   // undriven: the pull-up
      if (s && !this.sel) {
        this.sel = true; this.frame = []; this.inBits = 0; this.outByte = this.respond(0); this.outBit = 7;
      } else if (!s && this.sel) {
        this.sel = false; this.end();
      }
      this.setMiso(g);
    };
    g[this.ss].addListener(update);
    g[this.miso].addListener(() => this.setMiso(g));
    g[this.sckPin].addListener(() => {
      const h = high(g[this.sckPin]);
      if (h && !this.sck) {
        if (this.sel) {
          const now = this.clock?.nanos ?? 0;
          if (this.inBits > 0 && this.lastRise >= 0) this.minPeriod = Math.min(this.minPeriod, now - this.lastRise);
          this.lastRise = now;
          this.inByte = ((this.inByte << 1) | (high(g[this.mosi]) ? 1 : 0)) & 0xff;
          if (++this.inBits === 8) {
            this.frame.push(this.inByte); this.inBits = 0;
            this.outByte = this.respond(this.frame.length); this.outBit = 8;
          }
        } else if (!driven(g[this.ss])) this.strays++;     // a clock with SS released
      } else if (!h && this.sck && this.sel) {
        if (this.outBit > 0) this.outBit--;
        this.setMiso(g);
      }
      this.sck = h;
    });
    update();
  }
}

// ---- the socket: a Sechs module on I2C (open drain, pull-ups) ----

export class SechsModule {
  regs = new Uint8Array(256);
  info = 'mod=LS10\nfw=BASIC emu\nlabel=emulated\n';
  infoPos = 0;
  ptr = 0;
  // the bus
  scl = 1; sda = 1; pullSda = false;
  state: 'idle' | 'addr' | 'ack' | 'write' | 'read' | 'rack' | 'skip' = 'idle';
  shift = 0; nbits = 0; reading = false; firstData = true; acked = false;
  starts = 0; transactions = 0;
  constructor(public addr: number, public sclPin: number, public sdaPin: number) {
    const sig = [0x53, 0x36, 0x10, 0x04, 0x04, 0x01, 0x00];
    sig.forEach((v, i) => (this.regs[i] = v));
  }
  private readReg(): number {
    if (this.ptr === 0x09) { const c = this.info.charCodeAt(this.infoPos++); return Number.isNaN(c) ? 0 : c; }
    return this.regs[this.ptr++ & 0xff];
  }
  attach(g: Pin[]) {
    const lines = () => {
      // a pin driven high is not I2C (open drain): SPI has the socket
      if (high(g[this.sclPin]) || high(g[this.sdaPin])) {
        this.state = 'idle'; this.pullSda = false; this.scl = 1; this.sda = 1;
        return;
      }
      const scl = low(g[this.sclPin]) ? 0 : 1;
      const sda = low(g[this.sdaPin]) || this.pullSda ? 0 : 1;
      const was = [this.scl, this.sda];
      this.scl = scl; this.sda = sda;
      if (scl && was[0] && sda !== was[1]) {
        if (!sda) { this.state = 'addr'; this.shift = 0; this.nbits = 0; this.starts++; }    // START
        else { this.state = 'idle'; this.pullSda = false; }                                 // STOP
      } else if (scl && !was[0]) this.rise(sda);
      else if (!scl && was[0]) this.fall();
      this.inputs();
    };
    // what the pins read: the wired AND of the master and the module
    this.inputs = () => {
      const sda = low(g[this.sdaPin]) || this.pullSda ? 0 : 1;
      this.sda = sda;
      g[this.sclPin].setInputValue(this.scl === 1);
      g[this.sdaPin].setInputValue(sda === 1);
    };
    g[this.sclPin].addListener(lines);
    g[this.sdaPin].addListener(lines);
    lines();
  }
  inputs = () => {};
  private rise(sda: number) {
    if (this.state === 'addr' || this.state === 'write') {
      this.shift = ((this.shift << 1) | sda) & 0xff; this.nbits++;
    } else if (this.state === 'rack') {
      this.acked = sda === 0;              // the master's ACK after a byte
    }
  }
  private fall() {
    if (this.state === 'addr' && this.nbits === 8) {
      if ((this.shift >> 1) === this.addr) {
        this.reading = (this.shift & 1) === 1;
        this.pullSda = true; this.state = 'ack'; this.transactions++;
        this.firstData = true;
      } else this.state = 'skip';
      this.nbits = 0;
    } else if (this.state === 'write' && this.nbits === 8) {
      if (this.firstData) { this.ptr = this.shift; this.infoPos = 0; this.firstData = false; }
      else this.regs[this.ptr++ & 0xff] = this.shift;
      this.pullSda = true; this.state = 'ack'; this.nbits = 0;
    } else if (this.state === 'ack') {
      this.pullSda = false;
      if (this.reading) { this.state = 'read'; this.shift = this.readReg(); this.nbits = 0; this.drive(); }
      else { this.state = 'write'; this.nbits = 0; }
    } else if (this.state === 'read') {
      if (this.nbits === 8) { this.pullSda = false; this.state = 'rack'; }   // the master's ACK slot
      else this.drive();
    } else if (this.state === 'rack') {
      if (!this.acked) { this.state = 'idle'; this.pullSda = false; return; }
      this.state = 'read'; this.shift = this.readReg(); this.nbits = 0; this.drive();
    }
  }
  private drive() { this.pullSda = ((this.shift >> (7 - this.nbits)) & 1) === 0; this.nbits++; }
}

// ---- the header: a CH32V003's SWIO ----

// the chip's windows, in its debug clock T (about 83 ns; machdyne/basic
// targets/werkzeug/swio.c): a 1 is T to 4T low, a 0 at least 6T; a pause
// of 2 us ends a packet; a read 0 is held about 8T. A line low for longer
// than LONG is not a bit (a pin changing hands), and starts over.
const ONE_MIN = 83, ONE_MAX = 333, ZERO_MIN = 500, LONG = 20000, STOP_MIN = 2000, HOLD_NS = 660;

export class Ch32Swio {
  dm = new Map<number, number>();
  bits: number[] = [];
  tFall = -1; tRise = -1e12;
  holding = false;
  answer: number[] = [];
  errors: string[] = [];
  widths = { one: [1e9, 0], zero: [1e9, 0] };
  writes = 0; reads = 0; bad = 0;
  outputEnabled = false;
  alarm: any;
  constructor(public clock: any, public pin: number) {}
  private reg(r: number) { return this.dm.get(r) ?? 0; }
  private write(r: number, v: number) {
    this.writes++;
    if (r === 0x7d || r === 0x7e) { if ((v >>> 16) === 0x5aa5) { this.outputEnabled = true; this.dm.set(0x7d, v); } return; }
    this.dm.set(r, v >>> 0);
  }
  private readValue(r: number) {
    this.reads++;
    if (r === 0x11) return 0x00000382;            // DMSTATUS: running, authenticated
    return this.reg(r);
  }
  private packetBit(b: number) {
    this.bits.push(b);
    const n = this.bits.length;
    if (n === 9 && this.bits[0] === 1 && this.bits[8] === 0) {
      let r = 0; for (let i = 1; i < 8; i++) r = (r << 1) | this.bits[i];
      const v = this.outputEnabled ? this.readValue(r) : 0xffffffff;
      this.answer = []; for (let i = 31; i >= 0; i--) this.answer.push((v >>> i) & 1);
    }
    if (n === 41 && this.bits[0] === 1 && this.bits[8] === 1) {
      let r = 0, v = 0;
      for (let i = 1; i < 8; i++) r = (r << 1) | this.bits[i];
      for (let i = 9; i < 41; i++) v = ((v << 1) | this.bits[i]) >>> 0;
      this.write(r, v);
    }
  }
  attach(g: Pin[]) {
    const p = g[this.pin];
    this.alarm = this.clock.createAlarm(() => { this.holding = false; p.setInputValue(true); });
    p.setInputValue(true);
    p.addListener((s: GPIOPinState, old: GPIOPinState) => {
      const t = this.clock.nanos;
      const isLow = s === GPIOPinState.Low, wasLow = old === GPIOPinState.Low;
      if (isLow && !wasLow) {
        if (t - this.tRise >= STOP_MIN) { this.bits = []; this.answer = []; }
        this.tFall = t;
        // a read slot: the chip holds the line for a 0 from the master's edge
        const n = this.bits.length;
        if (n >= 9 && this.bits[8] === 0 && n < 41 && this.answer.length === 32) {
          const b = this.answer[n - 9];
          this.bits.push(b);
          if (b === 0) { this.holding = true; this.alarm.schedule(HOLD_NS); }
        }
      } else if (!isLow && wasLow && this.tFall >= 0) {
        const w = t - this.tFall;
        this.tRise = t;
        p.setInputValue(!this.holding);
        const n = this.bits.length;
        const inRead = n > 9 && this.bits[8] === 0 && this.answer.length === 32 && n <= 41;
        if (inRead) return;                        // the read slot's start: its width is the master's
        if (w >= ONE_MIN && w <= ONE_MAX) {
          this.widths.one[0] = Math.min(this.widths.one[0], w); this.widths.one[1] = Math.max(this.widths.one[1], w);
          this.packetBit(1);
        } else if (w > LONG) {
          this.bits = []; this.answer = [];
        } else if (w >= ZERO_MIN) {
          this.widths.zero[0] = Math.min(this.widths.zero[0], w); this.widths.zero[1] = Math.max(this.widths.zero[1], w);
          this.packetBit(0);
        } else {
          this.bad++;
          if (this.errors.length < 10) this.errors.push(`a pulse of ${w} ns`);
          this.bits = []; this.answer = [];
        }
      } else if (!isLow && !driven(p)) {
        p.setInputValue(!this.holding);
      }
    });
  }
}

// ---- the board ----

export class Board {
  sim!: Simulator;
  host!: HIDHost;
  flash = new Uint8Array(16 * 1024 * 1024).fill(0xff);
  scratch = new Uint32Array(8);
  wdReason = 0;               // the watchdog's REASON: kept through its restarts
  boots = 0;
  rebootPending = false;
  onBoot?: (b: Board) => void;

  start() {
    this.boots++;
    this.sim = new Simulator();
    const mcu = this.sim.rp2040;
    mcu.logger = { debug() {}, info() {}, warn() {}, error() {} } as any;
    mcu.loadBootrom(bootromB1);
    mcu.flash.set(this.flash.subarray(0, mcu.flash.length));
    const chip = new FlashChip(mcu.flash);
    (mcu.peripherals as any)[0x40018] = new IOQSPI(mcu, chip);
    (mcu.peripherals as any)[0x18000] = new FlashSSI(mcu, chip);
    const wd: any = (mcu.peripherals as any)[0x40058];
    wd.scratchData.set(this.scratch);
    wd.reason = this.wdReason;
    // (rp2040js's watchdog alarm at 0 fires again at once, forever: stopped
    // here, as the restart replaces the chip anyway)
    wd.onWatchdogTrigger = () => { this.rebootPending = true; wd.alarm.enable = false; wd.timer.enable = false; };
    (mcu.qspi[1] as any).padValue |= 0x40;
    mcu.qspi[1].setInputValue(true);
    this.host = new HIDHost(mcu.usbCtrl);
    mcu.core.PC = 0x10000000;
    this.onBoot?.(this);
  }

  get gpio(): Pin[] { return this.sim.rp2040.gpio as any; }
  get nanos() { return this.sim.clock.nanos; }

  private restart() {
    const wd: any = (this.sim.rp2040.peripherals as any)[0x40058];
    this.scratch.set(wd.scratchData);
    this.wdReason = wd.reason;
    this.rebootPending = false;
    this.start();
  }

  run(us: number, until?: () => boolean) {
    const end = this.nanos + us * 1e3;
    while (this.nanos < end) {
      const mcu = this.sim.rp2040;
      for (let i = 0; i < 2000 && this.nanos < end; i++) {
        if (mcu.core.waiting) {
          const n = this.sim.clock.nanosToNextAlarm;
          this.sim.clock.tick(n > 0 && n < 1e6 ? n : 1000);
        } else this.sim.clock.tick(mcu.core.executeInstruction() * 8);
        if (this.rebootPending) break;
      }
      if (this.rebootPending) this.restart();
      if (until && until()) return true;
    }
    return until ? until() : false;
  }
}

export function loadUF2(path: string, flash: Uint8Array) {
  const d = fs.readFileSync(path);
  for (let i = 0; i + 512 <= d.length; i += 512) {
    const addr = d.readUInt32LE(i + 12), n = d.readUInt32LE(i + 16);
    flash.set(d.subarray(i + 32, i + 32 + n), addr - 0x10000000);
  }
}

// ---- machprog over TCP (host/mpemu.c) ----

export function serve(b: Board, port: number, log?: (s: string) => void) {
  const XFER_US = 3_000_000;          // a transfer the device never finishes: given up
  const server = net.createServer((sock) => {
    sock.setNoDelay(true);
    let buf = Buffer.alloc(0);
    const reply = (data: Uint8Array) => {
      const h = Buffer.alloc(4); h.writeUInt32LE(data.length, 0);
      sock.write(Buffer.concat([h, Buffer.from(data)]));
    };
    sock.on('data', (d) => {
      buf = Buffer.concat([buf, d]);
      while (buf.length >= 5) {
        const op = String.fromCharCode(buf[0]), len = buf.readUInt32LE(1);
        if (buf.length < 5 + len) break;
        const p = buf.subarray(5, 5 + len);
        buf = buf.subarray(5 + len);
        if (op === 'S') {
          if (!b.host.connected) b.run(XFER_US, () => b.host.connected);
          const x = b.host.setFeature(new Uint8Array(p));
          b.run(XFER_US, () => x.done);
          reply(new Uint8Array([x.done && x.ok ? 1 : 0]));
          log?.(`S ${p.length}${x.done ? '' : ' (no answer)'}`);
        } else if (op === 'G') {
          if (!b.host.connected) b.run(XFER_US, () => b.host.connected);
          const x = b.host.getFeature(p[0], p[1] | (p[2] << 8));
          b.run(XFER_US, () => x.done);
          reply(x.done ? new Uint8Array(x.inBuf) : new Uint8Array(0));
        } else if (op === 'W') {
          b.run(p.readUInt32LE(0));
          reply(new Uint8Array(0));
        } else if (op === 'T') {
          const t = Buffer.alloc(8); t.writeBigUInt64LE(BigInt(Math.floor(b.nanos / 1000)));
          reply(t);
        } else {
          reply(new Uint8Array(0));
        }
      }
    });
  });
  return new Promise<net.Server>((resolve) => server.listen(port, '127.0.0.1', () => resolve(server)));
}
