# Architecture

```mermaid
flowchart LR
  subgraph build [Build]
    C[Flight software<br/>C + assembly] -->|clang, RV32E ABI| S[assembly]
    S --> A1[base image]
    S -->|tools/harden.py| A2[shadow-register image]
  end
  subgraph core [core/ - header-only, freestanding C++20]
    CPU[5-stage RV32IM pipeline] <--> BUS[bus, ECC SRAM, timer,<br/>watchdog, lockstep checker]
    BUS <--> LANDER[lander physics]
    INJ[fault injector] -.flips stored bits.-> CPU
    INJ -.-> BUS
  end
  A1 --> CPU
  A2 --> CPU
  core --> CLI[bitfall CLI<br/>campaign, storm, hotspots]
  core --> WASM[WebAssembly] --> WEB[single-file web lab]
  ISS[independent reference ISS] ===|compared after every instruction| CPU
```

## One rule that shapes everything

The whole machine - CPU, memory, devices and vehicle - is one trivially copyable
struct without pointers ([core/machine.h](../core/machine.h)). That single
decision gives, for free:

| Need | Because state is one flat struct |
|---|---|
| Snapshot, rewind, fork a run | `memcpy` |
| "Is this faulty run back to normal?" | `memcmp` against the golden run |
| Prove native and WebAssembly builds agree | hash the bytes |
| Deterministic replay across threads | no shared state exists |

Counters and the event log sit after the compared region, so observing a run
can never change it.

## CPU model

Five stages (IF, ID, EX, MEM, WB), in order, one instruction per cycle at best.

- **Forwarding** from EX/MEM and MEM/WB into EX. A load followed by a dependent
  instruction costs one bubble, a taken branch two, `mul` one extra cycle, `div`
  32 extra.
- **Precise traps.** Memory access, CSR writes, exceptions and interrupts all
  commit in MEM. Everything older has left the stage and everything younger is
  squashed.
- **The instruction word travels with the instruction.** Each stage decodes what
  it needs from its own latch. A flipped latch bit therefore turns an `add` into
  whatever that bit pattern means, instead of hitting a simulator-only enum.
- **Privilege.** Machine and user mode, eight PMP entries (TOR, NA4, NAPOT),
  machine timer interrupt, `wfi`. Unsupported CSRs trap as illegal.

`wfi` parks in MEM and freezes the pipe. Because the core is then static, the run
loop jumps to the next timer, physics, scrub or watchdog event. A test proves the
jump equals stepping every cycle.

## Memory map

| Range | What | Notes |
|---|---|---|
| `0x00010000`, 32 KiB | Flash | read and execute; assumed immune to upsets |
| `0x00020000`, 16 KiB | SRAM | never executable; optional SEC-DED ECC and scrubber |
| `0x40000000` | Timer | `mtime`, `mtimecmp` |
| `0x40000100` | Sensors | Q16.16, latched together every 10 ms |
| `0x40000200` | Actuators | throttle, torque; keep their value across a CPU reset |
| `0x40000300` | Radio | telemetry words |
| `0x40000400` | Watchdog | 70 ms timeout |
| `0x40000500` | System | configuration straps, reset cause, event notes |

SRAM is split so that one PMP entry covers each owner: kernel, kernel stack,
mailboxes, NAV, GNC, TLM.

## Protection mechanisms

| Flag | Where | What it does | Modelled cost |
|---|---|---|---|
| `ecc` | hardware | Hamming(38,32) plus parity: fixes one flipped bit per word, detects two; a scrubber visits every word about once a second | 7 check bits per word, 1 extra cycle per load |
| `wdt` | hardware | resets the CPU when the two critical tasks stop completing | a counter |
| `isolate` | kernel | tasks in user mode behind PMP; a task that traps or overruns is restarted alone | PMP reload on each switch |
| `shadow` | build step | see below | roughly twice the processor load |
| `lockstep` | hardware | a second core runs in parallel; any difference in fetch address or bus transaction resets both | a second core |

## Flight software

A small preemptive fixed-priority kernel ([firmware/kernel.c](../firmware/kernel.c))
runs three periodic tasks: navigation (50 Hz), guidance (50 Hz) and telemetry
(10 Hz, lowest priority). Three design choices make it recover well:

- **Time is read, never counted.** The tick number is `mtime / 5000`, so it is
  right again immediately after a corrupted variable or a reset.
- **State is re-derivable.** After a restart navigation seeds itself from the
  sensors; guidance keeps only a slew-limited torque value, clamped on every use.
- **One function per period.** Nothing but the task's saved registers survives
  from one period to the next ([why](../DEVELOPMENT_LOG.md#round-2-performance-and-reliability)).

The kernel kicks the watchdog, and only if navigation *and* guidance have both
finished a period since the last kick.

## Shadow registers

RISC-V defines RV32E, an embedded variant with 16 registers instead of 32. The
firmware is compiled for that ABI but runs on a core that has all 32, so
`x16`-`x31` are guaranteed unused. [tools/harden.py](../tools/harden.py) rewrites
the compiler's assembly so that every `xN` has a twin `x(N+16)`:

```asm
add  a0, a1, a2            add  a0, a1, a2
                           add  x26, x27, x28       # same work on the twins
sw   a0, 0(s0)      ->     bne  a0, x26, fail       # compare before leaving the CPU
                           bne  s0, x24, fail
                           sw   a0, 0(s0)
```

`fail` is an `ebreak`; the kernel restarts the task. The idea of duplicating
instructions and comparing at stores is [SWIFT](https://collaborate.princeton.edu/en/publications/swift-software-implemented-fault-tolerance/)
(Reis et al., 2005). Using the RV32E ABI to obtain the second register bank
without touching the compiler is this project's twist; no claim is made that
nobody did it before. Control-flow signatures are not implemented, so a corrupted
program counter is only caught indirectly.

An unknown instruction stops the build: skipping it silently would falsify every
measurement.

## Campaign engine

See [FAULT_MODEL.md](FAULT_MODEL.md) for what is sampled and
[PERFORMANCE.md](PERFORMANCE.md) for what each shortcut saves.

1. Fly the mission once without faults, storing a snapshot every 20,000 cycles
   and recording every register and memory access.
2. For each fault, start from the last snapshot before it.
3. If the flipped memory bit is overwritten before it is read, or never read
   again, the result is already known (def/use pruning, as in
   [FAIL*](https://ess.cs.tu-dortmund.de/~hsc/Publications/files/EDCC-2015-Schirmeier.pdf)).
4. Otherwise simulate, and stop as soon as the machine differs from the golden
   run only in state whose next access is a write.

Worker threads pull faults from an atomic counter and never share a machine, so
results are identical for any number of threads.

## Repository map

| Path | Content |
|---|---|
| `core/` | simulator, header-only, no dependencies, no allocation |
| `firmware/` | kernel, tasks, linker script |
| `tools/` | hardening pass, image embedder, web builder, planted-bug test, report plots |
| `host/` | command line, campaign engine, benchmark |
| `web/` | browser lab |
| `tests/` | unit, co-simulation, campaign, tooling, WebAssembly and browser tests |
| `results/` | raw measured data used by the README and the web page |
