# S66 UI speed

For the EL71, see [el71-key-latency.md](el71-key-latency.md) (open).

The owner's S66 (image d45b905a, 2026-12-17) answered a main-menu cursor move in about 1 s at
26 MHz and was slow at 104 MHz too. Measured in the emulator with `test/emu/sgold_menu_bench.py`
(pmb887x-emu 2f6ddc8e2e, `PMB887X_MEMORY_TIMING=1`, S66v34, the release image `sgold-132x176`),
from the image's own `ui-stats:` line (below); medians of 6 moves right in the main menu:

| Image | MHz | handle | wait | render | flush | total | pixels sent |
|---|---|---|---|---|---|---|---|
| before (main b198f5ed) | 104 | 58.1 | 41.5 | 55.1 | 32.4 | 187.4 ms | 23232 (whole screen) |
| before | 26 | 180.4 | 59.6 | 164.2 | 72.0 | 476.2 ms | 23232 |
| after (fw89-s66-speed) | 104 | 1.6 | 0.0 | 10.1 | 6.0 | 17.6 ms | 4616 in 3 areas |
| after | 26 | 5.2 | 0.1 | 29.4 | 8.5 | 43.3 ms | 4616 in 3 areas |

The emulator's memory is about 8 times faster than the S66's line fills (flash 726 ns, SDRAM
770 ns on hardware against 89 and 87 ns emulated; [sgold-s66-clocks.md](sgold-s66-clocks.md)),
so the phone's handle and render times are longer than these; the 26 MHz "before" row and the
owner's 1 s agree with that.

**Causes** (PC sampling through the QEMU monitor, `--profile`):

1. A cursor move rebuilt the whole menu screen (`fw89_screen_rebuild()`: every tile, icon and
   label deleted and made again, "handle") and so redrew all 132 × 176 pixels ("render") and sent
   them all ("flush"). Now the two tiles' colours and the title change in place.
2. A key's change waited for LVGL's next refresh period (33 ms, "wait"). The UI loop now
   refreshes at once after a key.
3. The pixel loop waited for DIF_CON.BSY after every word, so at 26 MHz the wire idled between
   words: 72 ms for a frame whose wire time at BR = 1 is 28.6 ms. Pixels now go through the TX
   FIFO (DIF_FSTAT.TXFFL), as the stock's DMA feeds it (TXFCON 0101,
   [sgold-s66-peripherals.md](sgold-s66-peripherals.md) "S66 pixel DMA"). After the fixes the
   104 MHz profile is 57 % `hal_clock_wait` (idle) and 23 % waiting for FIFO space, i.e. the wire.

The stock S66 sends partial updates too (15 rows in 2.4 ms by DMA, the same file). Settings lists
still invalidate 13–17 k pixels in 4–6 areas per move (render 42–57 ms, flush 19–25 ms at 104 MHz
before these changes); not changed here.

**On the phone** the release image prints one line per frame drawn after a key:

    ui-stats: key right handle 1.6 wait 0.0 render 9.9 flush 5.9 total 17.6 ms px 4616 areas 3 cpu 104 MHz

handle: the key's handler; wait: from it to the refresh; render: LVGL drawing; flush: the DIF
transfer, synchronous on the SGOLD; total: from the key's arrival to the end of the flush; cpu:
the running clock (`cpu_clocks()`). Times are the STM's.
