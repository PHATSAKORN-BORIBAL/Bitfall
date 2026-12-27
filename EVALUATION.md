# Evaluation

Self-assessment by the author (an AI assistant), so treat the scores as an
opinion. The evidence column is what can be checked.

## Scores

| Criterion | Max | Score | Evidence | Why not full marks |
|---|---|---|---|---|
| Engineering complexity | 15 | 13 | Pipeline, SoC, kernel, assembly transformer, campaign engine and web lab, all working together | Single-issue in-order core, no caches, one workload |
| Innovation | 10 | 7 | RV32E ABI as a free shadow bank; two landers under one radiation stream; the tool improved its own firmware | Every ingredient exists in the literature |
| Code quality | 10 | 8 | `-Wall -Wextra -Wshadow -Wconversion -Werror`; no third-party runtime code; core without allocation | `web/app.js` is one long file; line lengths are generous |
| System architecture | 10 | 9 | One flat state struct gives snapshots, rewind, forking and native/WebAssembly equality | Register map is duplicated in C and C++ (a test compares them) |
| Functional correctness | 15 | 13 | 41 million instructions equal to an independent model; shortcuts equal to brute force | Official RISC-V tests not run; both models share one author's reading of the manual |
| Performance | 10 | 8 | See [PERFORMANCE.md](docs/PERFORMANCE.md) | Raw simulator speed is ordinary, four of five micro-optimisations brought nothing |
| Testing and reliability | 10 | 9 | Unit, fuzz, co-simulation, statistical, WebAssembly, browser, sanitizer and planted-bug tests; three planted bugs survived at first and led to new tests | GitHub Actions workflow never executed on GitHub |
| Practical applicability | 5 | 3 | Method transfers to real firmware | Not validated against hardware or beam data |
| UI/UX and demonstration | 5 | 4 | Single file, no installation, English and Thai, phone and desktop | Not tried with real users; only Chromium tested |
| GitHub documentation | 5 | 5 | README in two languages, architecture, fault model, results, log; tables generated from data | |
| Portfolio value | 5 | 4 | Visible in seconds, deep on inspection | Value depends on the owner being able to explain it |
| **Total** | **100** | **83** | | |

## Test record

<!-- begin:tests -->
| Check | Result | Command |
|---|---|---|
| Component and system tests | 19 of 19 pass | `make test` |
| Random programs against the reference simulator | 21,000 programs, 43.3 million instructions, 3.6 million exceptions, 419,000 interrupts, 0 mismatches | `make test` |
| Whole missions against the reference simulator | 11.2 million instructions, 0 mismatches | `make test` |
| Campaign engine | 7 of 7 pass; 885 faults equal to brute force, 500 more against the engine without liveness | `make test` |
| Hardening pass and command line | 12 of 12 pass | `make test` |
| WebAssembly against native | 24 missions bit-identical, 12 of them with faults | `make test` |
| Browser experiment engine | 6 of 6 pass | `make test` |
| Browser, end to end | 5 of 5 pass in Chromium | `make e2e` |
| Address, undefined-behaviour and thread sanitizers | no findings | `make sanitize` |
| Planted bugs | 22 of 22 caught | `make mutants` |
| Published campaign repeated with the final build | `ecc` profile, 14,000 injections, identical JSON | `bitfall campaign --config ecc --n 2000` |
<!-- end:tests -->

## Tested

- CPU model, ECC, PMP, watchdog, lockstep, kernel isolation and restart.
- All campaign shortcuts, statistics helpers, thread independence.
- Command line, including 16 kinds of invalid input.
- Web page in Chromium: opening flight, bit clicking, rewind, single step, Thai,
  360 to 1280 px, light and dark.

## Simulated, not real

- The chip, the spacecraft, the sensors and the radiation. Upset rates are
  accelerated by a factor of thousands.

## Not tested

- The GitHub Actions workflows on GitHub (syntax was checked, commands were run
  locally).
- Firefox, Safari, screen readers.
- Windows and macOS builds. WSL is expected to work and was not tried.
- The official RISC-V architectural test suite.
- Agreement with radiation measurements on real parts.

## Not achieved

- Shadow registers do not cover the program counter: about 5% of upsets there
  still change the output unnoticed.
- Peripheral registers are unprotected in every profile.
