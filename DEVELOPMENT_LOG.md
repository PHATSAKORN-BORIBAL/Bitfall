# Development log

What was built, what went wrong, and what the evidence said. Everything happened
on 27 December 2026 in one autonomous session of an AI assistant (Claude); the
git history follows the same order.

## Building version 1

| Problem | How it showed | Cause and fix | Result |
|---|---|---|---|
| Lander missed the pad by 112 m | first flight | Lateral gain saturated the tilt limit while the engine idled. Replaced by a braking-curve law like the vertical one, with a minimum vertical thrust | misses pad by 0.02 m on mission 1; 200 of 200 missions land |
| A task restarted on every boot without any fault | `task restarts 1` in a clean run | A task released mid-period was judged against a full period. A fresh task now gets one period of grace | 0 false restarts over 280 clean flights |
| Hardened firmware flew a slightly different path | a test demanding bit-identical commands failed (874 of 2,618 steps differed) | Tasks started whenever booting finished, which depends on code size. They now start at the first periodic tick | bit-identical in all 30 comparisons |
| Reference simulator disagreed on random program 1,070 | co-simulation | The *reference* accepted stores to device addresses that do not exist. Taught it the device map | 0 mismatches in 20,000 programs |

## Round 1: senior engineering review

| Finding | Evidence | Fix | After |
|---|---|---|---|
| **Out-of-range write.** The second bit of a double upset was `bit ^ 1`. For structures with an odd number of bits that is one past the end: a null pointer for pipeline latches, a neighbouring array for control registers | found by reading the code; 60-sample tests had not hit it | Neighbours are computed inside their word, register or bank, and `flip` refuses unknown bits | new test walks every bit of every target |
| Task isolation was assumed, not shown | no test covered it | New test samples the live protection registers while each task runs and probes the whole memory map | passes; breaking the permission table makes it fail |
| The test suite itself was untested | - | `tools/mutation_test.py` plants one bug at a time | First run: 15 of 21 caught, 3 did not compile, **3 survived**. After new tests: 22 of 22 |
| Three planted bugs survived: stopping one cycle late while idle, ignoring part of the lockstep comparison, declaring live registers dead | `make mutants` | Added an exact-stop test, a skipped-store lockstep test, and a liveness test with an odd snapshot period (the default period always lands in idle time, which had hidden the bug) | all three caught |
| Sanitizer target could not link | clang's runtime libraries were not installed | Sanitizer builds use GCC, whose runtimes are present; a second compiler agreeing is a bonus | no findings; same results from GCC and clang builds |
| Report percentages hide chip size | ECC adds 28,672 bits that can also be hit | Results are given as critical bits, not percentages | [FAULT_MODEL.md](docs/FAULT_MODEL.md) |

**Lesson.** Random sampling is a poor way to test boundaries. Boundaries that can
be enumerated should be.

## Round 2: performance and reliability

### Immortal spills: a weakness the tool found in its own firmware

`bitfall hotspots` ranked SRAM variables by how often a flipped bit loses the
vehicle. The top entry was unexpected: not the state estimate, but the **stack of
the guidance task**.

The task was one endless loop. The compiler hoisted constants and device
addresses out of it and, with only 16 registers, spilled them to the stack once.
Those words were then read 50 times a second and never written again, so a single
flipped bit stayed fatal for the rest of the flight.

The machine code confirms it: `gnc_main` stored 17 values to its stack before the
loop started and only read them afterwards.

*Fix:* each period runs in a `noinline` step function, so nothing but saved
registers survives between periods. The torque state is also clamped before use.

| | Before | After |
|---|---|---|
| Fatal SRAM bits (8,000 injections each, same seed) | 116.8 | 0 observed |
| Processor load, unprotected build | 37.7% | 38.0% |
| Safe landings with a watchdog at about 1,000 flips per flight | 67.5% | 100% (200 flights each) |
| Safe landings without protection at about 100 flips per flight | 56.5% | 79% |

**Lesson.** "Read-mostly for the whole mission" is the dangerous property, and
optimising compilers create it silently.

### Faster campaigns

Each step was accepted only after a test showed identical outcomes on identical
faults. Numbers and rejected attempts are in [PERFORMANCE.md](docs/PERFORMANCE.md).

### Failure simulation

Dead timer, wild program counter, uncorrectable memory error, diverging lockstep
cores and storms of up to about 10,000 flips per flight all end in a defined
state. No simulator crash under AddressSanitizer, UBSan and ThreadSanitizer.

## Round 3: product and portfolio review

| Finding | Evidence | Fix |
|---|---|---|
| **The page made a false claim.** An unprotected crash showed an empty log, so a line "No alarm was ever raised" was added. In fact the computer had halted 1.4 s into the flight; that alarm had been pushed out of a 64-entry log by about 100 records of harmless hits | a second look in a different viewer caught the alarm on screen before it vanished | Hits and repairs have their own log; the line now depends on a detection flag, not on an empty list; a regression test covers it. In 300 runs at this radiation level the unprotected computer was lost 89 times, only 6 of them without any alarm |
| Computer names under "Every bit" stayed stale after choosing another protection | end-to-end test failed | Labels update on every reset |
| Altitude and speed were white text on the white Moon | screenshot | Dark text on the ground |
| "Silently wrong" mixed flight-recorder entries with processor errors and hid what shadow registers do | the first results table showed 13,100 critical bits with and without them | Split by origin: memory and processor |
| Thai headlines broke in the middle of a word on phones | phone screenshot | Reworded the two sentences the browser's word splitter gets wrong |
| Memory labels overlapped on phones, and stayed English in Thai | phone screenshot | Fewer labels on narrow screens, labels re-rendered on language change |

### Measurement setbacks

- The first storm chart compared five protections that all sat at 100% after the
  firmware fix. The interesting comparison had become *before* against *after*, so
  the old firmware was rebuilt from git and flown through the same storms.
- The cloud machine restarted during those runs and an unfinished file was lost.
  The runs were repeated in small pieces that can resume.

**Lesson.** An empty log is not evidence of silence. The first explanation was
accepted because it made a good story.

## Known gaps

See "Limits" in the [README](README.md) and "Not tested" in
[EVALUATION.md](EVALUATION.md).
