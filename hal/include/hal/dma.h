/* SPDX-License-Identifier: MIT */
/*
 * PL080 memory-to-memory transfers on channel 2, on SGOLD 7 (doc/hw/display.md facts 54-58): 2D
 * copies and fills of a rectangle, one linked-list item per row, the terminal-count interrupt on the
 * last. Channel 0 is the MMCI's, channel 1 the DIF's (hal/dif), channel 3 USART1's transmitter
 * (doc/hw/dma.md); the PL080 serves the lower channel first, so the display and the card keep their
 * bandwidth.
 *
 * One transfer at a time; callers serialise (platform/blit.h). The caller does the cache
 * maintenance: clean the source and the destination before, invalidate the destination after.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define HAL_DMA_MAX_ROWS 320

/* Called from interrupt context when the last row is written (status 0 or -EIO). */
typedef void (*hal_dma_done_fn)(int status, void *arg);

/* Before any channel is used, whoever's it is: on SGOLD it resets the controller. */
int hal_dma_init(void);
/* Holds every running channel until it reads no memory, with IRQs masked, for a change of the memory's
 * clock; resume takes what halt returned. */
uint32_t hal_dma_halt(void);
void hal_dma_resume(uint32_t halted);
/* Stops every channel of the controller, whoever uses it: before another program takes over. */
void hal_dma_stop_all(void);

/*
 * rows rows of row_bytes each, src_stride and dst_stride bytes apart. Addresses, row_bytes and
 * strides may be any multiple of 2; the element width is the widest (4 or 2 bytes) they all
 * allow. row_bytes / width must stay within the PL080's 4095 items, rows within
 * HAL_DMA_MAX_ROWS. Returns 0 when started (done is called once) or a negative errno.
 */
int hal_dma_copy2d_async(void *dst, size_t dst_stride, const void *src, size_t src_stride,
        size_t row_bytes, size_t rows, hal_dma_done_fn done, void *arg);
/* The same with every element set to pattern (the low halfword for 2-byte elements, so a
   16-bit colour is pattern = c | c << 16). */
int hal_dma_fill2d_async(void *dst, size_t dst_stride, uint32_t pattern, size_t row_bytes,
        size_t rows, hal_dma_done_fn done, void *arg);
/* Blocking forms, not from interrupt context. */
int hal_dma_copy2d(void *dst, size_t dst_stride, const void *src, size_t src_stride,
        size_t row_bytes, size_t rows);
int hal_dma_fill2d(void *dst, size_t dst_stride, uint32_t pattern, size_t row_bytes, size_t rows);
bool hal_dma_busy(void);

/*
 * SGOLD2 only. Request line 6 carries the card's receive requests or USART1's transmit requests, chosen by
 * SCU_DMARS (doc/hw/dma.md). The card's side waits, in task context, for USART1's frame to end;
 * false: it didn't. USART1's side, with IRQs masked or in an interrupt, never waits: false means
 * the card has or wants the line.
 */
bool hal_dma_card_rx_take(void);
void hal_dma_card_rx_give(void);
bool hal_dma_usart1_tx_take(void);
void hal_dma_usart1_tx_give(void);
