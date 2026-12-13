# S-demand-paging: read-only pages of the RAM-boot image loaded from the card on demand

*Owner's request, 2026-12-12:* in the RAM-boot image (`fw89-<b>-debug.bin` over the cable, the same
file as `fw89.img` from the card), stop keeping all code in RAM: load read-only pages on demand
from `fw89.img` on the memory card, so the RAM they occupy becomes free heap. Flash images run
XIP and are not affected. The pool and safe stop are approved in [D89](../decisions.md).

## Where it starts

EL71 debug RAM-boot payload of d9bab589: 7,557,664 bytes, `.text` (code and read-only data)
7,375,678, `.data` 51 KB, `.bss` 1.5 MB; the heap gets the 7.5 MB above 0xA88760A8, of which
about 5.4 MB is free at idle. By archive (`.text` output section, from the map):

| Part | Code | Read-only data | When it runs |
|---|---|---|---|
| FFmpeg (`libfw89_ffmpeg`) | 1,424 KB | 404 KB | a video is open |
| UI fonts and images (`libfw89_ui_assets`) | | 864 KB | the UI, a few glyph ranges at a time |
| `/rom` (MIDP 2.0 classes, `rom_data.S`) | | 592 KB | a MIDlet starts or loads classes |
| Java VM (`libjvm`, `ROMImage.o`, `libfw89_javad`, pcsl) | 620 KB | 158 KB | a MIDlet runs |
| Audio codecs (AAC, Opus, Vorbis, AMR-NB/WB, FLAC, MP3, speexdsp) | 392 KB | 170 KB | a file of that format plays |
| Mbed TLS and the root certificates | 178 KB | 120 KB | an HTTPS connection |
| Pictures (libjpeg-turbo, `libfw89_picture`, lodepng) | 158 KB | 19 KB | a picture or cover art |
| About's licence texts | | 87 KB | About is open |
| The GSM stack (`libl23_*`, `libosmo_*`) | 500 KB | 560 KB | always (camped) |
| NuttX, hal, platform, services, LVGL, the rest | about 1 MB | | always |

## What NuttX offers on this port

NuttX has "legacy" on-demand paging (`CONFIG_LEGACY_PAGING`, `sched/paging`,
`arch/arm/src/arm/arm_allocpage.c` and friends), written for ARM926 parts that execute from a small
SRAM with the program in NAND or SPI flash (LPC31xx, Kconfig marks it EXPERIMENTAL). It does not
fit FW89:

- **Its layout is fixed:** one virtual `.text` with a locked part at its start and the paged part
  after it, page tables where `arm_head.S` puts them (`pg_macros.h`). FW89 has its own `head.S`,
  its own page tables (`pmb887x_mmu.c`), an image whose locked part is everything but a list of
  libraries, and must also run fully resident (cable boot without a card).
- **Its fault path switches tasks inside the abort handler** (`pg_miss()` blocks the faulting task
  and calls `up_switch_context()` from exception context). In NuttX 13.1.1's ARM9 vector code the
  data-abort exit restores from the ABT-mode `sp`, which the entry used as a scratch register; the
  path only works because a data abort never returns today. It would need rework anyway.
- **Page replacement is round robin** over a fixed pool, the fill a board callback with no
  notion of verification, card removal or of the file moving.

So the recommended equivalent: a small FW89 pager in the chip port, about 700 lines, using
NuttX only for threads, semaphores and the heap.

## Design

