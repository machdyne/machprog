// machprog on the Werkzeug, end to end: the real machprog (host/machprog,
// over host/mpemu.c) drives the Werkzeug firmware (MP_SINGLE_CORE build) in
// rp2040js, with the targets of mp-emu.ts on its pins.
//
//   MP_FW=build-emu/machprog-werkzeug-emu.uf2 MACHPROG=host/machprog npx tsx demo/mp-scenario.ts
import fs from 'fs';
import os from 'os';
import path from 'path';
import { spawn } from 'child_process';
import { Board, loadUF2, Tap, JtagChain, SpiNor, SechsModule, Ch32Swio, serve } from './mp-emu.js';

const FW = process.env.MP_FW!;
const MACHPROG = process.env.MACHPROG!;
const PORT = 20000 + (process.pid % 20000);
const TMP = fs.mkdtempSync(path.join(os.tmpdir(), 'mp-emu-'));

let fails = 0, oks = 0;
function check(ok: boolean, what: string, detail = '') {
  console.log((ok ? 'ok   ' : 'FAIL ') + what + (ok || !detail ? '' : `\n     ${detail.replace(/\n/g, '\n     ')}`));
  if (ok) oks++; else fails++;
}

// ---- the board and its targets ----

const ecp5 = new Tap(8, 0x41113043, 0xe0, 0x32, 1500, 0x7a, 0x3c);
let chain: JtagChain, nor: SpiNor, sechs: SechsModule, ch32: Ch32Swio;
nor = new SpiNor(19, 17, 15, 13);
const b = new Board();
loadUF2(FW, b.flash);
b.onBoot = (bd) => {
  const g = bd.gpio;
  chain = new JtagChain([ecp5]);
  chain.clock = bd.sim.clock;
  chain.attach(g);
  const mem = nor.mem;
  nor = new SpiNor(19, 17, 15, 13);
  nor.mem = mem;                           // the memory survives a restart
  nor.clock = bd.sim.clock;
  nor.attach(g);
  sechs = new SechsModule(0x0c, 19, 17);
  sechs.attach(g);
  ch32 = new Ch32Swio(bd.sim.clock, 0);
  ch32.attach(g);
};
b.start();
b.run(2_000_000, () => b.host.connected);
check(b.host.connected, 'USB: enumerated');
check(b.host.product === 'Werkzeug', `USB: product "${b.host.product}"`);
check(/^[0-9A-F]{16}$/.test(b.host.serial), `USB: serial "${b.host.serial}" (the flash's unique ID)`);
const hidDesc = b.host.configDesc;
check(hidDesc.length === 34 && hidDesc[14] === 3, 'USB: one HID interface');


function machprog(...args: string[]): Promise<{ code: number; out: string; err: string }> {
  return new Promise((resolve) => {
    const p = spawn(MACHPROG, args, { env: { ...process.env, MACHPROG_EMU: `127.0.0.1:${PORT}` } });
    let out = '', err = '';
    p.stdout.on('data', (d) => (out += d));
    p.stderr.on('data', (d) => (err += d));
    p.on('close', (code) => resolve({ code: code ?? -1, out, err }));
  });
}

// SVF hex of n bits (LSB first in v)
function hex(v: number[], n: number) {
  let s = '';
  for (let d = Math.ceil(n / 4) - 1; d >= 0; d--) {
    let x = 0;
    for (let k = 3; k >= 0; k--) { const i = d * 4 + k; x = (x << 1) | (i < n ? v[i] : 0); }
    s += x.toString(16).toUpperCase();
    if (d && d % 64 === 0) s += '\n  ';
  }
  return `(${s})`;
}
function rnd(n: number, seed: number) { const r: number[] = []; let x = seed; for (let i = 0; i < n; i++) { x = (Math.imul(x, 1103515245) + 12345) >>> 0; r.push((x >>> 16) & 1); } return r; }

