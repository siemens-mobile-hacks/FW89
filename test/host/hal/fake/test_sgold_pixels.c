/* SPDX-License-Identifier: MIT */
/* The pixels by DMA (hal/src/dif/sgold_pixels.c) against the stocks' sequence and split
 * (doc/hw/sgold-s66-peripherals.md "S66 pixel DMA"), and what happens when one doesn't end. */
#define _GNU_SOURCE
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>

#include "../../../../hal/src/dif/sgold_pixels.c"
#include "../../lib/check.h"

#define TOUCHED 64
static uint32_t dmac[128], dif[64], scu[64], other;
static uint32_t touched[TOUCHED];
static unsigned touches, logs, posts, closes, dones, waits, cleaned, invalidated;
static int status;
static hal_irq_handler_t handler;
static void (*on_wait)(void);
static uint32_t now;
static struct fw89_board board = {.ram_size = 0x800000};

volatile uint32_t *fake_mmio32(uint32_t addr) {
	if (touches < TOUCHED)
		touched[touches++] = addr;
	if (addr - DMAC_BASE < sizeof(dmac))
		return &dmac[(addr - DMAC_BASE) / 4];
	if (addr - DIF_BASE < sizeof(dif))
		return &dif[(addr - DIF_BASE) / 4];
	if (addr - SCU_BASE < sizeof(scu))
		return &scu[(addr - SCU_BASE) / 4];
	return &other;
}

const struct fw89_board *fw89_board(void) {
	return &board;
}
uint32_t hal_stm_us(void) {
	return now += 100;
}
int hal_dma_init(void) {
	return 0;
}
int hal_irq_attach(int irq, hal_irq_handler_t fn, void *arg) {
	(void)arg;
	CHECK_INT(irq, 37);
	handler = fn;
	return 0;
}
int hal_irq_set_prio(int irq, int prio) {
	(void)irq, (void)prio;
	return 0;
}
void hal_irq_enable(int irq) {
	(void)irq;
}
hal_irqstate_t hal_irq_save(void) {
	return 0;
}
void hal_irq_restore(hal_irqstate_t state) {
	(void)state;
}
void hal_sem_init(hal_sem_t *sem, unsigned value) {
	(void)sem, (void)value;
}
void hal_sem_post(hal_sem_t *sem) {
	(void)sem;
	posts++;
}
bool hal_sem_timedwait(hal_sem_t *sem, uint32_t ms) {
	(void)sem;
	CHECK_INT(ms, 100);
	waits++;
	if (on_wait)
		on_wait();
	if (!posts)
		return false;
	posts--;
	return true;
}
void hal_dcache_clean(const void *p, size_t n) {
	(void)p;
	cleaned += n;
}
void hal_dcache_invalidate(void *p, size_t n) {
	(void)p;
	invalidated += n;
}
void hal_log(enum hal_log_level level, const char *fmt, ...) {
	(void)level, (void)fmt;
	logs++;
}

static void close_panel(void) {
	closes++;
}
static void done(int ret, void *arg) {
	CHECK(arg == &status);
	status = ret;
	dones++;
}
static void complete(void) {
	DMAC_CH_CONFIG(1) &= ~1u;
	handler(37, NULL);
}

static unsigned received;
/* The bridge's words arrive: what the two channels were told, then the end of channel 1. */
static void arrives(void) {
	uint32_t control = DMAC_CH_CONTROL(1), n = control & 0xfff;

	CHECK_INT(DMAC_CH_SRC_ADDR(1), (uint32_t)(uintptr_t)&dif[0x24 / 4]);
	CHECK_INT(DMAC_CH_DST_ADDR(2), (uint32_t)(uintptr_t)&dif[0x20 / 4]);
	CHECK((control & 0x7ffff000) == 0x18240000u || (control & 0x7ffff000) == 0x18000000u);
	CHECK(control >> 31 && !(DMAC_CH_CONTROL(2) >> 31));
	CHECK_INT(DMAC_CH_CONTROL(2) & 0xfff, n);
	CHECK(!(DMAC_CH_CONTROL(2) & 0xc000000)); /* the same zeros for every word */
	CHECK_INT(DMAC_CH_CONFIG(1), 0xD00B); /* from the DIF's receive request, 5 */
	CHECK_INT(DMAC_CH_CONFIG(2), 0x901);  /* to its send request, 4 */
	CHECK(DIF_TXFCON == 0x101 && DIF_RXFCON == 0x101 && DIF_DMAE == 3);
	CHECK(n && n <= 4080);
	received += n;
	complete();
}

/* What the descriptors send must be the pixels, once each and in order. */
static void check_items(const uint16_t *px, size_t n, unsigned expected) {
	uint32_t at = (uint32_t)(uintptr_t)px;
	size_t sent = 0;
	unsigned i = 0;
	for (;; i++) {
		uint32_t control = items[i].control, count = control & 0xfff;
		bool wide = (control >> 18 & 7) == 2;
		CHECK(items[i].from == at && items[i].to == (uint32_t)(uintptr_t)&dif[0x20 / 4]);
		CHECK((control & 0x7ffff000) == (wide ? 0x14281000u : 0x14241000u));
		CHECK(count && count <= 4080 && (!wide || !(at & 3)));
		at += count * (wide ? 4 : 2);
		sent += count * (wide ? 2 : 1);
		if (!items[i].next)
			break;
		CHECK(!(control >> 31) && items[i].next == (uint32_t)(uintptr_t)&items[i + 1]);
	}
	CHECK(items[i].control >> 31 && sent == n);
	if (expected)
		CHECK_INT(i + 1, expected);
}