**Image layout** (`ld.script`, RAM-boot only). The listed libraries' `.text` and `.rodata` go in one
output section, `.paged`, linked at a virtual address that is no RAM: 0xA9000000 (SDRAM ends at
0xA8FFFFFF; within 32 MiB of all other code, so ARM branches reach it directly, and Thumb calls
get the linker's long-branch stubs as they already do across the 7.4 MB image). Its load address
follows `.data` in SDRAM, so the file is the same contiguous payload as before: boot.sh and the
card-boot patch load it unchanged, and the image check (doc/ramboot.md) covers it. Both addresses
are 4 KiB aligned, so a virtual page is one page of the file and of the page CRC table.
Everything else stays resident, including NuttX, the vectors and the abort handler, hal,
platform (the card, DMA, the display flush, PCM, layer 1, TPU, the watchdog), every service
and app, LVGL, the GSM stack, libc, libgcc. Writable data and `.bss` of every library stay
resident; nothing is ever written back.

The linker places the scheduler, drivers, allocator, HAL and chip code in `.locked`.
`NOCROSSREFS_TO(.paged .locked)` rejects direct references to paged symbols. The ROM adapter
registers the MIDP image from the startup thread and therefore belongs to ordinary resident
code. The early image verifier retains its required position at the front of the image.
The link check also covers libc, libm and libgcc. The runtime counter excludes those generic
routines because callers may legitimately pass a paged buffer to a function such as `memcmp`.
Indirect calls and pointers held in writable data require the runtime checks.

**Mapping.** The paged range has its own coarse page tables (8 of 1 KiB, up to 8 MiB). Every page
starts unmapped. Two states:

- **resident** (from boot): a fault on a page maps it to its own bytes where the payload was
  loaded (a *soft* fault, a few microseconds, no I/O). Every boot, with or without a card, so
  the enforcement below is exercised on the cable too;
- **paged** (after the switch): a page lives in a frame of a bounded pool or nowhere; a fault on
  a page that has no frame reads it from the card (a *hard* fault).

**The switch** (`platform/paging.h`, from storaged once `/card` is mounted): `/card/fw89.img` must
have the payload's size and the same first 256 bytes (FW89's header with the git id, size and
the SHA-256 of the payload). FAT gives its sector runs once (a new ioctl, NuttX patch 0009); the
pager keeps the file open (FAT keeps an open file's clusters even if it is deleted) and pinned:
while it is, FAT refuses to open it for writing or to write or truncate it (`EBUSY`). The CRC-32 of
every paged page is computed from RAM (the payload was checked at start); three pages are read
from the card and must match. Then the pages touched so far are copied into the pool, the
others unmapped, and the payload’s paged bytes are given to the heap as a second region
(`CONFIG_MM_REGIONS=2`). The pool consumes part of the original heap. Without a card, without
the file, or with another image's file, all stays resident, and the console says why.

**The fault path.** The data and prefetch abort vectors point at FW89's entry
(`pmb887x_pgfault.S`); anything that isn't a translation fault in the paged range goes on to
NuttX's handlers (a panic as before). For a paged address the context is saved on the thread's
stack and C decides, with IRQs masked:

- **enforced first:** the fault must come from thread context: SYS/USR mode, not inside an
  interrupt handler (`up_interrupt_context()`), not the pager's own thread. Otherwise
  `PANIC paging: fault at <addr> from PC <pc> in interrupt context`, as D83's stack check stops
  the phone. A hard fault must also come with IRQs enabled and the scheduler unlocked; in the
  resident state such a fault is only counted (`fw89 paging` prints it), in the paged state it
  stops the phone the same way;
- a page with a frame (or, resident, its load bytes): map it, return; the instruction reruns;
- otherwise the thread returns into a trampoline on its own stack, IRQs as before, which queues
  the page for the pager thread and blocks on a semaphore; then the saved context is restored
  exactly (ARM or Thumb, every register, the CPSR).

**The pager thread** (priority 210, above layer 1's 120 and the audio threads', below input's
220; it uses little CPU) takes the oldest request, picks a frame by CLOCK (a page's reference
bit is cleared by unmapping it; a soft fault sets it again), unmaps the victim, reads the page's
8 sectors from the card through `platform/sd` (raw block reads, no FAT, no logging), checks its
CRC-32 against the table, maps it and wakes every thread waiting for it. A failed read is
retried; a page that still can't be read or doesn't match stops the phone with
`PANIC paging: page +<offset> can't be loaded: <why>`.

**What can't deadlock and why.** The fill takes only the pager's lock and the card driver's lock.
The pager's own code is locked and never touches paged memory. The card driver never touches a
caller's buffer while holding its lock if that buffer is paged: `sd_write` from a paged buffer
copies it to the heap first, `sd_read` into one is refused (`EFAULT`: it is read-only anyway).
The display DMA and the card DMA never get a paged address (`hal_dma_reachable()`); the other
DMA users (PCM, layer 1) use RAM buffers by construction.

**Caches.** The ARM926's caches are virtually tagged; paged pages are read-only and a virtual page
always holds the same bytes, so lines left in either cache for an unmapped page are never wrong.
A frame is filled by DMA (the card driver invalidates its lines) or, at the switch, by a copy
cleaned to memory before it is mapped; page-table writes are cleaned and drained and the TLB
entry invalidated.

**Card removal.** storaged tells the pager when the card goes; the console says
`paging: the card holding fw89.img was removed: a page fault while it is out stops FW89`, and the next hard
fault stops the phone with the PANIC line above. The EL71 can need a glyph immediately when
the UI redraws after removal. Reinsertion before a fill resumes paging only after checking
the file header and sector runs again. There is no guaranteed grace period. The PC can't take the card as USB mass
storage (FW89 has none); over OBEX (D71) `fw89.img` can be deleted (its clusters stay until
FW89 stops) but not overwritten (`EBUSY`).

**Debug console:** `fw89 paging` prints the state, the pool, faults (hard, soft, from locked
code, with IRQs off), fills and their time, evictions and errors; `fw89 paging drop` evicts
every page (to measure cold faults).

## Card read speed

The measured builds use the 12 MHz single-bit card bus. Transmitting 4 KiB alone needs
2.73 ms before command, CRC and access delays. The emulator timings include the page CRC and
the raw read. Physical cards may have very different latency, especially busy cards.

## Risks

- **Faults the enforcement stops the phone for** (resident code reading a paged constant with
  IRQs off, an interrupt handler reading paged data): every boot exercises the same checks in
  the resident state; the counters must stay 0 in the tests. A hit is fixed by moving the object
  to the locked region.
- **Thrashing:** a working set larger than the pool (video with sound while the UI draws) costs
  one card read per hard fault. The pool is a build option; the counters show it.
- **Audio and GSM:** the codecs are paged, audiod and its PCM path are not; a decoder fault on
  the phone stalls the decoder until the card responds. Layer 1, TPU and DSP
  work and the GSM stack are locked.
- **The card is in the paging path:** a bad card, a removed card, a file changed behind FW89's
  back stop the phone with a clear line instead of corrupting it.

## Measurements

RAM debug builds, pmb887x-emu, 2026-12-13. The same cable image ran twice per board.
The first card lacked `fw89.img` and the second held a copy. Figures are guest measurements
from `fw89 free` and `fw89 paging` as the UI and background services started. The heap arena
grows by the full paged section. Free space also reflects the 1 MiB frame pool, metadata and
other allocations in progress.

| Measurement | EL71 | S75 |
|---|---:|---:|
| Resident free bytes | 5,196,872 | 5,693,400 |
| With paging, free bytes | 9,485,416 | 9,309,112 |
| Gain in free bytes | 4,288,544 | 3,615,712 |
| Arena increase (bytes) | 5,308,416 | 4,681,728 |
| Boot soft faults / fills / fill time | 93 / 0 / 0 ms | 4 / 0 / 0 ms |
| Frames populated at switch | 90 / 256 | 4 / 256 |
| Cold AAC, MP3, Vorbis and FLAC fills / total | 119 / 364.7 ms | 70 / 211.8 ms |
| Mean cold fill | 3,064 µs | 3,025 µs |
| Warm MP3 fills | 0 | 0 |
| Cold Java fills / evictions | 349 / 93 | 267 / 11 |

The three raw probe reads at activation and the initial copy into frames are outside the
fill counters. The S68, with no card slot, stayed resident with 5,700,936 free bytes.
Both card-capable boards returned `EBUSY` for a write to the pinned image, reported no
retries, no detected critical-code faults and no IRQ-off faults. The expected final removal
test printed the warning and a `PANIC paging` line for a missing card on both boards.

The user-supplied Arkanoid JAR was running at the eight-second status check. Both VMs required
the Java service’s forced stop after the normal one-second shutdown deadline. No JAR is
stored in the repository. With a mounted matching image both boards camped on the test cell
and played a 3 s MP3 without underruns (414 output blocks). The EL71 walked the menu
and played a 176 × 144 H.264/AAC clip, showing all 40 frames of the 4 s clip. On the separate
`--workloads` run the EL71 needed 9 fills (27.2 ms) during GSM, playback and menu navigation,
then 207 fills (626.0 ms) and 88 evictions for the video. GSM and playback on the S75 added
no fills. Its RAM-boot display remains unavailable ([S75 board notes](../hw/board-s75.md),
facts 45–47).

Run `test/emu/paging_test.py --board el71 --no-build` after a RAM debug build. Add
`--resident` for the comparison, `--jar PATH` for a MIDlet, and `--workloads` for the
audio, radio and display checks. The directory card is generated in the test’s run folder.
