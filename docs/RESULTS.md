# Results

Measured with the tools in this repository on 27 December 2026. Regenerate with
`make campaign` and `python3 tools/report.py`. Definitions are in
[FAULT_MODEL.md](FAULT_MODEL.md). Everything here is simulation.

## Single-bit upsets

2,000 injections per target and profile, four missions. Critical bits, 95%
intervals; `< n` is an upper bound where nothing was observed. The 160 bits of
timer, watchdog and actuator registers are included in the loss column but not in
the two silent columns: 45 to 58 of them are silently critical in the protected
profiles (101 without a watchdog), because none of these mechanisms covers
peripheral registers.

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

The bounds `< 258` for ECC memory reflect the sample size, not an expected weakness:
SEC-DED repairs any single flipped bit by construction, and a unit test checks
every position. Two thousand samples simply cannot say more about 160,000 bits.

The large "silent error from memory" without ECC is dominated by the flight
recorder: 6 KiB of stored telemetry that is audited and reported long after it
was written. It does not affect the landing.

Shadow registers raise the number of *detected* faults well beyond the number of
harmful ones: many corrected values would never have mattered. Each detection
costs one task restart, which this software tolerates.

## Storms

Share of missions that land when upsets arrive continuously. 200 flights per
cell; profiles with more storage bits are hit proportionally more often.

<!-- begin:storm -->
| Bit flips per flight | 3 | 10 | 33 | 99 | 330 | 990 | 3,301 | 9,903 | 33,010 |
|---|---|---|---|---|---|---|---|---|---|
| No protection | 99.5% | 97.5% | 92.5% | 79% | 40% | 10% | 0% | 0% | 0% |
| Watchdog | 100% | 100% | 100% | 100% | 100% | 100% | 99.5% | 95.5% | 62.5% |
| Watchdog + isolated tasks | 100% | 100% | 100% | 100% | 100% | 100% | 99.5% | 99.5% | 84.5% |
| ECC memory | 100% | 100% | 100% | 100% | 100% | 100% | 99.5% | 97% | 81.5% |
| Shadow registers | 100% | 100% | 100% | 100% | 100% | 100% | 99.5% | 99.5% | 78% |
| ECC + shadow registers | 100% | 100% | 100% | 100% | 100% | 100% | 99.5% | 95.5% | 73% |
| ECC + lockstep cores | 100% | 100% | 100% | 100% | 100% | 100% | 100% | 99.5% | 98% |
<!-- end:storm -->

The drop from ECC to ECC + shadow registers in the last column was checked with 800
further flights each and another seed: 83.0% [80.2, 85.4] against 76.0%
[72.9, 78.8] ([raw output](../results/history/storm-extreme-check.txt)). The likely
reason is processor load, 77% against 42%, which leaves less slack to recover. That
explanation was not tested separately.

The same storms on the flight software as it was *before* the hotspot fix
(commit "record fragility baseline"):

<!-- begin:stormold -->
| Bit flips per flight | 3 | 10 | 33 | 99 | 330 | 990 | 3,301 | 9,903 | 33,010 |
|---|---|---|---|---|---|---|---|---|---|
| No protection | 97.5% | 93% | 82% | 56.5% | 13.5% | 0.5% | 0% | 0% | 0% |
| Watchdog | 99.5% | 99% | 98% | 94% | 84% | 67.5% | 54% | 60.5% | 45% |
| ECC memory | 100% | 100% | 100% | 99.5% | 100% | 97% | 95% | 93% | 76% |
<!-- end:stormold -->

## Double-bit upsets

Two adjacent bits flip together, which exceeds what SEC-DED can repair.

<!-- begin:double -->
| Computer | Loses vehicle (critical bits) | SRAM pair: recovered | SRAM pair: silent | SRAM pair: lost |
|---|---|---|---|---|
| Watchdog + isolated tasks | 0 (< 58) | 0.0% | 10.1% | 0.00% |
| ECC memory | 0 (< 514) | 96.1% | 0.0% | 0.00% |
| ECC + shadow registers | 0 (< 514) | 95.7% | 0.0% | 0.00% |
| ECC + lockstep cores | 0 (< 514) | 96.1% | 0.0% | 0.00% |
<!-- end:double -->

ECC detects the pair, the read traps, and the task or the computer restarts. What
matters is that the error is no longer silent.

## Hotspots before and after the firmware fix

`bitfall hotspots --config watchdog --n 8000`, same seed, before and after giving
each task a per-period function.

<!-- begin:hot -->
| Variable | Fatal bits before | After |
|---|---|---|
| `gnc stack` | 49 | 0 |
| `tcb` | 45 | 0 |
| `nav stack` | 14 | 0 |
| `torque_state` | 10 | 0 |
| **all SRAM** | **117** | **0** |
<!-- end:hot -->
