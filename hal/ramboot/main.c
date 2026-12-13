// SPDX-License-Identifier: MIT
// Internal SRAM second stage. Preloader89 has set up SDRAM and the serial speed.
#include <string.h>
#include <pmb887x.h>
#include <common/lz4/lz4.h>
#include <common/xxh32/xxh32.h>
#include "frame.h"
#include "link.h"
#include "watchdog.h"

#define IMAGE ((uint8_t *)0xb0000000)
#define LIMIT (16u << 20)
#define BLOCK 65536u
#define RAM_DATA 0x30
#define RAM_GO 0x31

bool link_read(void *data, uint32_t size, uint32_t idle_ms)
{
	uint8_t *p = data;
	stopwatch_t idle = stopwatch_get();
	stopwatch_t timeout = idle_ms * stopwatch_ticks_per_ms();
	while (size) {
		uint32_t n = usart_get_rx_fifo_level(USART0);
		if (!n) {
			if (stopwatch_elapsed(idle) >= timeout)
				return false;
			continue;
		}
		if (n > size)
			n = size;
		uint32_t before = size;
		size -= n;
		while (n--)
			*p++ = USART_RXB(USART0);
		if ((before >> 10) != (size >> 10))
			wdt_serve();
		idle = stopwatch_get();
	}
	return true;
}

void link_write(const void *data, uint32_t size)
{
	usart_write(USART0, data, size);
}

void watchdog_report_progress(void)
{
	wdt_serve();
}

static uint32_t received;

static bool write_block(const frame_t *f)
{
	struct {
		uint32_t offset, length, hash;
	} h;
	if (f->size <= sizeof(h))
		return false;
	memcpy(&h, f->payload, sizeof(h));
	uint32_t size = f->size - sizeof(h);
	if (!h.length || h.length > BLOCK || size > h.length || h.offset % BLOCK ||
	    h.offset > LIMIT - h.length || h.offset > received)
		return false;
	// A lost acknowledgement may repeat only the most recent block.
	if (h.offset != received && h.offset + h.length != received)
		return false;
	received = h.offset;
	uint8_t *dest = IMAGE + h.offset;
	const uint8_t *src = f->payload + sizeof(h);
	if (size == h.length)
		memcpy(dest, src, size);
	else if (!lz4_decompress(src, size, dest, h.length))
		return false;
	if (xxh32(dest, h.length, 0) != h.hash)
		return false;
	received += h.length;
	return true;
}

static bool verify(const frame_t *f)
{
	uint32_t go[2];
	if (f->size != sizeof(go) || received < 256)
		return false;
	memcpy(go, f->payload, sizeof(go));
	uint32_t image_size;
	memcpy(&image_size, IMAGE + 0x5c, sizeof(image_size));
	if (go[0] != received || image_size != received ||
	    memcmp(IMAGE + 0x40, "FW89", 4) || !(IMAGE[0x50] & 4))
		return false;
	uint32_t hash = 0;
	for (uint32_t off = 0; off < received; off += BLOCK) {
		hash = xxh32(IMAGE + off, MIN(BLOCK, received - off), hash);
		wdt_serve();
	}
	return hash == go[1];
}

int main(void)
{
	wdt_init();
	frame_send(FRAME_OK, 0, NULL, 0);
	for (;;) {
		frame_t f;
		wdt_serve();
		if (!frame_receive(&f, 100))
			continue;
		bool go = f.type == RAM_GO;
		if (!(go ? verify(&f) : f.type == RAM_DATA && write_block(&f))) {
			frame_send(FRAME_NAK, 0, NULL, 0);
			continue;
		}
		frame_send(FRAME_OK, f.seq, NULL, 0);
		if (go) {
			usart_flush(USART0);
			((void (*)(void))IMAGE)();
			for (;;) {}
		}
	}
}
