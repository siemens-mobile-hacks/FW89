# Memory timing: loops over pictures cost far from what they do on the phone

- Phones: el71, with `PMB887X_MEMORY_TIMING=1`
- Status: open, seen in the source of 4338c1f979 (qemu 0a9c588e71). The phone's costs are fitted to
  its logs, not measured one by one

## What happens

`arm9e_loop_memory_cycles()` (`target/arm/tcg/arm9e-memory.c`) prices the memory of a one-block loop
from the registers that advance in it. There is no data cache behind it:

- **A table read again and again is charged as SDRAM each time.** The video player's conversion
  reads 2 KB of offsets for every row of the picture. On the phone they stay in the 8 KB data cache.
  The emulator charges a line fill per 32 bytes: 21 ms for a turned 320 x 240 picture.
- **Loads through an index register are free**, although they may miss.
- **Stores are charged as one stream**: about 20 cycles each, 32 for a line. On the phone, stores to
  a picture that alternate with reads of other SDRAM rows cost several times that: the old
  conversion of 240 x 320 took 21 ms on the phone and 1.7 ms in the emulator
  ([2026-12-21-el71-h263-display-timing.md](2026-12-21-el71-h263-display-timing.md)).
- **The data TCM** has no speed of its own: moving a decoder's data there changes nothing.

## What should happen

Loads that hit the 8 KB, 4-way data cache or the data TCM cost no bus time. The stage times of an
EL71 for the conversions of seven formats fit about 115 cycles for a store of up to three words
between such reads, 76 for one of four words and 5 for each further word, most within 20 %.

## Minimal reproducer

`python3 test/emu/video_bench.py --board el71 --h263-set --full` and the `vuy` stage of
`h263-320x240-25-aac.mkv`, against the same file played on the phone.

## Effect on FW89

A faster conversion or decoder can look slower in the emulator, and the reverse. Phone logs decide.
FW89 has no workaround for it.
