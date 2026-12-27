# How this project was chosen

Ten ideas were scored before any code was written. The scores are the author's
own judgement, not measurements.

Criteria and maximum points: novelty 15, computer-engineering depth 20, useful
complexity 10, practical use 15, GitHub appeal 10, demonstrability 10,
feasibility here 10, room to grow 10.

| # | Idea | Nov | Depth | Cplx | Use | Appeal | Demo | Feas | Grow | Total |
|---|---|---|---|---|---|---|---|---|---|---|
| 1 | **Radiation fault-injection lab for a RISC-V flight computer** | 14 | 19 | 9 | 13 | 9 | 10 | 8 | 9 | **91** |
| 2 | Time-travel debugger and schedule explorer for an RTOS | 13 | 18 | 9 | 12 | 8 | 7 | 7 | 9 | 83 |
| 3 | Raft store under deterministic simulation with a linearizability checker | 10 | 16 | 9 | 14 | 8 | 7 | 9 | 9 | 82 |
| 4 | Systolic-array accelerator simulator with a small model compiler | 11 | 18 | 9 | 11 | 8 | 7 | 7 | 8 | 79 |
| 5 | Out-of-order RISC-V core visualiser | 9 | 19 | 9 | 8 | 8 | 9 | 8 | 8 | 78 |
| 6 | Hardware description language with in-browser waveforms | 9 | 18 | 9 | 11 | 8 | 8 | 7 | 8 | 78 |
| 7 | Drone autopilot with RTOS, software in the loop | 9 | 16 | 8 | 13 | 8 | 9 | 7 | 8 | 78 |
| 8 | Cache side-channel defence laboratory | 12 | 17 | 8 | 10 | 8 | 7 | 7 | 8 | 77 |
| 9 | Crash-consistent storage engine with a fault checker | 8 | 16 | 8 | 14 | 6 | 5 | 9 | 8 | 74 |
| 10 | User-space TCP/IP stack with a network emulator | 8 | 16 | 8 | 12 | 6 | 6 | 8 | 7 | 71 |

**Why the first one won.** A visitor understands it in seconds (one bit flips,
the spacecraft crashes or lands), yet explaining *why* it survived needs
computer architecture, operating systems, compilers, coding theory, control and
statistics at once. Ideas 2 and 3 are as deep but much harder to show.

**Why it was feasible.** The available clang could target both RISC-V (for real
firmware) and WebAssembly (for a demo without installation), so nothing had to
be downloaded.
