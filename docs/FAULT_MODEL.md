# Fault model and statistics

## What is simulated

A single-event upset inverts one stored bit (or two adjacent ones with
`--double`) at a random clock cycle. Everything after that is ordinary execution.

| Target | Bits (one core) | Contents |
|---|---|---|
| `ram` | 131,072 | all of SRAM |
| `ecc-bits` | 28,672 | check bits, present only with ECC |
| `regfile` | 992 | x1-x31 |
| `pipeline` | 435 | the four latches between stages |
| `csr` | 415 | trap, interrupt and PMP registers, privilege mode |
| `pc` | 30 | fetch address |
| `devices` | 160 | timer compare, watchdog deadline, actuator latches |

With lockstep both cores are targets. Each target is sampled separately and
uniformly over (bit, cycle), so rare but important structures are not drowned out
by SRAM.

## Outcomes

| Outcome | Meaning |
|---|---|
| masked | landed; every actuator command and telemetry word identical to the fault-free flight |
| recovered | landed, and some mechanism noticed the fault |
| deviated | landed, output differed, nobody noticed |
| lost | crashed, tipped over, missed the pad or timed out |

*Silent* counts deviated flights plus losses without any detection.

## Critical bits

Percentages mislead when a protection changes the size of the chip or the length
of the program: extra redundancy is also extra surface to hit
([Schirmeier's thesis](https://eldorado.tu-dortmund.de/items/add700aa-b540-4161-8816-bafed2346d0f/full)
makes this point for software redundancy). Results are therefore given as

```
critical bits = sum over targets of  bits(target) x P(bad outcome | upset in target)
```

the average number of bits that would, if hit right now, cause the outcome.
Multiplied by an upset rate per bit it gives a failure rate, so it plays the role
of a device cross-section. All profiles fly the same mission, so exposure time is
equal.

## Confidence

Proportions use 95% Wilson intervals; the half-widths of independent targets are
combined in quadrature. Zero observed losses therefore still carry an upper
bound. The need to state error and confidence for fault-injection samples is
argued by [Leveugle et al., DATE 2009](https://hal.archives-ouvertes.fr/hal-00386107).

For SRAM without ECC, samples are drawn only from (bit, cycle) pairs whose next
access is a read, and weighted by the exact share of such pairs. A test checks
the weighted estimate against plain uniform sampling.

## What is not modelled

- Transients in combinational logic, latch-up, total dose, stuck-at faults.
- Upsets in flash, in the ECC logic or in the lockstep comparator.
- Clock and power faults, and correlated hits in both lockstep cores.
- Real particle spectra. Storm rates are per-bit rates chosen to stress the
  system within one 25-second flight. For scale: a 1986 instrument with eight
  64-Kbit SRAMs in geostationary orbit was
  [predicted to see 18 soft errors per day](https://ui.adsabs.harvard.edu/abs/1986spte.conf..905S/abstract),
  about 0.0004 upsets per Mbit per second. The mildest storm here is 1.
