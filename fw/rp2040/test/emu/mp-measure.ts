// the clocks the firmware reports against the edges on its pins
import { spawnSync } from 'child_process';
import { Board, loadUF2, Tap, JtagChain, SpiNor, serve } from './mp-emu.js';
const b = new Board();
loadUF2(process.env.MP_FW!, b.flash);
let chain: JtagChain, nor: SpiNor;
b.onBoot = (bd) => {
  chain = new JtagChain([new Tap(8, 0x41113043, 0xe0)]); chain.clock = bd.sim.clock; chain.attach(bd.gpio);
  nor = new SpiNor(19, 17, 15, 13); nor.clock = bd.sim.clock; nor.attach(bd.gpio);
};
b.start();
b.run(2_000_000, () => b.host.connected);
const PORT = 21000 + (process.pid % 10000);
import { spawn } from 'child_process';
function mp(...a: string[]): Promise<string> {
  return new Promise((res) => { const p = spawn(process.env.MACHPROG!, a, { env: { ...process.env, MACHPROG_EMU: `127.0.0.1:${PORT}` } });
    let o = ''; p.stdout.on('data', (d) => (o += d)); p.stderr.on('data', (d) => (o += d)); p.on('close', () => res(o)); });
}
(async () => {
  const srv = await serve(b, PORT);
  for (const k of ['20000', '8000', '4000', '2000', '1000', '100']) {
    chain.minPeriod = 1e12;
    const o = await mp('jtag', 'scan', '--khz', k);
    const rep = /JTAG at (\d+) kHz/.exec(o)?.[1];
    console.log(`jtag --khz ${k}: reported ${rep} kHz, measured ${(1e6 / chain.minPeriod).toFixed(0)} kHz`);
  }
  for (const k of ['20000', '8000', '6000', '4000', '1000', '100']) {
    await mp('expert', 'spi', 'on', '--khz', k);
    nor.minPeriod = 1e12;
    const on = await mp('expert', 'spi', 'on', '--khz', k);
    await mp('expert', 'spi', 'id');
    const rep = /(\d+) kHz/.exec(on)?.[1];
    console.log(`spi --khz ${k}: reported ${rep} kHz, measured ${(1e6 / nor.minPeriod).toFixed(0)} kHz`);
  }
  srv.close(); process.exit(0);
})();
