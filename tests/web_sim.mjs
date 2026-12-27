// The browser experiment engine, run headless in Node.
import { readFileSync } from "node:fs";
import { createRequire } from "node:module";
import assert from "node:assert/strict";
import { fileURLToPath } from "node:url";

const root = fileURLToPath(new URL("..", import.meta.url));
const { Experiment, LANDED, CRASHED, CLOCK_HZ } = createRequire(import.meta.url)(root + "web/sim.js");
const { instance } = await WebAssembly.instantiate(readFileSync(root + "build/bitfall.wasm"), {});
const lab = new Experiment(instance.exports);
const hash = (i) => `${lab.w.hash_hi(i) >>> 0}:${lab.w.hash_lo(i) >>> 0}`;
const test = (name, fn) => { fn(); console.log("  ok   " + name); };

test("a flight without radiation follows the ghost", () => {
  lab.reset({ left: "bare", right: "lockstep", mission: 4, seed: 1, rate: 0 });
  lab.runTo(1e9);
  assert.equal(lab.w.flight(0), LANDED);
  assert.equal(lab.w.flight(1), LANDED);
  assert.deepEqual(lab.plant(0), lab.plant(2));
});
test("the opening scenario shows what the page claims", () => {
  lab.reset({ left: "bare", right: "hardened", mission: 1, seed: 78, rate: 8 });
  lab.runTo(1e9);
  assert.equal(lab.w.flight(0), CRASHED);
  assert.equal(lab.w.flight(1), LANDED);
  // The same hit halts the left computer and only restarts one task on the right.
  const halt = lab.events(0, 64).find((e) => e.kind === 9), restarts = lab.events(1, 64).filter((e) => e.kind === 8);
  assert.ok(restarts.some((e) => Math.abs(e.time - halt.time) < 0.05));
});
test("early alarms are still in the log after hundreds of hits", () => {
  lab.reset({ left: "bare", right: "hardened", mission: 1, seed: 39, rate: 8 });   // halts at 1.4 s
  lab.runTo(1e9);
  assert.ok(lab.strikes.length > 100);
  const halt = lab.events(0, 64).find((e) => e.kind === 9);
  assert.ok(halt && halt.time < 1.5);
  assert.equal(lab.w.alarm_raised(0), 1);
});
test("frame rate does not change the result", () => {
  const options = { left: "watchdog", right: "ecc", mission: 2, seed: 7, rate: 16 };
  lab.reset(options); lab.runTo(1e9);
  const once = [hash(0), hash(1), lab.strikes.length];
  lab.reset(options); while (!lab.finished) lab.advance(0.0173);
  assert.deepEqual([hash(0), hash(1), lab.strikes.length], once);
});
test("rewinding and flying on repeats history exactly", () => {
  lab.reset({ left: "bare", right: "hardened", mission: 3, seed: 5, rate: 8 });
  lab.runTo(15 * CLOCK_HZ);
  const before = [hash(0), hash(1), lab.strikes.length];
  lab.rewind(6.3);
  assert.equal(lab.time, 6.25);
  lab.runTo(15 * CLOCK_HZ);
  assert.deepEqual([hash(0), hash(1), lab.strikes.length], before);
});
test("the rewind buffer survives the longest possible mission", () => {
  lab.reset({ left: "bare", right: "bare", mission: 1, seed: 3, rate: 128 });
  lab.runTo(1e9);
  assert.ok(lab.finished);
  lab.rewind(1e9); lab.rewind(0);
  assert.equal(lab.time, 0);
});
