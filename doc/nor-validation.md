# NOR programming on SGOLD and SGOLD2

The [storage design](storage.md#reading-while-a-block-is-programmed) describes the read and
write paths. The [Intel and Spansion commands](hw/nor-flash.md#reading-beside-a-program),
[SGOLD flash mapping](hw/sgold-flash.md) and [part identification](hw/flash-chips.md) give the
stock evidence and the device-specific limits.

## What changes for a caller

A disk write still returns after verification and relocking. While a confirmed command runs,
FW89 can schedule another thread and let it read a different partition or die. A read in
the same partition can pause the program once, copy up to 2 KiB outside the target block
and resume the chip. A read in the target block waits. The filesystem still serializes
changes to a volume's index. Separate volumes can benefit even when they share one chip.

The HAL uses libnor for command sequencing, polling and read eligibility. FW89 keeps its
address guard, per-part command details and recovery rules. The [local patch](../hal/src/cfi/libnor.patch)
routes stores through the guard. Intel buffer loading can abort and retry at an IRQ checkpoint
where it has a safe abort address. IRQs remain enabled during the suspend wait and read.
The 200 µs limit covers acknowledgement, excluding the copy and resume. A missed deadline
disables further program suspension until restart. The writer handles a late reply.

Keep suspension gated by CFI capabilities and the supported Spansion ID. Volatile sector
unlock permission is a separate check. Leave erase suspension opt-in. Keep the updater,
apps installer, EXIT crash records and bounded EEPROM writes synchronous.

## Verified coverage

The unified images at `70558de6e` include main at `abe5475ba`. All tests here used
pmb887x-emu with disposable copies of the owner's fullflashes. Hardware timing is unverified.

| Family | Models passing the concurrent program test |
|---|---|
| SGOLD | S66, S65, SP65, CX65, CX70, M65, C65, C6V, C72, SL65, C75, ME75, CF75, CX75, M75, SK65 |
| SGOLD2 | EL71, E71, S75, S68, C81 |

All 21 standard profiles, eight replacement Spansion profiles and the S68 Intel pair
passed. The 30 runs checked 29,915 reads and 10,032 suspends. The writer read back each
file. All 369 protected write attempts were refused, bytes outside the permitted regions
matched and the tick counts were within one tick. SK65 exercised both dies. The host
checks covered 216 tests, with separate sanitizer runs for word lengths and EXIT padding.

### Latency and throughput

The low-level comparison uses the pre-libnor driver at `3af21e783` and the unified driver.
A reader requests a different block in the busy partition as a command starts. The IRQ
test shifts a deadline through the load and polling interval in 1 µs steps. All 10,240
programmed interrupts arrived. Peak delay measures time beyond the requested deadline.
The longest buffer load with interrupts masked is a separate measurement.

| Models | Mean reader wait, old → new | Peak IRQ delay, old → new |
|---|---:|---:|
| EL71, E71, S68 | 2,196 → 496 µs | 32 → 31 µs |
| S75 | 455 → 114 µs | 33 → 30 µs |
| C81 | 455 → 114 µs | 33 → 29 µs |

All 378 low-level CFI checks passed, including delivery of an interrupt before the reader
resumed the program. In OS traces, count a serviced interrupt only when the linked timer
handler acknowledges it between a matching chip suspend and resume. A short window can
contain zero ticks. The [monitor timestamp issue](emu-gaps/2026-12-29-monitor-io-timestamps.md)
prevents deriving absolute interrupt latency from monitor timestamps alone.

### Additional coverage on the earlier build

These results apply to `7343bf39e`, before firmware consolidation and the final buffer-load
optimization. They establish the scheduler's trade-offs. Repeat them for a release comparison.

- All 21 models passed the boot smoke test and 47 additional flash configurations passed
  programming checks. Thirty cuts during a suspended command and 100 randomized cuts on
  SGOLD2 passed recovery checks. Interrupted file and settings updates kept a complete
  previous or new version.
- Against the pre-libnor firmware, median file replacements per second fell 3.47% across
  21 models. A 192 KiB write workload took 5.7% longer with a periodic reader and 31.7%
  longer with a continuous reader. With 10 ms between reads, the sum of per-phone median
  1 KiB reads completed inside writes rose from zero to 2,995. The benefit is earlier access
  for readers, at a cost to write throughput.
- All 42 MP3 and WAV comparisons with the radio enabled passed without detected breaks or
  buffer underruns. Thirty-three aligned recordings matched exactly.
- The local speech test passed on 25 of 30 profiles. In 14 matched write and idle intervals
  across E71, EL71, S75, S66, CF75 and SK65, each group carried 1,186 speech frames with
  zero flagged control blocks. Two intervals missed the 120 ms matching tolerance and one
  call lost the base station. These samples do not establish real call quality.
- All 21 models installed and verified an update in at least one language. Of 41 attempted
  update cases, 40 passed including four English retries. The remaining case needs a CX75
  card slot.

## Reproduction and remaining checks

Use a prepared worktree and the `FW89_FULLFLASH_*` variables in the [hardware kit](development.md#the-hardware-kit).
The test driver creates writable copies. Never point an emulator's writable flash option
at an original. The [test guide](testing.md) covers test selection and prerequisites.

```sh
CHECK_TESTS="nor-program nor-program-spansion nor-program-intel-pair" scripts/check.sh build emu
CHECK_TESTS="sgold-playback-nor playback-nor playback-nor-spansion" scripts/check.sh build emu
CHECK_TESTS="nor-program-call" scripts/check.sh build emu
CHECK_TESTS="nor-data sgold-cut sgold-storage sgold-storage-ram ramboot-stock" scripts/check.sh build emu
CHECK_TESTS="update-ram-data update-ram-card" scripts/check.sh build emu
```

- **Unified firmware.** Repeat the extended boot, alternate-chip, power-cut, playback, call,
  update and throughput comparisons on the three unified images. Only EL71 completed the
  separate smoke repeat and seven profiles completed the additional chip trace repeat.
  Build the SGOLD RAM image and all five SGOLD2 RAM images before checking installed and
  cable storage, replacement parts, three internal and two card updates from RAM.
  Use fresh matching VM inputs for the comparison builds. A pre-consolidation cached VM
  has different headers. The coordinator's full check and layout recording remain separate.
- **Radio.** Use the private test network alone. Retry CX70 registration after resolving
  [PMB6270 uplink timing](emu-gaps/2026-12-27-gsm-pmb627x-uplink-delay.md). C6V and C72
  exhausted base station restarts. The standard S65 and the E71 with replacement Spansion
  dies lost the station during the test. See [TRX clock skew](emu-gaps/2026-12-16-gsm-trx-clock-skew.md).
- **Updates.** On the 130 × 130 C65, C6V, C72 and SL65, the Russian progress screen fails
  before writing. The C65 failure also occurs with the old driver. Both allocations succeed,
  then [the update UI](../ui/sdk/update.c) requests a zero-height screenshot. Recheck after
  fixing the display layout. The [CX75 card slot](emu-gaps/2026-12-13-s66-mmc.md) needs
  emulator support.
- **Hardware.** The supplied M65 v58 image did not answer the cable preloader. Verify stock
  cable boot with a compatible base. The owner should confirm suspend timing, interrupt
  delivery, power loss recovery and relocking on Intel M18, extended Intel and Spansion
  handsets before broadening the supported parts.
