<h1 align="center">Bitfall</h1>
<p align="center"><b>Flip one bit in a flight computer. Does the spacecraft survive?</b><br>
A radiation fault-injection lab for a RISC-V flight computer, from pipeline latches to a live web demo.</p>
<p align="center"><a href="README.th.md">ภาษาไทย</a> &nbsp;|&nbsp; <a href="docs/ARCHITECTURE.md">Architecture</a> &nbsp;|&nbsp; <a href="docs/RESULTS.md">Results</a> &nbsp;|&nbsp; <a href="DEVELOPMENT_LOG.md">Development log</a></p>

![Two landers under the same radiation. One hit halts the unprotected computer and it crashes; on the protected one the same hit only restarts a task.](docs/img/hero.png)

**Try it now:** open [`dist/index.html`](dist/index.html) in a browser. One file,
no installation, works offline.

## What is it?

Cosmic rays flip bits in computers. Bitfall simulates a small RISC-V flight
computer down to its pipeline latches, runs real flight software on it to land a
spacecraft, and lets you invert any of its 133,104 storage bits at any clock cycle.

- **In the browser**, two landers fly side by side under the same radiation with
  different protection. Click a bit in the live memory map, rewind time, step the
  pipeline cycle by cycle.
- **On the command line**, campaigns inject thousands of faults and report, with
  confidence intervals, which protection helps, against what, and at what cost.

![The live view: a map of all memory bits with recent hits marked, the register file with its shadow copy, and the five pipeline stages](docs/img/inside.png)

## What did it find?

![Share of safe landings against radiation level for four computers, one of them before and after the software fix](docs/img/storm.png)

"Critical bits" is the average number of bits that would, if hit right now, lose
the vehicle or silently change its output. Single-bit upsets, 95% intervals,
`< n` is an upper bound where nothing was observed.

<!-- begin:cost -->
| Computer | Loses the vehicle | Silent error from memory | Silent error from processor | Processor load |
|---|---|---|---|---|
| No protection | 276 ± 58 | 13,001 ± 220 | 42 ± 8 | 38% |
| Watchdog | 0.2 ± 15 | 13,001 ± 220 | 39 ± 8 | 38% |
| Watchdog + isolated tasks | 0 (< 29) | 13,032 ± 219 | 50 ± 9 | 40% |
| ECC memory | 0 (< 258) | 0 (< 258) | 46 ± 8 | 42% |
| Shadow registers | 0 (< 32) | 13,192 ± 295 | 5.1 ± 3 | 75% |
| ECC + shadow registers | 0 (< 258) | 0 (< 258) | 4.8 ± 2 | 77% |
| ECC + lockstep cores | 0 (< 258) | 0 (< 258) | 0 (< 5) | 42% |
<!-- end:cost -->

1. **A single upset almost never crashes a computer with a watchdog**, because this
   software can rebuild its state from the sensors within milliseconds. A watchdog
   does nothing against wrong answers.
2. **ECC removes silent memory errors, not processor errors.** Those need
   redundancy in the core: shadow registers cost about twice the processor time
   and no silicon, lockstep costs a second core and no time.
3. **The tool found a real weakness in its own flight software.** The compiler
   had moved constants out of the endless task loop and spilled them to the stack
   *once*. One flipped bit there stayed fatal for the rest of the flight. Moving
   each period's work into its own function, and clamping one state variable,
   removed every fatal SRAM bit that
   8,000 injections could find, for 0.3 points of processor load. Under heavy
   radiation (about 1,000 flips per flight) that change alone took the watchdog
   computer from 67.5% to 100% safe landings:

<!-- begin:hot -->
| Variable | Fatal bits before | After |
|---|---|---|
| `gnc stack` | 49 | 0 |
| `tcb` | 45 | 0 |
| `nav stack` | 14 | 0 |
| `torque_state` | 10 | 0 |
| **all SRAM** | **117** | **0** |
<!-- end:hot -->

4. **More redundancy is not always better.** At about 33,000 flips per flight,
   lockstep still lands 98% of flights and ECC 82%. Adding shadow registers brings
   ECC *down* to 73% (confirmed with 800 more flights each: 83% against 76%),
   probably because the doubled workload leaves less time to recover. Their value
   is catching wrong answers, not surviving storms.

All tables, including double-bit upsets and storms: [docs/RESULTS.md](docs/RESULTS.md).

## Quick start

Needs Linux (or WSL), `clang`, `lld` and `llvm` 18 or newer, `make`, `python3`,
and Node.js for the WebAssembly tests. No other packages.

