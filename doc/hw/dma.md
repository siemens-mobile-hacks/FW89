# DMA: channels, request lines and USART1's transmitter

The PMB8876's DMA controller is a PL080: eight channels, sixteen request lines and a selector,
`SCU_DMARS`, that gives each line one of two peripherals. Drivers: `hal/src/dma/dma.c` (memory to
memory, and the owner of line 6), `hal/src/dif/dif.c`, `hal/src/mmci/mmci.c` and
`hal/src/usart/bt_uart.c`. All apply to the EL71, E71, S75, S68 and C81; the SGOLD phones' controller is
the same block with fewer users ("The PMB8875's" below).

## Channels

| Channel | VIC source | User | Set-up |
|---|---|---|---|
| 0 | none, the card's own interrupt | card, both directions | [mmci.md](mmci.md) facts 17–20 |
| 1 | 37 | display pixels | [display.md](display.md) facts 9–14 |
| 2 | 38 | memory to memory (`hal/dma.h`) | [display.md](display.md) facts 54–58 |
| 3 | 39 | USART1 transmit (Bluetooth) | below |
| 4–7 | 40–43 | free | |

The lower channel is served first. VIC source 35 is every channel's error interrupt; a channel's own
stays quiet on an error. The stock's handler (TCM 0x434, set up by A04D0094 at priority 9) ends in a
fatal exit. FW89's (`hal/src/dma/dma.c`) logs `dma: error, channel=…` with the addresses, ends a
memory-to-memory transfer with -EIO, and leaves the status bit to the other channels' drivers, which
see it in `DMAC_RAW_ERR_STATUS`. A running channel keeps the
clock levels that stop the SDRAM away ([clocks.md](clocks.md), "Idle").

## The PMB8875's

