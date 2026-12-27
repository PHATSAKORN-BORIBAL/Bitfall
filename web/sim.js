// Experiment: three copies of the flight computer in one WebAssembly instance.
//   0 = left, 1 = right, 2 = the same mission without radiation ("ghost").
// Every upset is applied to the same storage bit of machines 0 and 1 at the same
// instant. No DOM in this file, so tests/web_sim.mjs can run it in Node.
"use strict";

const CLOCK_HZ = 500000;
const SNAP_SECONDS = 0.25;
const TARGETS = ["ram", "ecc-bits", "regfile", "pipeline", "csr", "pc", "devices"];
const PROFILES = {
  bare: 0, watchdog: 2, isolated: 6, ecc: 7, shadow: 22, hardened: 23, lockstep: 15,
};
const FLYING = 0, LANDED = 1, CRASHED = 2, TIMEOUT = 3;

// Small deterministic generator (mulberry32) so a run can be replayed exactly.
function nextRandom(state) {
  state.s = (state.s + 0x6d2b79f5) >>> 0;
  let t = state.s;
  t = Math.imul(t ^ (t >>> 15), t | 1);
  t ^= t + Math.imul(t ^ (t >>> 7), t | 61);
  return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
}

class Experiment {
  constructor(exports) {
    this.w = exports;
    this.slots = exports.snapshot_slots();
    this.reset({ left: "bare", right: "hardened", mission: 1, seed: 1, rate: 0 });
  }

  reset(options) {
    this.options = { ...this.options, ...options };
    const { left, right, mission } = this.options;
    this.cfg = [PROFILES[left], PROFILES[right], 0];
    for (let i = 0; i < 3; i++) this.w.init(i, this.cfg[i], mission);
    this.random = { s: (this.options.seed * 2654435761) >>> 0 };
    this.strikes = [];
    this.trails = [[], [], []];
    this.marks = [];
    this.nextArrival = this.drawArrival(0);
    this.saveSnapshot();
  }

  get rate() { return this.options.rate; }
  set rate(perSecond) {
    this.options.rate = perSecond;
    this.nextArrival = this.drawArrival(this.time);
  }
  drawArrival(from) {
    return this.rate > 0 ? from - Math.log(1 - nextRandom(this.random)) / this.rate : Infinity;
  }

  // A machine stops its clock when its flight ends, so the later one is "now".
  get cycle() { return Math.max(this.w.cycle(0), this.w.cycle(1)); }
  get time() { return this.cycle / CLOCK_HZ; }
  get finished() { return this.w.done(0) && this.w.done(1); }

  // Advances both machines to `cycle`, applying upsets on the way.
  runTo(cycle) {
    while (!this.finished && this.cycle < cycle) {
      const snapAt = this.marks.length * SNAP_SECONDS * CLOCK_HZ;
      const hitAt = Math.max(Math.ceil(this.nextArrival * CLOCK_HZ), this.cycle);
      const stop = Math.min(cycle, snapAt, hitAt);
      for (let i = 0; i < 3; i++) this.w.run_until(i, stop);
      if (this.finished) break;
      if (stop === snapAt) this.saveSnapshot();
      if (stop === hitAt) { this.randomStrike(); this.nextArrival = this.drawArrival(hitAt / CLOCK_HZ); }
      if (stop === cycle) break;
    }
  }
  advance(seconds) { this.runTo(this.cycle + Math.round(seconds * CLOCK_HZ)); }

  // One cycle at a time, for watching the pipeline.
  stepCycle() {
    for (let i = 0; i < 3; i++) this.w.step(i);
  }

  randomStrike() {
    // Bits are hit in proportion to how many there are; both computers have these.
    let total = 0;
    const sizes = TARGETS.map((_, t) => this.w.bits_in(t, 0));
    for (const n of sizes) total += n;
    let pick = Math.floor(nextRandom(this.random) * total), t = 0;
    while (pick >= sizes[t]) pick -= sizes[t++];
    this.strike(t, pick);
  }
  strike(target, bit) {
    for (let i = 0; i < 2; i++) if (!this.w.done(i)) this.w.strike(i, target, bit);
    this.strikes.push({ time: this.time, target, bit });
  }

  // ---- Rewind ----
  saveSnapshot() {
    const slot = this.marks.length;
    if (slot >= this.slots) return;
    this.w.save(slot);
    for (let i = 0; i < 3; i++) this.trails[i].push([this.w.plant(i, 0), this.w.plant(i, 1)]);
    this.marks.push({ random: this.random.s, next: this.nextArrival, strikes: this.strikes.length });
  }
  rewind(seconds) {
    const slot = Math.max(0, Math.min(this.marks.length - 1, Math.floor(seconds / SNAP_SECONDS)));
    const mark = this.marks[slot];
    this.w.load(slot);
    this.random.s = mark.random;
    this.nextArrival = this.rate > 0 && mark.next === Infinity ? this.drawArrival(this.time) : mark.next;
    this.strikes.length = mark.strikes;
    this.marks.length = slot + 1;
    for (const t of this.trails) t.length = slot + 1;
  }

  // ---- Views ----
  text(length) {
    return new TextDecoder().decode(new Uint8Array(this.w.memory.buffer, this.w.text_ptr(), length));
  }
  symbol(i, addr) { return this.text(this.w.symbol(this.cfg[i], addr)); }
  disassemble(word, pc) { return this.text(this.w.disassemble_at(word, pc)); }
  ram(i) { return new Uint32Array(this.w.memory.buffer, this.w.ram(i), 4096); }
  regs(i) { return new Uint32Array(this.w.memory.buffer, this.w.regs(i), 32); }
  plant(i) {
    const p = (k) => this.w.plant(i, k);
    return { x: p(0), y: p(1), vx: p(2), vy: p(3), tilt: p(4), fuel: p(6), throttle: p(7), flight: this.w.flight(i) };
  }
  events(i, limit) {
    const total = this.w.event_count(i), out = [];
    for (let n = Math.max(0, total - 64); n < total; n++) {
      const [kind, pc, info, info2] = [0, 1, 2, 3].map((k) => this.w.event(i, n, k) >>> 0);
      out.push({ time: this.w.event_cycle(i, n) / CLOCK_HZ, kind, pc, info, info2 });
    }
    return out.slice(-limit);
  }
}

if (typeof module !== "undefined") module.exports = { Experiment, PROFILES, TARGETS, CLOCK_HZ, LANDED, CRASHED };