int main(void) {
	uint16_t *sdram = mmap((void *)0xA8000000u, 0x801000, PROT_READ | PROT_WRITE,
	        MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
	uint16_t *flash = mmap((void *)0xA0000000u, 0x1000, PROT_READ | PROT_WRITE,
	        MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
	if (sdram == MAP_FAILED || flash == MAP_FAILED) {
		perror("mmap A8000000 and A0000000");
		return 1;
	}

	/* Before the init, and for pixels outside the SDRAM, the CPU sends them. */
	CHECK_INT(sgold_pixels_send(sdram, 4, close_panel, done, &status), 0);
	CHECK(dones == 1 && closes == 1 && !transfer.busy);
	CHECK(sgold_pixels_init());
	CHECK_INT(sgold_pixels_send(flash, 300, close_panel, done, &status), 0);
	CHECK(dones == 2 && closes == 2 && !transfer.busy && DMAC_CH_CONFIG(1) == 0);
	CHECK_INT(sgold_pixels_send(sdram + 0x400000 - 1, 2, close_panel, done, &status), 0);
	CHECK(dones == 3 && DMAC_CH_CONFIG(1) == 0);

	/* A full frame: the stock's order and values (D1), 4080 + 4080 + 3456 words. */
	touches = 0;
	CHECK_INT(sgold_pixels_send(sdram, 132 * 176, close_panel, done, &status), 0);
	static const uint32_t order[] = {DIF_BASE + 0x20, DIF_BASE + 0x20, DIF_BASE + 0x20, DIF_BASE + 0x34,
	        0xF3000120, 0xF3000124, 0xF3000128, 0xF300012C, 0xF3000130, DIF_BASE + 0x5C, DIF_BASE + 0x58,
	        0xF3000130};
	CHECK(touches == sizeof(order) / 4 && !memcmp(touched, order, sizeof(order)));
	CHECK(DIF_TXFCON == 0x101 && DMAC_CH_CONTROL(1) == 0x14281FF0 && DMAC_CH_CONFIG(1) == 0xC901);
	CHECK(DMAC_CH_SRC_ADDR(1) == 0xA8000000 && DIF_DMAE == 1 && DIF_ISR == 1);
	check_items(sdram, 132 * 176, 3);
	CHECK((items[2].control & 0xfff) == 3456 && cleaned >= 132 * 176 * 2 + 3 * 16);
	CHECK(transfer.busy && dones == 3 && closes == 3);
	complete();
	CHECK(!transfer.busy && dones == 4 && closes == 4 && status == 0 && DMAC_TC_CLEAR == 2);
	complete(); /* a second interrupt finds nothing */
	CHECK(dones == 4 && closes == 4);

	/* Every size around the split's limits, at both alignments. */
	for (unsigned odd = 0; odd < 2; odd++)
		for (size_t n = 1; n <= 132 * 176; n += n < 300 || (n > 8100 && n < 8220) || n > 23200 ? 1 : 97) {
			CHECK_INT(sgold_pixels_send(sdram + odd, n, close_panel, done, &status), 0);
			check_items(sdram + odd, n, n < 128 ? 1 : 0);
			complete();
		}

	/* Without done it sleeps until the interrupt. */
	unsigned before = dones;
	on_wait = complete;
	CHECK_INT(sgold_pixels_send(sdram, 200, close_panel, NULL, NULL), 0);
	CHECK(waits == 1 && dones == before && !transfer.busy);

	/* The other users of the DIF wait for a frame in flight. */
	CHECK_INT(sgold_pixels_send(sdram, 200, close_panel, done, &status), 0);
	sgold_pixels_wait();
	CHECK(waits == 2 && dones == before + 1 && status == 0);

	/* Received words, in parts the controller can count. */
	on_wait = arrives;
	CHECK(sgold_dif_receive(sdram, 12288, true));
	CHECK(received == 12288 && invalidated == 24576 && DIF_DMAE == 0 && !transfer.busy);
	CHECK(DIF_RXFCON == 0x100);
	received = 0;
	CHECK(sgold_dif_receive(sdram, 100, false) && received == 100);
	on_wait = NULL;
	posts = 0;
	unsigned had = logs;
	CHECK(!sgold_dif_receive(sdram, 100, false));
	CHECK(!(DMAC_CH_CONFIG(1) & 1) && !(DMAC_CH_CONFIG(2) & 1) && DIF_DMAE == 0 && logs > had);
	logs = 0;

	/* A transfer that never ends: stopped as the stock's abort, the drawer told once. */
	on_wait = NULL;
	posts = 0;
	closes = 0;
	CHECK_INT(sgold_pixels_send(sdram, 200, close_panel, done, &status), 0);
	sgold_pixels_wait();
	CHECK(!transfer.busy && dones == before + 2 && status == -ETIMEDOUT && closes == 1 && logs == 2);
	CHECK(DMAC_CH_CONFIG(1) == 0xC900 && DIF_DMAE == 0 && DIF_TXFCON == 0x101);
	complete();
	CHECK(dones == before + 2);

	/* The UI's own recovery: no done. */
	CHECK_INT(sgold_pixels_send(sdram, 200, close_panel, done, &status), 0);
	CHECK(sgold_pixels_cancel() && !sgold_pixels_cancel() && dones == before + 2 && logs == 4);

	/* A DIF that stays busy after the last word is an error, not a hang. */
	CHECK_INT(sgold_pixels_send(sdram, 200, close_panel, done, &status), 0);
	DIF_CON = DIF_CON_BSY;
	complete();
	CHECK(dones == before + 3 && status == -ETIMEDOUT);
	return check_result("test_sgold_pixels");
}
