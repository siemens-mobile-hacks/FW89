/* SPDX-License-Identifier: MIT */
/* What hal/src/dif/sgold_display.c sends each panel for the stocks' reduced mode and their periodic
 * register list, a line each: "CODE reduced|full|refresh|refresh-reduced|off RESULT WORD...", for
 * test/host/tools/test_sgold_panel_lists.py, which compares them with the stocks' (tools/re/
 * stock_panel_rest.py). The words that hold the contrast are 0 there and here. */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "../../../../hal/src/dif/sgold_display.c"
#include "../../lib/check.h"

#define MAX_WORDS 512
static uint32_t gpio[256], dif[64], other, sent[MAX_WORDS];
static unsigned words;
static uint32_t now;
static struct fw89_board board;

volatile uint32_t *fake_mmio32(uint32_t addr) {
	if (addr == (uint32_t)DIF_BASE + 0x20) {
		CHECK(words < MAX_WORDS);
		CHECK_INT(GPIO_PIN(sirius() ? BRIDGE_CS : LCD_CS), LOW);
		return &sent[words++];
	}
	if (addr - DIF_BASE < sizeof(dif))
		return &dif[(addr - DIF_BASE) / 4];
	if (addr - GPIO_BASE < sizeof(gpio))
		return &gpio[(addr - GPIO_BASE) / 4];
	return &other;
}

const struct fw89_board *fw89_board(void) {
	return &board;
}
bool hal_sgold_generic(void) {
	return false;
}
void hal_sgold_generic_bridge(uint8_t bridge, bool wide, uint8_t fitted) {
	(void)bridge, (void)wide, (void)fitted;
}
uint32_t hal_stm_us(void) {
	return now += 1000;
}
void hal_msleep(uint32_t ms) {
	now += ms * 1000;
}
hal_irqstate_t hal_irq_save(void) {
	return 0;
}
void hal_irq_restore(hal_irqstate_t state) {
	(void)state;
}
void hal_clk32_request(void) {
}
void hal_clk32_release(void) {
}
void hal_mutex_init(hal_mutex_t *m) {
	(void)m;
}
void hal_mutex_lock(hal_mutex_t *m) {
	(void)m;
}
void hal_mutex_unlock(hal_mutex_t *m) {
	(void)m;
}
void hal_log(enum hal_log_level level, const char *fmt, ...) {
	(void)level, (void)fmt;
}
bool sgold_pixels_init(void) {
	return true;
}
int sgold_pixels_send(const uint16_t *px, size_t n, sgold_pixels_close_fn close, hal_dif_done_fn done,
        void *arg) {
	(void)px, (void)n, (void)close, (void)done, (void)arg;
	return 0;
}
bool sgold_pixels_rows(const uint16_t *px, unsigned stride, unsigned w, unsigned h) {
	(void)px, (void)stride, (void)w, (void)h;
	return true;
}
void sgold_pixels_wait(void) {
}
bool sgold_pixels_cancel(void) {
	return false;
}
bool sgold_dif_idle(void) {
	return true;
}

enum { REDUCED, FULL, REFRESH, REFRESH_REDUCED, OFF, CASES };
static const char *const cases[] = {"reduced", "full", "refresh", "refresh-reduced", "off"};

static int run(uint8_t code, int which) {
	board.bridge = code >= 0x30 && code <= 0x32 ? FW89_BRIDGE_S1D13732 : FW89_BRIDGE_S1D13716;
	set_panel(code);
	small_on = true;
	reduced_now = which == REFRESH_REDUCED;
	GPIO_PIN(LCD_CS) = GPIO_PIN(DISP_CS_18) = GPIO_PIN(BRIDGE_CS) = HIGH;
	words = 0;
	bool ls020 = is(0x2c) || is(0x26) || is(0x2d);
	int ret = which == OFF ? !hal_sgold_display_can_off() || ls020 ? -ENOTSUP
	                         : small_off()                         ? 0
	                                                               : -EIO
	          : which >= REFRESH ? hal_sgold_display_refresh()
	          : !hal_sgold_display_can_reduce() ? -ENOTSUP
	          : hal_sgold_display_reduced(which == REDUCED) ? 0
	                                                        : -EIO;
	/* The panel is let go, or the next frame's first command would be a parameter. */
	CHECK_INT(GPIO_PIN(LCD_CS), HIGH);
	CHECK_INT(GPIO_PIN(DISP_CS_18), HIGH);
	CHECK_INT(GPIO_PIN(BRIDGE_CS), HIGH);
	return ret;
}

int main(void) {
	for (unsigned i = 0; i < sizeof(panels) / sizeof(panels[0]); i++) {
		for (int which = 0; which < CASES; which++) {
			uint32_t first[MAX_WORDS];
			hal_sgold_display_contrast(0x70);
			run(panels[i].code, which);
			memcpy(first, sent, sizeof(first));
			hal_sgold_display_contrast(0x71);
			int ret = run(panels[i].code, which);
			printf("%02X %s %d", panels[i].code, cases[which], ret);
			for (unsigned k = 0; k < words; k++) {
				uint32_t word = sent[k];
				if (sirius())
					word = word >> 4 & 0xff;
				if (word != (sirius() ? first[k] >> 4 & 0xff : first[k]))
					word = is(0x29) ? 0x2a00 : 0;
				printf(" %X", (unsigned)word);
			}
			putchar('\n');
		}
	}
	/* Nothing before the first frame of the panels that turn on behind it, or once it is off. */
	set_panel(0x37);
	small_on = false;
	words = 0;
	CHECK_INT(hal_sgold_display_refresh(), -EAGAIN);
	small_on = panel_off = true;
	CHECK_INT(hal_sgold_display_refresh(), -EAGAIN);
	CHECK(!hal_sgold_display_reduced(true));
	CHECK_INT(words, 0);

	/* The SL65's whole switch-off, once. */
	board.bridge = FW89_BRIDGE_S1D13716;
	set_panel(0x2a);
	panel_off = false;
	CHECK(hal_sgold_display_off());
	CHECK(words > 2 && sent[words - 2] == 0x28 && sent[words - 1] == 0x10);
	words = 0;
	CHECK(!hal_sgold_display_off());
	CHECK_INT(words, 0);
	return failures != 0;
}