```bash
sudo apt install clang lld llvm make python3 nodejs      # Ubuntu 24.04
make                                                     # firmware, CLI, web page
make test                                                # a few minutes

./build/bitfall fly --config hardened --trace
./build/bitfall inject --config bare     --target devices --bit 60 --at 15    # crashes
./build/bitfall inject --config watchdog --target devices --bit 60 --at 15    # recovers
./build/bitfall campaign --config bare,hardened --n 500
```

Full reference: [docs/CLI.md](docs/CLI.md). Reproduce the published numbers with
`make campaign`.

## How it works

```mermaid
flowchart LR
  SRC[Flight software<br/>C + assembly] -->|clang, RV32E| BASE[base image]
  SRC -->|+ harden.py| SHADOW[shadow-register image]
  BASE --> CPU[5-stage RV32IM<br/>pipeline model]
  SHADOW --> CPU
  CPU <--> BUS[bus, ECC SRAM, timer,<br/>watchdog, lockstep]
  BUS <-->|sensors, actuators| L[lander physics]
  RAY((bit flips)) -.-> CPU
  RAY -.-> BUS
```

| Engineering area | Where it shows |
|---|---|
| Computer architecture | [cycle-level pipeline](core/cpu.h) with forwarding, precise traps, PMP; [ECC](core/ecc.h); [lockstep checker](core/soc.h) |
| Operating systems, real-time | [preemptive kernel](firmware/kernel.c) with isolation, per-task restart and a supervised watchdog |
| Compilers | [hardening pass](tools/harden.py) that uses the RV32E ABI to get a free second register bank |
| Fault tolerance, statistics | [campaign engine](host/campaign.cpp): pruning, importance sampling, Wilson intervals |
| Verification | [independent reference simulator](tests/iss.h) compared after every instruction; planted-bug test of the tests |
| Performance | the same answers from [several times less work](docs/PERFORMANCE.md), proven equal to brute force |
| Control and simulation | [fixed-point guidance](firmware/gnc.c), deterministic [vehicle model](core/plant.h) |
| Web | [dependency-free page](web/app.js), simulator in WebAssembly, bit-identical to native |

## How is it different?

Fault-injection tools for processors exist, for example
[FAIL*](https://ess.cs.tu-dortmund.de/~hsc/Publications/files/EDCC-2015-Schirmeier.pdf)
and gem5 extensions such as [CHAOS](https://arxiv.org/abs/2602.02119). They are
aimed at researchers and far broader. Bitfall is small enough to read in an
evening, closes the loop from a flipped latch to a physical consequence, and
puts hardware, kernel and compiler protections side by side in one experiment
that anyone can run in a browser.

## Testing

| What | How |
|---|---|
| CPU | 20,000 random programs plus whole missions, every retired instruction, trap and interrupt compared with a second simulator |
| ECC | every single and every double flip of 2,034 words |
| Campaign engine | all shortcuts against brute force on identical fault lists |
| Firmware | every profile lands; protected builds give bit-identical actuator commands |
| WebAssembly | state hash equal to the native build, including during recovery |
| Failures | dead timer, wild program counter, double-bit errors, diverging cores |
| The tests themselves | `make mutants` plants bugs and expects each to be caught |
| Memory and thread safety | AddressSanitizer, UBSan, ThreadSanitizer via `make sanitize` |
| Web page | `make e2e`, real Chromium |

Latest measured outcome: [EVALUATION.md](EVALUATION.md).

## Limits

- A simulation, not a beam test. The CPU model is cycle-level and
  self-consistent, not RTL of an existing chip.
- Only stored bits flip. Logic glitches, latch-up, stuck bits, flash and the ECC
  and comparator circuits themselves are out of scope.
- Not run against the official RISC-V architectural test suite.
- Radiation levels in the storm chart are thousands of times above natural ones.
- One workload. Other software would give other numbers.

## Roadmap

- Control-flow signatures for the shadow pass, to cover the program counter.
- Triple voting for the few peripheral registers nothing protects today.
- The same campaigns on an RTL core through Verilator, to validate the model.
- Run the official RISC-V architectural tests in CI.
- Load your own RV32E program in the browser.

## About this repository

Design, code, tests and text were produced by an AI assistant (Claude, by
Anthropic) working autonomously from a written brief, on 27 December 2026.
Numbers come from the committed tools and can be regenerated. Decisions, mistakes
and fixes are in the [development log](DEVELOPMENT_LOG.md).

License: not chosen yet; MIT is [proposed](LICENSE.proposed). See also
[contributing](CONTRIBUTING.md), [security](SECURITY.md),
[changelog](CHANGELOG.md).
