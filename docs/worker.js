// Runs the compiled Arduino program on a simulated Uno chip (avr8js) and
// plays the part of the heat sensor, the clamp, the knob and the screen.
import * as A from './avr8js.js';
import { HEX } from './firmware.js';

const F = 16e6;
const prog = new Uint16Array(0x4000), bytes = new Uint8Array(prog.buffer);
for (const l of HEX.split('\n')) {
  if (l[0] !== ':' || l.substr(7, 2) !== '00') continue;
  const n = parseInt(l.substr(1, 2), 16), a = parseInt(l.substr(3, 4), 16);
  for (let i = 0; i < n; i++) bytes[a + i] = parseInt(l.substr(9 + i * 2, 2), 16);
}
const crc8 = b => { let c = 0; for (let x of b) for (let i = 0; i < 8; i++) { const m = (c ^ x) & 1; c >>= 1; if (m) c ^= 0x8c; x >>= 1; } return c; };

// The inputs that the page controls.
const input = { temp: 28.5, amps: 5, limit: 10, plugged: true };

// DS18B20: answers the same 1-Wire commands as the real sensor.
class HeatSensor {
  constructor() { const r = [0x28, 1, 2, 3, 4, 5, 6]; this.rom = [...r, crc8(r)]; this.latched = 85; this.st = 'idle'; this.out = []; this.inb = []; }
  bit(i) { return (this.rom[i >> 3] >> (i & 7)) & 1; }
  reset() { this.st = 'rom'; this.inb = []; this.out = []; }
  rx(b) {
    if (this.st === 'search') {
      if (b !== this.bit(this.i)) { this.st = 'idle'; return; }
      if (++this.i === 64) { this.st = 'func'; this.inb = []; } else this.out = [this.bit(this.i), 1 - this.bit(this.i)];
      return;
    }
    if (this.st === 'idle') return;
    this.inb.push(b);
    if (this.st === 'match') {
      if (this.inb.length === 64) { this.st = this.inb.every((v, i) => v === this.bit(i)) ? 'func' : 'idle'; this.inb = []; }
      return;
    }
    if (this.inb.length < 8) return;
    const c = this.inb.reduce((a, v, i) => a | v << i, 0); this.inb = [];
    if (this.st === 'rom') {
      if (c === 0xf0) { this.st = 'search'; this.i = 0; this.out = [this.bit(0), 1 - this.bit(0)]; }
      else this.st = c === 0x55 ? 'match' : c === 0xcc ? 'func' : 'idle';
      return;
    }
    if (c === 0x44) this.latched = input.temp;
    if (c === 0xbe) {
      const v = Math.round(this.latched * 16) & 0xffff, s = [v & 255, v >> 8, 75, 70, 0x7f, 255, 12, 16];
      this.out = []; for (const x of [...s, crc8(s)]) for (let i = 0; i < 8; i++) this.out.push((x >> i) & 1);
    }
    this.st = 'idle';
  }
}