async function main() {
  const server = await serve(b, PORT);
  // 1. the programmer
  let r = await machprog('info');
  check(r.code === 0 && /board:\s+Werkzeug/.test(r.out), 'info: board Werkzeug', r.out + r.err);
  check(/firmware:\s+1\.0 \(protocol 8\)/.test(r.out), 'info: firmware 1.0, protocol 8', r.out);
  check(/can do:\s+target reset, SWIO, Sechs\/I2C, SPI\/MMOD, JTAG/.test(r.out), 'info: capabilities', r.out);
  check(/supply:\s+not measured/.test(r.out), 'info: supply not measured', r.out);
  check(/started by:\s+power-on/.test(r.out), 'info: started by power-on', r.out);

  r = await machprog('ping', '30');
  check(r.code === 0 && /30 ok/.test(r.out + r.err) || /0 bad/.test(r.out), 'ping: 30 round trips', r.out + r.err);

  r = await machprog('led', 'blink');
  check(r.code === 0, 'led blink');
  r = await machprog('power', 'on');
  check(r.code !== 0, 'power on: refused (no power switch)', r.out + r.err);

  // 2. JTAG
  r = await machprog('jtag', 'scan');
  check(r.code === 0 && /0x41113043\s+Lattice\s+LFE5U-85F\s+IR 8/.test(r.out), 'jtag scan: the ECP5', r.out + r.err);
  check(/1 device, IR 8 bits/.test(r.out), 'jtag scan: one device, IR 8', r.out);
  r = await machprog('jtag', 'scan', '--json');
  check(r.code === 0 && r.out.includes('"idcode":"0x41113043"') && r.out.includes('"part":"LFE5U-85F"'),
        'jtag scan --json', r.out + r.err);

  const user = rnd(1500, 3), bs = rnd(20003, 9);
  let h = 2166136261;
  for (const x of bs) h = Math.imul(h ^ x, 16777619) >>> 0;
  ecp5.cfgWant = h;
  const svf = [
    '// machprog emulator test', 'TRST OFF;', 'ENDIR IDLE;', 'ENDDR IDLE;', 'STATE RESET;', 'STATE IDLE;',
    'FREQUENCY 1.00E+06 HZ;',
    'SIR 8 TDI (E0);', 'SDR 32 TDI (00000000) TDO (41113043) MASK (FFFFFFFF);',
    'SIR 8 TDI (32);', `SDR 1500 TDI ${hex(user, 1500)};`,
    'RUNTEST IDLE 2000 TCK ENDSTATE IDLE;',
    `SDR 1500 TDO ${hex(user, 1500)};`,
    'SIR 8 TDI (7A);', `SDR 20003 TDI ${hex(bs, 20003)};`,
    'RUNTEST 1.0E-03 SEC;',
    'SIR 8 TDI (3C);', `SDR 32 TDI (00000000) TDO ${hex(bitsOf(1 | (20003 << 8)), 32)} MASK (FFFFFF01);`,
  ].join('\n') + '\n';
  fs.writeFileSync(`${TMP}/t.svf`, svf);
  const idle0 = ecp5.idle;
  r = await machprog('jtag', 'svf', `${TMP}/t.svf`, '-q');
  check(r.code === 0 && /done in/.test(r.out), 'jtag svf: played', r.out + r.err);
  check(ecp5.userUpdates >= 2 && ecp5.user.every((v, i) => v === user[i]), 'jtag svf: USER register written');
  check(ecp5.cfgHash === h && ecp5.cfgBits === 20003, `jtag svf: bitstream arrived intact (${ecp5.cfgBits} bits)`);
  check(ecp5.idle - idle0 >= 3000, `jtag svf: RUNTEST clocked (${ecp5.idle - idle0} idle cycles)`);
  check(/3 checked/.test(r.out), 'jtag svf: 3 TDO checks', r.out);

  // a bad bitstream: the status check fails, with its line
  ecp5.cfgHash = 2166136261; ecp5.cfgBits = 0; ecp5.cfgWant = h ^ 1;
  r = await machprog('jtag', 'svf', `${TMP}/t.svf`, '-q');
  const lastLine = svf.trimEnd().split('\n').length;
  check(r.code === 1 && new RegExp(`t\\.svf:${lastLine}: TDO did not match`).test(r.err),
        'jtag svf: a TDO mismatch stops it, with the line', r.err);

  fs.writeFileSync(`${TMP}/bad.svf`, 'SIR 8 TDI (E0);\nPIO (HL);\n');
  r = await machprog('jtag', 'svf', `${TMP}/bad.svf`);
  check(r.code === 1 && /bad\.svf:2:/.test(r.err), 'jtag svf: PIO refused, with the line', r.err);

  r = await machprog('jtag', 'scan', '--khz', '100');
  check(r.code === 0 && /JTAG at 9\d kHz/.test(r.out), 'jtag scan at about 100 kHz (the fastest not above)', r.out + r.err);

  // 3. MMOD on the socket
  r = await machprog('mmod', 'info');
  check(r.code === 0 && /EF 40 16|ef4016|EF4016|W25Q32/i.test(r.out), 'mmod info: the W25Q32', r.out + r.err);
  const img = Buffer.alloc(10000);
  for (let i = 0; i < img.length; i++) img[i] = (i * 7 + (i >> 8)) & 0xff;
  fs.writeFileSync(`${TMP}/img.bin`, img);
  r = await machprog('mmod', 'write', `${TMP}/img.bin`, '0x3000', '-y', '-q');
  check(r.code === 0, 'mmod write', r.out + r.err);
  check(Buffer.from(nor.mem.subarray(0x3000, 0x3000 + img.length)).equals(img), 'mmod write: the memory holds the file');
  check(nor.mem[0x2fff] === 0xff && nor.mem[0x3000 + img.length] === 0xff, 'mmod write: nothing around it touched');
  check(nor.strays === 0, `SPI: no clock outside a transaction (${nor.strays})`);
  r = await machprog('mmod', 'verify', `${TMP}/img.bin`, '0x3000', '-q');
  check(r.code === 0, 'mmod verify', r.out + r.err);
  r = await machprog('mmod', 'read', '0x3000', '10000', '-o', `${TMP}/back.bin`, '-q');
  check(r.code === 0 && fs.readFileSync(`${TMP}/back.bin`).equals(img), 'mmod read: back intact', r.out + r.err);
  nor.mem[0x3000 + 5000] ^= 0x10;
  r = await machprog('mmod', 'verify', `${TMP}/img.bin`, '0x3000', '-q');
  check(r.code !== 0, 'mmod verify: a changed byte found', r.out + r.err);
  r = await machprog('expert', 'spi', 'on', '--khz', '2000');
  check(r.code === 0 && /SPI on: mode 0, \d+ kHz/.test(r.out), 'expert spi on', r.out + r.err);
  r = await machprog('expert', 'spi', 'id');
  check(r.code === 0 && /ef 40 16/i.test(r.out), 'expert spi id', r.out + r.err);
  await machprog('expert', 'spi', 'off');

  // 4. the Sechs bus (shares pins A and B with SPI)
  r = await machprog('sechs', 'scan');
  check(r.code === 0 && /0x0C\s+Sechs 1\.0\s+LS10\s+BASIC emu\s+label emulated/.test(r.out), 'sechs scan: the module', r.out + r.err);
  r = await machprog('expert', 'i2c', 'speed');
  check(r.code === 0 && /10 kHz|about 10/.test(r.out), 'Sechs bus at about 10 kHz', r.out + r.err);

  // 5. SWIO to a CH32V003 on header pin 1
  r = await machprog('expert', 'swio', 'test', '300');
  check(r.code === 0 && /300 round trips|300 ok|no errors|passed/i.test(r.out + r.err), 'swio test: 300 round trips', r.out + r.err);
  check(ch32.bad === 0, `swio: every pulse inside the chip's windows (${ch32.errors.join(', ')})`);
  check(ch32.widths.one[0] >= 83 && ch32.widths.one[1] <= 333, `swio: 1s from ${ch32.widths.one[0]} to ${ch32.widths.one[1]} ns (T to 4T: 83 to 333)`);
  check(ch32.widths.zero[0] >= 500, `swio: 0s from ${ch32.widths.zero[0]} to ${ch32.widths.zero[1]} ns (6T: 500 and more)`);
  r = await machprog('expert', 'dmi', 'w', '0x05', '0xCAFE1234', 'r', '0x05');
  check(r.code === 0 && /cafe1234/i.test(r.out), 'expert dmi: DATA1 written and read back', r.out + r.err);
  r = await machprog('expert', 'swio', 'raw', 'read', '0x7d');
  check(r.code === 0 && /5aa50400/i.test(r.out), 'swio raw read: CFGR, with the pulses', r.out + r.err);

  // JTAG after SWIO: the pins change hands
  r = await machprog('jtag', 'scan');
  check(r.code === 0 && /LFE5U-85F/.test(r.out), 'jtag scan after SWIO', r.out + r.err);

  r = await machprog('profile');
  check(r.code === 0, 'profile', r.out + r.err);

  // 6. back to the Toolbelt menu: a restart through the watchdog with
  // Toolbelt's request in its scratch registers
  const boots = b.boots;
  r = await machprog('bootloader');
  check(r.code === 0 && /Toolbelt menu/.test(r.out), 'bootloader: the Toolbelt request', r.out + r.err);
  b.run(200_000, () => b.boots > boots);
  check(b.boots === boots + 1, 'bootloader: the board restarted');
  check(b.scratch[0] === 0x544d4e55 && b.scratch[1] === (~0x544d4e55 >>> 0), 'bootloader: Toolbelt\'s menu request set');
  b.run(2_000_000, () => b.host.connected);
  r = await machprog('info');
  check(r.code === 0 && /started by:\s+software/.test(r.out), 'after the restart: started by software', r.out + r.err);

  server.close();
  fs.rmSync(TMP, { recursive: true, force: true });
  console.log(`machprog on Werkzeug, emulated: ${oks} passed, ${fails} failed`);
  process.exit(fails ? 1 : 0);
}

function bitsOf(v: number) { const r: number[] = []; for (let i = 0; i < 32; i++) r.push((v >>> i) & 1); return r; }

main();
