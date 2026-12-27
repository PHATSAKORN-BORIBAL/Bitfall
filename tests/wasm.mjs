// The WebAssembly build must behave bit-for-bit like the native one.
import { readFileSync } from "node:fs";
import { execFileSync } from "node:child_process";
import assert from "node:assert/strict";
import { fileURLToPath } from "node:url";

const root = fileURLToPath(new URL("..", import.meta.url));
const { instance } = await WebAssembly.instantiate(readFileSync(root + "build/bitfall.wasm"), {});
const w = instance.exports;
const hash = (i) => (w.hash_hi(i) >>> 0).toString(16).padStart(8, "0") + (w.hash_lo(i) >>> 0).toString(16).padStart(8, "0");
const native = (...args) => {
  try { return execFileSync(root + "build/bitfall", args, { encoding: "utf8" }); }
  catch (e) { return e.stdout; }                       // exit code 3 = vehicle lost
};
const nativeHash = (out) => /state hash (\w+)/.exec(out)[1];

let compared = 0;
for (const cfg of ["none", "wdt+isolate", "wdt+isolate+ecc+shadow", "wdt+isolate+ecc+lockstep"]) {
  const flags = { none: 0, ecc: 1, wdt: 2, isolate: 4, lockstep: 8, shadow: 16 };
  const bits = cfg.split("+").reduce((a, f) => a | flags[f], 0);
  for (const seed of [1, 2, 3]) {
    w.init(0, bits, seed);
    w.run_until(0, 1e9);
    assert.equal(hash(0), nativeHash(native("fly", "--config", cfg, "--seed", String(seed))), `${cfg} seed ${seed}`);
    compared++;
  }
  // ... and stay identical through a fault and whatever recovery follows.
  for (const [target, name, bit, at] of [[2, "regfile", 300, 7.0003], [5, "pc", 20, 9.0004], [6, "devices", 60, 11]]) {
    w.init(0, bits, 5);
    w.run_until(0, at * 500000);
    w.strike(0, target, bit);
    w.run_until(0, 1e9);
    const out = native("inject", "--config", cfg, "--seed", "5", "--target", name, "--bit", String(bit), "--at", String(at));
    assert.equal(hash(0), nativeHash(out), `${cfg} ${name}`);
    compared++;
  }
}
w.init(0, 7, 1);
w.run_until(0, 2e6); w.save(3); w.run_until(0, 4e6);
const later = hash(0);
w.load(3); w.run_until(0, 4e6);
assert.equal(hash(0), later, "rewind");
console.log(`  ok   ${compared} missions identical in WebAssembly and native code`);
