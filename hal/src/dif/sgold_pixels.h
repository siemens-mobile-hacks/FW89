/* SPDX-License-Identifier: MIT */
/* The pixels of a panel update through the PMB8875's DIF, by DMA as every SGOLD stock sends them
 * (doc/hw/sgold-s66-peripherals.md "S66 pixel DMA"). hal/src/dif/sgold_display.c opens the panel's
 * window before it and holds the bridge's lock. */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <hal/dif.h>

/* Deselects the panel after the last pixel; in the interrupt when DMA sent them. */
typedef void (*sgold_pixels_close_fn)(void);

/* Until it is called, and for pixels DMA can't read, the CPU feeds the FIFO. */
bool sgold_pixels_init(void);
/* close runs in every case. With done the call returns at once; done gets the result, unless an error
 * is returned. Without, it returns the result. */
int sgold_pixels_send(const uint16_t *px, size_t n, sgold_pixels_close_fn close, hal_dif_done_fn done,
        void *arg);
/* The CPU's way, for rows with a gap between them. */
bool sgold_pixels_rows(const uint16_t *px, unsigned stride, unsigned w, unsigned h);
/* Until no DMA uses the DIF: before anything else touches it. A stuck transfer is stopped and ends
 * with -ETIMEDOUT. */
void sgold_pixels_wait(void);
/* Stops a transfer without calling done; false: there was none. */
bool sgold_pixels_cancel(void);

/* n words of 16 bits (wide) or 8 from the DIF into memory, a word of zeros sent for each: the caller
 * has the DIF and has sent the command. By DMA, for which data is alone in its cache lines; false:
 * it didn't end, and how much came isn't known. */
bool sgold_dif_receive(void *data, size_t n, bool wide);

/* The last word is out; false after 2 ms. */
bool sgold_dif_idle(void);