let cpu, B, D, adc, fb, fbDirty, edges, lastEdge, period, line, status;
function boot() {
  cpu = new A.CPU(prog);
  B = new A.AVRIOPort(cpu, A.portBConfig); new A.AVRIOPort(cpu, A.portCConfig); D = new A.AVRIOPort(cpu, A.portDConfig);
  for (const t of [A.timer0Config, A.timer1Config, A.timer2Config]) new A.AVRTimer(cpu, t);
  adc = new A.AVRADC(cpu, A.adcConfig);
  new A.AVRWatchdog(cpu, A.watchdogConfig, new A.AVRClock(cpu, F));
  const u = new A.AVRUSART(cpu, A.usart0Config, F);
  line = ''; status = null;
  u.onByteTransmit = b => {
    if (b !== 10) { line += String.fromCharCode(b); return; }
    const p = line.trim().split(','); line = '';
    if (p.length === 6 && p[0] !== 'seconds') status = { state: p[4], mode: p[5] };
  };
  for (const p of [2, 3, 4]) D.setPin(p, true);
  lastEdge = 0; period = 0;
  B.addListener((v, o) => { if ((v ^ o) & v & 1) { period = cpu.cycles - lastEdge; lastEdge = cpu.cycles; } });

  // 1-Wire bus on pin 2
  const ds = new HeatSensor(); let low = 0, isLow = false, reading = false, hold = 0;
  const upd = () => D.setPin(2, cpu.cycles >= hold);
  const pull = us => { hold = cpu.cycles + us * 16; upd(); cpu.addClockEvent(upd, us * 16 + 1); };
  D.addListener(() => {
    const l = D.pinState(2) === 0; if (l === isLow) return; isLow = l;
    if (!input.plugged) return;
    if (l) { low = cpu.cycles; reading = ds.out.length > 0; if (reading && ds.out.shift() === 0) pull(30); return; }
    const us = (cpu.cycles - low) / 16;
    if (us > 400) { ds.reset(); cpu.addClockEvent(() => pull(120), 480); } else if (!reading) ds.rx(us < 20 ? 1 : 0);
  });

  // OLED on the I2C bus
  fb = new Uint8Array(1024); fbDirty = true;
  const tw = new A.AVRTWI(cpu, A.twiConfig, F); let pg = 0, col = 0, mode = -1, arg = 0;
  const later = f => cpu.addClockEvent(f, Math.round(9 * F / tw.sclFrequency));
  const oneArg = new Set([0x20, 0x81, 0xa8, 0xd3, 0xd5, 0xd9, 0xda, 0xdb, 0x8d]);
  tw.eventHandler = {
    start: () => cpu.addClockEvent(() => tw.completeStart(), 160),
    stop: () => cpu.addClockEvent(() => tw.completeStop(), 160),
    connectToSlave: a => { mode = -1; later(() => tw.completeConnect(a === 0x3c)); },
    readByte: () => later(() => tw.completeRead(255)),
    writeByte: v => {
      if (mode < 0) mode = v;
      else if (mode === 0x40) { fb[pg * 128 + (col & 127)] = v; col++; fbDirty = true; }
      else if (arg) arg--;
      else if (oneArg.has(v)) arg = 1;
      else if ((v & 0xf8) === 0xb0) pg = v & 7;
      else if (v < 16) col = (col & 0xf0) | v;
      else if (v < 32) col = (col & 15) | ((v & 15) << 4);
      later(() => tw.completeWrite(true));
    }
  };
}

const PEAK = Math.SQRT2 / 2000 * 33, W = 2 * Math.PI * 50 / F;  // SCT-013-000 with a 33 ohm burden, 50 Hz
function run(seconds) {
  const end = cpu.cycles + seconds * F; let next = 0;
  while (cpu.cycles < end) {
    A.avrInstruction(cpu); cpu.tick();
    if (cpu.cycles >= next) {
      next = cpu.cycles + 400;
      adc.channelValues[0] = Math.max(0, Math.min(5, 2.5 + input.amps * PEAK * Math.sin(W * cpu.cycles)));
      adc.channelValues[1] = (input.limit - 2) / 14 * 4.995;
    }
  }
}

let lastWall = performance.now(), speed = 1;
let send;
function frame() {
  const now = performance.now(), want = Math.min((now - lastWall) / 1000, 0.08), real = (now - lastWall) / 1000;
  lastWall = now; run(want);
  if (real > 0) speed = speed * 0.95 + (want / real) * 0.05;
  const playing = cpu.cycles - lastEdge < F / 200 && period > 0;
  const msg = { green: D.pinState(5) === 1, yellow: D.pinState(6) === 1, red: D.pinState(7) === 1, hz: playing ? Math.round(F / period) : 0, status, time: cpu.cycles / F, speed };
  if (fbDirty) { msg.screen = fb.slice(); fbDirty = false; }
  send(msg);
  setTimeout(frame, 12);
}
// Starts the Uno. send gets each update; the returned function takes the page's messages.
export function start(to) {
  send = to; boot(); frame();
  return d => {
    if (d.set) Object.assign(input, d.set);
    if (d.pin) D.setPin(d.pin, !d.down);
    if (d.reset) boot();
  };
}
if (typeof WorkerGlobalScope !== 'undefined') { const take = start(m => postMessage(m)); onmessage = e => take(e.data); }
