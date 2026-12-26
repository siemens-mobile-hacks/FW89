# A late SD read overruns the MMCI's FIFO

- Phones: el71, s75
- Status: open, a bug of the emulator (qemu eae6980fe8, `hw/amba/pl180-mci/pl180-mci.c`)

## What happens

On a busy host some single-block or two-block reads of the card end with a receive overrun, at any
sector. FW89 retries at 12 MHz and goes on:

```text
sd: clock 24000000 -> 12000000 Hz after an error
sd: read 5579+1 failed (-5), retrying
```

At each of ten failures the controller and its DMA channel read the same:

| Register | Value | Meaning |
|---|---|---|
| MCI_STATUS | 0x00082060 | RXOVERRUN |
| MCI_DATACNT | 444 | 17 of the block's 128 words have come: one more than the FIFO holds |
| DMA channel control | 0x89492070 | 112 words to go: the DMA moved 16 |
| DMA raw error status | 0 | the DMA reports nothing |

The transfers ended 5 to 8 ms after they started; at 24 MHz a block takes well under 0.1 ms.

## Cause

`mci_data_timer()` delivers every word whose time has come in one loop. When the host runs the timer
late, more than 16 words are due at once. The controller raises its DMA request, but the DMAC serves
it from its own timer (`dmac_schedule()` in `hw/amba/pl080-dmac/pl080-dmac.c`), which can't run
before the loop ends. The 17th word finds the FIFO full.

## What should happen

The FIFO overruns only when the DMA really doesn't keep up in emulated time. For example, the loop
stops while a DMA request is pending and the FIFO is full, and goes on after the DMAC has run.

## Minimal reproducer

On a host with more runnable threads than cores:

```sh
python3 tools/fw89.py build --board el71 --debug
python3 test/emu/disk_usage_test.py --board el71 --no-build --name overrun
grep 'sd: read' build/run/overrun/serial.log
```

## Effect on FW89

None on the data: the retries of a read succeed. By the same code a write can underrun
(TXUNDERRUN), and one whose three tries all do is refused. The USB test had one refused write on a
busy host; its cause wasn't recorded. Tests that allow no card error fail now and then
(`video-yuv`, `video-modes`), and card-heavy tests take longer.
