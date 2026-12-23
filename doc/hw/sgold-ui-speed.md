# S66 UI speed

What a key press costs on the S66's display path, how to measure it, and what keeps it fast. For the
EL71, see [el71-key-latency.md](el71-key-latency.md).

Three things keep a cursor move short:

1. **Change elements in place.** A move in the main menu changes two tiles' colours and the title. A
   whole `fw89_screen_rebuild()` deletes and makes every tile, icon and label again and redraws and
   sends all 132 × 176 pixels.
2. **Refresh at once after a key**, instead of waiting for LVGL's next period (33 ms).
3. **Feed pixels through the DIF's TX FIFO** (DIF_FSTAT.TXFFL), as the stock's DMA does (TXFCON
   0101, [sgold-s66-peripherals.md](sgold-s66-peripherals.md) "S66 pixel DMA"). Waiting for
   DIF_CON.BSY after every word leaves the wire idle between words: at 26 MHz a frame took 72 ms,
   where its wire time at BR = 1 is 28.6 ms. The small panels
   ([sgold-small-panels.md](sgold-small-panels.md)) still wait for BSY.

Medians of 6 moves right in the main menu, in the emulator (`test/emu/sgold_menu_bench.py`,
pmb887x-emu 2f6ddc8e2e, `PMB887X_MEMORY_TIMING=1`, S66v34, release image `sgold-132x176`), in ms:

| Version | MHz | handle | wait | render | flush | total | pixels sent |
|---|---|---|---|---|---|---|---|
| without the three | 104 | 58.1 | 41.5 | 55.1 | 32.4 | 187.4 | 23232 (whole screen) |
| without the three | 26 | 180.4 | 59.6 | 164.2 | 72.0 | 476.2 | 23232 |
| with them | 104 | 1.6 | 0.0 | 10.1 | 6.0 | 17.6 | 4616 in 3 areas |
| with them | 26 | 5.2 | 0.1 | 29.4 | 8.5 | 43.3 | 4616 in 3 areas |

The emulator's memory is about 8 times faster than the S66's line fills (flash 726 ns, SDRAM 770 ns
on hardware against 89 and 87 ns emulated; [sgold-s66-clocks.md](sgold-s66-clocks.md)), so a phone's
handle and render times are longer. The owner's S66 took about 1 s a move at 26 MHz without the
three changes; a phone with them hasn't been measured.

The stock S66 sends partial updates too (15 rows in 2.4 ms by DMA, the same file). Settings lists
invalidate 13–17 k pixels in 4–6 areas a move; measured without the FIFO change: render 42–57 ms,
flush 19–25 ms at 104 MHz.

**On a phone** the release image prints one line on the serial console per frame drawn after a key
(in the phone's log only when queued, handle, render and flush add up to 300 ms or more):

    ui-stats: key right handle 1.6 wait 0.0 render 9.9 flush 5.9 total 17.6 ms px 4616 areas 3 cpu 104 MHz queued N.N ms

| Field | Time (the STM's) |
|---|---|
| handle | the key's handler |
| wait | from the handler to the refresh |
| render | LVGL drawing |
| flush | the DIF transfer, synchronous on the SGOLD |
| total | from the key's arrival to the end of the flush |
| cpu | the running clock (`cpu_clocks()`); 0 in the RAM boot |
| queued | before `total`: from the key's scan to its arrival on the UI thread |
