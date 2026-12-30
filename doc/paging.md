# Demand paging of RAM-boot images

A RAM-boot image normally keeps all its code in SDRAM. With the same image on the memory card, FW89
loads the optional libraries' read-only pages from the card on demand and gives their memory to the
heap. This describes the image layout, the fault path, the rules for paged code and the
measurements ([D89](decisions.md)). Flash images run in place and don't page. The code is
`os/nuttx/arch/pmb887x/pmb887x_paging.c` with `platform/include/platform/paging.h`.

## What is paged

Code and read-only data of built-in libraries, javad, `/rom`'s MIDP classes,
the UI's fonts and images, the audio codecs, Mbed TLS and its root certificates, the picture
decoders, and About's licence texts. The linker selects members of `PAGED` in `ld.script` that
are part of the running image. Packages loaded separately from the card, including Java's VM and
FFmpeg, are outside this mapping.

Everything else stays in RAM: NuttX, the vectors and abort handler, hal and platform (card, DMA,
display flush, PCM, layer 1, TPU, watchdog), every service and app, LVGL, the GSM stack and libc.
Writable data and `.bss` are never paged, and nothing is written back.

## When

Only once storaged has mounted a card where all of this holds:

1. `/card/fw89.img` has the running payload's size and its first 256 bytes, which include the
   payload's SHA-256.
2. Three of its pages, read through the raw card path, match.

Until then, and for good without such a card (always on the S68), every page stays resident and the
console says why. The same image works both ways.

NuttX's own on-demand paging doesn't fit this port: its layout is fixed (one locked part at the
start of `.text`), it switches tasks inside the abort handler, and it can't verify a page or notice
a removed card.

## Layout

- The listed libraries form the output section `.paged`, linked at 0xA9000000, above the end of
  SDRAM and within branch reach of all other code. Its load address follows `.data`, so the payload
  stays one contiguous file and its image check covers the pages. Both addresses are 4 KiB aligned.
- The scheduler, drivers, allocator, HAL and chip code are in `.locked`. `NOCROSSREFS_TO(.paged
  .locked)` makes the link fail on a direct reference from locked code to a paged symbol. Indirect
  calls and pointers in writable data are caught only at run time.
- The paged range has its own page tables (8 of 1 KiB, up to 8 MiB). Every page starts unmapped.

| State | A fault on a page |
|---|---|
| resident (from boot) | maps the page's own bytes where the payload was loaded: a soft fault, no I/O |
| paged (after the switch) | maps its frame if it has one (soft), or reads it from the card (hard) |

## The switch

FAT gives the file's sector runs once (`FIOC_FATEXTENTS`, NuttX patch 0009). The pager keeps the
file open and pinned: opening it for writing, writing or truncating it fails with `EBUSY`, and
deleting it keeps its clusters until FW89 stops. A file in more than 64 runs stays resident. The
CRC-32 of every page is computed from RAM. All pages are unmapped for one second to see which are in
use. Then the most recently used ones are copied into the pool, as many as fit, the others are
unmapped, and the payload's paged bytes go to the heap as a second region. The pool
(`CONFIG_FW89_PAGING_POOL_KB`, 1024) comes from the original heap; if that is short of memory, it is
halved down to 256 KiB before paging is given up.

## Faults

The abort vectors point at `pmb887x_pgfault.S`. Anything but a translation fault in the paged range
goes to NuttX's handlers. A program from an `.elf` file that writes to the paged section, or uses an
address of the range behind its end, is ended like one with any other bad pointer (D111).

- **Only thread context may fault.** A fault in an interrupt handler or in the pager stops the phone
  with `PANIC paging: fault at <addr> from PC <pc> in interrupt context` (or `in the pager`). A hard
  fault must also come with IRQs enabled and the scheduler unlocked, and not from the idle task.
  While resident, a fault that breaks this second rule is only counted, so every boot tests it. Fix
  a hit by moving the object to the locked part.
- A soft fault maps the page and the instruction runs again.
- For a hard fault the thread queues the page and waits. The pager thread (priority 210: above layer
  1's 120, audio and input's 200, below powerd's 215 and the watchdog's 220) picks a frame by CLOCK,
  reads the 8 sectors with raw block reads (no FAT, no logging), checks the CRC-32, maps the page
  and wakes the waiters.
- A read is tried three times. A page that still can't be read or doesn't match stops the phone with
  `PANIC paging: fault at <addr> can't be loaded: page +<offset> of fw89.img <why> (<errno>)`.

**No deadlock:** a fill takes only the pager's and the card driver's locks. The card driver never
touches a paged buffer while holding its lock: `sd_write` from one copies it to the heap first,
`sd_read` into one fails (`EFAULT`). DMA never gets a paged address (`hal_dma_reachable()`).

**Caches:** a virtual page always holds the same bytes, so stale lines are never wrong. A frame is
filled by DMA with its lines invalidated, or copied and cleaned before it is mapped.

## The card while paging

- **Keep the card in.** Removing it prints `paging: the card holding fw89.img was removed: a page
  fault while it is out stops FW89`. The next hard fault then stops the phone. On the EL71 a redraw
  can need a glyph at once, so there may be no time to put it back. Reinserted in time, paging goes
  on after the header and sector runs are checked again.
- During USB mass storage the card is visible read-only.
- Whether the pool size becomes a setting, and the rules for writing and deleting `fw89.img`, are
  open.

## Risks

- A working set larger than the pool costs one card read per hard fault. The counters show it.
- A decoder that faults waits for the card. audiod's PCM path, layer 1, the DSP work and the GSM
  stack are locked and don't.

## Console

`fw89 paging` prints the state, pool, faults (hard, soft, from locked code, with IRQs off), fills
and their times, evictions and errors. `fw89 paging drop` evicts every page, for a cold run; use it
only with the card inserted.

## Measurements

Emulator only, RAM builds, the card at 12 MHz with one data line (4 KiB alone needs 2.73 ms).
Physical cards may differ widely.

| Measurement | EL71 | S75 |
|---|---:|---:|
| Free bytes, resident | 5,196,872 | 5,693,400 |
| Free bytes, paging | 9,485,416 | 9,309,112 |
| Gain | 4,288,544 | 3,615,712 |
| Card fills during boot | 0 | 0 |
| Cold AAC, MP3, Vorbis and FLAC: fills / time | 119 / 365 ms | 70 / 212 ms |
| Mean cold fill | 3,064 µs | 3,025 µs |
| Warm MP3 fills | 0 | 0 |
| Cold Java: fills / evictions | 349 / 93 | 267 / 11 |

On the EL71, GSM, MP3 playback and the menu together needed 9 fills (27 ms), and a 176 × 144
H.264/AAC clip 207 fills (626 ms) with 88 evictions, all frames shown.

## Test

`test/emu/paging_test.py --board el71 --no-build`, after a RAM build. `--resident` runs the
comparison, `--jar PATH` a MIDlet, and `--workloads` the audio, radio and display checks.
