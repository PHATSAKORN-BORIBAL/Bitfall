# Performance

Measured with `bitfall bench` on the build machine (2 virtual cores, Intel Xeon,
clang 18, `-O3`). One run on shared hardware, so expect variation of several
percent; the "cycles simulated" column is exact and machine-independent.

## Campaign engine

The same 420 faults (70 per target, `watchdog` profile, one mission set, one
thread), with shortcuts added one at a time.

<!-- begin:engine -->
| Engine | Cycles simulated | Time | Less work |
|---|---|---|---|
| Reset to touchdown, every time | 1,982 M | 33.1 s | 1.0x |
| + start from the snapshot before the fault | 1,016 M | 17.2 s | 2.0x |
| + stop when the state is identical again | 558 M | 9.8 s | 3.6x |
| + ignore state that is provably dead | 305 M | 5.5 s | 6.5x |
| + skip memory faults with a known answer | 299 M | 5.4 s | 6.6x |
<!-- end:engine -->

`tests/campaign.cpp` runs the first and last row on the same fault lists for six
configurations, single and double upsets, and requires identical outcome,
detection flag and detection latency for every fault.

**Importance sampling** comes on top. Only about 11% of (SRAM bit, cycle) pairs
are ever read again, and the access trace gives that share exactly. Sampling only
those and weighting back means no sample is spent on a fault whose result is
already known: for the same number of samples the SRAM confidence interval is
roughly a third as wide for losses and an eighth as wide for silent errors.

## Simulator

<!-- begin:speed -->
| Profile | Simulated cycles per second | One 25 s mission |
|---|---|---|
| No protection | 60 M | 78 ms |
| ECC + shadow registers | 57 M | 167 ms |
| ECC + lockstep cores | 30 M | 173 ms |
<!-- end:speed -->

While the processor sleeps, its state is static, so the loop jumps to the next
event. The unprotected firmware is idle about 62% of the time, which is why a
25-second flight takes well under a tenth of a second.

## Tried and rejected

Bottleneck guesses that measurement did not support. The state hash was identical
in every case, only speed was in question.

| Idea | Expected | Measured (unprotected profile) | Decision |
|---|---|---|---|
| Table-driven instruction classes | fewer comparisons per stage | 60.8 to 60.7 M cycles/s | kept, for readability only |
| Do not clear the bus record each cycle | less memory traffic | 60.7 to 60.5 | kept, simpler invariant |
| Run the core from a local copy between events | registers instead of memory | 60.5 to 64.0, but lockstep 29.9 to 28.2 | rejected: a second code path for 6% |
| Copy pipeline latches field by field | avoid store-forwarding stalls | 60.5 to 60.1 | rejected |
| `-march=native` | better code | 60.5 to 37.8 | rejected, and it would make builds machine-dependent |

The model spends its time on data-dependent branches that follow the simulated
program. The large gains came from simulating less, not from simulating faster.