Also a PL080 at F3000000 with the same registers and VIC sources; no selector (`SCU_DMARS`), no clock
gate in `CGU_CON3`. The stocks reset it through `SCU_RST_REQ.DMA1` before the first use. Their client
table, the same in all 16 (S66 v34 A0A63D60: a word of channel, control and configuration, and the
peripheral's address):

| Channel | Clients | Addresses |
|---|---|---|
| 0 | 8, 9: card, both directions | F1300054, F1300050 |
| 1, 2 | 4, 5: SSC | F1100024, F1100020 |
| 1, 2 | 6, 7: DIF, for the display and the bridge | F1B00024, F1B00020 |
| 3, 4 | 2, 3: USART1 | F1800024, F1800020 |
| 5, 6 | 0, 1: USART0 | F1000024, F1000020 |
| 7 | the rest: memory to memory, bursts of 4, 32 bits, both sides on AHB1, protection 1 | |

The table has the DIF's transmit register, F1B00020, under channel 2, but in every recording of 14
stocks the frames use channel 1. How the stock gets from one to the other wasn't followed.

FW89's `hal/dma.h` is one driver for both chips, on channel 7 here. Channel 1 is the display's
([sgold-s66-peripherals.md](sgold-s66-peripherals.md#s66-pixel-dma)). Whoever uses a channel calls
`hal_dma_init()` first: the reset stops everything the controller does.

## Facts

| # | Fact | Source | Status |
|---|---|---|---|
| 1 | **Line 6 is shared:** select 0 (`SCU_DMARS` bit 6 clear) is USART1's transmit request, select 1 the MCI's receive request. Only one of them reaches the controller. With the wrong select a channel moves its data at the other peripheral's pace: a card read would read an empty FIFO, a UART write overfill one. The stock sets the bit for each card read and clears it after the block ([mmci.md](mmci.md) fact 17). | hwdb `soc/pmb887x/pmb8876.cfg` (`.dma USART1 TX AHB1 6 0`, `.dma MCI RX AHB2 6 1`); bsp `lib/gen/pmb8876_regs.h` | from the bsp's hardware tests |
| 2 | USART1's receive request is line 7, select 0. FW89 doesn't use it. | the same | from the bsp's hardware tests |
| 3 | USART1 transmit by DMA: destination `USART_TXB` on AHB1, not incremented, source on AHB1; both sides one byte wide, bursts of 1; flow control MEM2PER by the controller; `USART_DMAE` bit 0 set, no bit of `USART_IMSC` needed. The request is there while the FIFO holds TXFITL bytes or fewer, also on an idle line. | bsp `unit/usart/usart.c` (`transfer_block_mem2per_per2mem`), `unit/usart/dma-requests.c`; flasher89 `loaders/flasher89/src/dma-tx.c`, `link-usart.c` (USART0, TXFITL 4) | bsp hardware tests, in loopback and on USART0; FW89 uses TXFITL 2 and the CTS line, not run on a phone |
| 4 | **The byte count of a stopped transfer:** `TRANSFER_SIZE` counts down when the destination has taken an item, not when the source is read, although the channel reads up to 16 bytes ahead. With both sides one byte wide it is the bytes that did not go out. That also holds after a halt and after a bus error, where the controller has switched the channel off. | bsp `unit/dmac/test.c` (`test_mem2per_fifo_pacing`, `test_fifo_byte_capacity`, `test_halt_after_partial_transfer`), `unit/dmac/sdram.c` (the count in every failing case) | bsp hardware tests |
| 5 | A byte-wide read of SDRAM in bursts of 16 or more ends in a bus error. Bursts of 1 to 8 work. | bsp `unit/dmac/sdram.c` | bsp hardware tests |
| 6 | HALT doesn't stop a memory-to-peripheral transfer at once: the bytes read ahead still go out with the next requests. Taking the request away (`USART_DMAE` = 0) does. | bsp `unit/dmac/test.c` (`test_fifo_byte_capacity`) | bsp hardware tests |
| 7 | The emulator models the selector and the shared line. It raises USART1's transmit request only when the FIFO is empty, whatever TXFITL says; the bytes are the same. It has no data cache, so a missing cache clean doesn't show there. | pmb887x-emu `hw/ifx/usart/usart.c` (`usart_handle_dma`), `hw/amba/pl080-dmac/pl080-dmac.c` | from its source |

## Who has line 6

`hal_dma_card_rx_take()` and `hal_dma_usart1_tx_take()` (`hal/dma.h`) own the selector:

- The card takes it for each read. If a UART frame is going out by DMA, the reading thread sleeps
  until its last byte is in the FIFO: at most 6.3 ms for the largest frame at 1625000 baud. While
  the controller holds CTS off it is longer, but the UART gives up after about 300 ms. After 500 ms
  the read fails with -EBUSY.
- USART1 takes it for each frame and never waits. While the card has or wants the line, the frame
  goes out by interrupts.

Card writes use line 13 and don't matter here.

## USART1's transmitter

H4 frames of 64 bytes or more go by DMA, one interrupt a frame instead of one for every six or
seven bytes. Shorter ones, polled writes and frames in paged memory don't. The frame starts only
when the FIFO is at most half full, because a request from before may still stand. CTS works as
without DMA: the USART stops sending, its FIFO stays full and no request comes.

The end of a frame is the terminal count: the last byte is in the FIFO, not yet on the line. That is
the same point as with interrupts, so the checks around the controller's sleep
([bluetooth.md](bluetooth.md#controller-sleep)) are unchanged.

A frame that isn't finished after 60 ms is looked at every 60 ms:

| What | Then |
|---|---|
| bytes went out meanwhile | wait on |
| CTS is off | wait on, up to 250 ms without a byte; then the stream fails (`bt: tx stalled`), as without DMA |
| CTS is on and nothing moves | the channel is stopped, `bt: tx dma stopped at N/SIZE` is logged, the interrupts send the rest from byte N, and DMA stays off until the port is opened again |
| the same, but `TRANSFER_SIZE` changes when the channel is stopped, or the source address is more than 16 bytes from it | ` unsure` in that line; the stream fails, the service restarts the controller, and DMA stays off until the phone restarts |

`bt: tx dma works` marks the first frame after each open, `bt: tx without dma` a channel or
interrupt that wasn't free. `bt: close` counts the frames in `tx_dma`. `hal.test_bluetooth_dma`
stops the transfer at every byte of a frame and compares the line with the frame.
