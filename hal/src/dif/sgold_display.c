/* SPDX-License-Identifier: MIT */
/* PMB8875 serial DIF, S1D13716 passthrough, LR38826 (doc/hw/sgold-s66-peripherals.md). */
#define FW89_REGS_PMB8875
#include <errno.h>
#include <board.h>
#include <pmb887x.h>
#include <hal/dif.h>
#include <hal/os.h>
#include <hal/sgold.h>
#include <hal/stm.h>

enum {
	AAC_CS = 20,
	CLOCK = 23,
	DATA = 24,
	RS = 25,
	LCD_CS = 26,
	BRIDGE_RESET = 27,
	PANEL_RESET = 52,
	BRIDGE_CS = 54,
	PANEL_CS = 55,
	DISP_CS_18 = 58,
	INPUT = 63,
	LOW = 0x500,
	HIGH = 0x700,
	SERIAL = 0x210,
	WIDTH = 132,
	HEIGHT = 176
};

static void delay_us(unsigned us) {
	uint32_t start = hal_stm_us();
	while (hal_stm_us() - start < us)
		;
}

/* The stock waits for BSY after every TB write. Most 16-bit transfers
 * at BR=1 finish in a short poll. Keep the STM timeout for a stuck DIF
 * without reading the timer or saving registers on every pixel. */
static __attribute__((noinline)) bool wait_idle(void) {
	uint32_t start = hal_stm_us();
	while (DIF_CON & DIF_CON_BSY)
		if (hal_stm_us() - start >= 2000)
			return false;
	return true;
}

static inline __attribute__((always_inline)) bool send_word(uint16_t word) {
	DIF_TB = word;
	for (unsigned i = 0; i < 20; i++)
		if (!(DIF_CON & DIF_CON_BSY))
			return true;
	return wait_idle();
}

static bool bridge_word(bool data, uint16_t word) {
	GPIO_PIN(BRIDGE_CS) = LOW;
	GPIO_PIN(RS) = data ? HIGH : LOW;
	bool ok = send_word(word);
	GPIO_PIN(BRIDGE_CS) = HIGH;
	return ok;
}

static bool command(uint16_t word) {
	GPIO_PIN(LCD_CS) = HIGH;
	delay_us(1);
	GPIO_PIN(LCD_CS) = LOW;
	return send_word(word);
}

static bool window(unsigned x, unsigned y, unsigned w, unsigned h) {
	GPIO_PIN(RS) = HIGH;
	return command(0xef90) && command(0x0900 | (x + w - 1)) && command(0x0800 | x) &&
	       command(0x0b00 | (y + h - 1)) && command(0x0a00 | y) && command(0x0500) &&
	       command(0x0600 | x) && command(0x0700 | y);
}

/* The later R65 boards configure the bridge in 8-bit mode. The LR38826
 * and RGB565 pixels use 16-bit mode. See doc/hw/sgold-r65-peripherals.md. */
static bool wide_mode;

static void serial_mode(bool wide) {
	wide_mode = wide;
	DIF_CON = 0x4000;
	DIF_BR = 1;
	DIF_CON = wide ? 0xf4030 : 0x74030;
	DIF_CON = wide ? 0xfc030 : 0x7c030;
}

/* S1D13732 serial bridge, doc/hw/sgold-sirius.md. */
static bool sirius(void) {
	return fw89_board()->bridge == FW89_BRIDGE_S1D13732;
}

static bool pcf8882(void) {
	return fw89_board()->panel == FW89_PANEL_PCF8882;
}

static bool bridge_register(uint16_t addr, uint16_t value) {
	return bridge_word(false, 0) && bridge_word(true, addr) && bridge_word(true, value);
}

/* The stock's register read (doc/hw/sgold-s66-card.md fact 2): the 8000 that clocks the value
 * into DIF_RB goes with RS low. */
static bool bridge_read(uint16_t addr, uint16_t *value) {
	if (!bridge_word(false, 0x4000) || !bridge_word(true, addr) || !bridge_word(true, 0))
		return false;
	GPIO_PIN(BRIDGE_CS) = LOW;
	GPIO_PIN(RS) = LOW;
	bool ok = send_word(0x8000);
	*value = (uint16_t)DIF_RB;
	GPIO_PIN(BRIDGE_CS) = HIGH;
	return ok;
}

static bool panel_byte(bool data, uint8_t value) {
	GPIO_PIN(LCD_CS) = LOW;
	return bridge_word(false, (data ? 0x1000 : 0x3000) | (value << 4));
}

static bool sirius_init(void) {
	GPIO_PIN(LCD_CS) = 0x300;
	if (!bridge_register(4, 0xc0) || !bridge_register(0x14, 0x1211) ||
	        !bridge_register(0xc, 0x1027) || !bridge_register(0xe, 0x2840) ||
	        !bridge_register(0x10, 0x103) || !bridge_register(0x18, 0) ||
	        !bridge_register(0x12, 0) || !bridge_register(0x14, 0) ||
	        !bridge_register(0x60, 0xc0))
		return false;
	if (pcf8882() && (!bridge_register(0x60, 0xe0) || !bridge_register(0x60, 0xc1)))
		return false;
	GPIO_PIN(LCD_CS) = HIGH;
	if (!bridge_register(0x60, 0))
		return false;
	delay_us(140000);
	if (!pcf8882())
		return true;
	GPIO_PIN(PANEL_RESET) = HIGH;
	delay_us(150);
	GPIO_PIN(PANEL_RESET) = LOW;
	delay_us(150);
	GPIO_PIN(PANEL_RESET) = HIGH;
	delay_us(14000);
	if (!panel_byte(false, 0xd2) || !panel_byte(true, 0) ||
	        !panel_byte(false, 0xc9) || !panel_byte(true, 0) ||
	        !panel_byte(false, 0xd6) || !panel_byte(true, 0) ||
	        !panel_byte(false, 0x26) || !panel_byte(true, 4) || !panel_byte(false, 0x11))
		return false;
	delay_us(122000);
	if (!panel_byte(false, 0xd2) || !panel_byte(true, 1))
		return false;
	delay_us(14000);
	bool ok = panel_byte(false, 0x29) && panel_byte(false, 0x3a) && panel_byte(true, 5);
	GPIO_PIN(LCD_CS) = HIGH;
	return ok;
}

static bool sirius_pixels(const uint16_t *pixels, unsigned stride, unsigned w, unsigned h) {
	if (!bridge_word(false, 0xd000))
		return false;
	GPIO_PIN(RS) = HIGH;
	GPIO_PIN(BRIDGE_CS) = LOW;
	bool ok = true;
	for (unsigned y = 0; y < h && ok; y++)
		for (unsigned x = 0; x < w && ok; x++)
			ok = send_word(pixels[y * stride + x]);
	GPIO_PIN(BRIDGE_CS) = HIGH;
	GPIO_PIN(LCD_CS) = HIGH;
	return ok;
}

/* A phone that matched no board (hal_sgold_generic()): the S1D13732 answers its product code,
 * the S1D13716 doesn't (doc/hw/sgold-generic.md). Read once, in 16-bit mode, after the reset. */
#define S1D13732_PRODUCT 0x706b

static void probe_bridge(bool wide) {
	uint16_t code = 0;
	if (!wide)
		serial_mode(true);
	bool ok = bridge_read(0, &code);
	if (!wide)
		serial_mode(false);
	hal_log(HAL_LOG_INFO, "generic: bridge register 0000 = %04x%s", code, ok ? "" : " (timeout)");
	if (ok && code == S1D13732_PRODUCT && !sirius())
		hal_sgold_generic_bridge(FW89_BRIDGE_S1D13732, true, FW89_PANEL_SSD1286);
	hal_log(HAL_LOG_INFO, "generic: display %s, %s %s (assumed panel)",
	        sirius() ? "S1D13732" : fw89_board()->bridge == FW89_BRIDGE_NONE ? "direct" : "S1D13716",
	        fw89_board()->bridge_wide ? "16-bit" : "8-bit", fw89_board()->panel_name);
}

static hal_mutex_t bridge_mutex;
static bool bridge_mutex_ready;
static bool bridge_up;
static uint32_t session_disp_cs;
static bool session_narrow;

bool hal_sgold_display_init(void) {
	if (!bridge_mutex_ready) {
		hal_mutex_init(&bridge_mutex);
		bridge_mutex_ready = true;
	}
	bridge_up = false;
	bool direct = fw89_board()->bridge == FW89_BRIDGE_NONE;
	if (sirius())
		GPIO_PIN(AAC_CS) = HIGH;
	bool wide = fw89_board()->bridge_wide;
	GPIO_PIN(PANEL_RESET) = LOW;
	if (!direct) {
		GPIO_PIN(PANEL_CS) = LOW;
		GPIO_PIN(BRIDGE_RESET) = LOW;
		GPIO_PIN(BRIDGE_CS) = LOW;
		GPIO_PIN(INPUT) = 2;
	}
	GPIO_PIN(CLOCK) = SERIAL;
	GPIO_PIN(LCD_CS) = HIGH;
	GPIO_PIN(DATA) = SERIAL;
	GPIO_PIN(RS) = HIGH;
	GPIO_PIN(LCD_CS) = HIGH;
	DIF_CLC = 0x100;
	DIF_CON = 0x8000;
	DIF_LCD_UNK9C = 0;
	DIF_TXFCON = 0x101;
	DIF_SYNC_CONFIG = 0;
	DIF_PBCCON = 0;
	if (!direct)
		GPIO_PIN(INPUT) = 0x204;
	DIF_CON = 0;
	if (direct) {
		/* SK65 serial DIF is wired straight to the panel. */
		serial_mode(true);
		delay_us(24000);
		goto release_lr;
	}
	serial_mode(wide);
	if (wide) {
		delay_us(260);
		GPIO_PIN(BRIDGE_RESET) = HIGH;
		delay_us(16);
		GPIO_PIN(BRIDGE_RESET) = LOW;
	}
	delay_us(260);
	GPIO_PIN(BRIDGE_RESET) = HIGH;
	GPIO_PIN(PANEL_CS) = HIGH;
	GPIO_PIN(BRIDGE_CS) = HIGH;
	if (hal_sgold_generic())
		probe_bridge(wide);
	if (sirius())
		return sirius_init();
	if (wide) {
		if (!bridge_word(false, 0) || !bridge_word(true, 0x14) || !bridge_word(true, 0x1600))
			return false;
		bridge_up = fw89_board()->has_card;
	} else if (!bridge_word(false, 0x40) || !bridge_word(true, 0x4c) ||
	           !bridge_word(true, 0) || !bridge_word(false, 0x80) || !bridge_word(true, 3)) {
		return false;
	}
	GPIO_PIN(PANEL_CS) = LOW;
	delay_us(9000);
	GPIO_PIN(LCD_CS) = 0x300;
	if (fw89_board()->panel == FW89_PANEL_SSD1286) {
		delay_us(44000);
		GPIO_PIN(LCD_CS) = HIGH;
		return true;
	}
	GPIO_PIN(RS) = LOW;
	delay_us(19000);
	GPIO_PIN(RS) = HIGH;
	delay_us(19000);
	GPIO_PIN(DATA) = LOW;
	delay_us(19000);
	GPIO_PIN(DATA) = HIGH;
	delay_us(19000);
	GPIO_PIN(LCD_CS) = HIGH;
	GPIO_PIN(DATA) = SERIAL;
	delay_us(24000);
release_lr:
	GPIO_PIN(PANEL_RESET) = HIGH;
	if (!wide && !direct)
		serial_mode(true);
	delay_us(33000);

	if (!command(0xfdfd) || !command(0xfdfd))
		return false;
	delay_us(24000);
	if (!command(0xef00) || !command(0xee04) || !command(0x1b04) ||
	        !command(0xfefe) || !command(0xfefe) || !command(0xef90) ||
	        !command(0x4a04) || !command(0x7f3f) || !command(0xee04) ||
	        !command(0x4306))
		return false;
	delay_us(10000);
	if (!window(0, 0, WIDTH, HEIGHT) || !command(0xef00) || !command(0xee0c) ||
	        !command(0xef90) || !command(0x0080) || !command(0xefb0) ||
	        !command(0x4902) || !command(0xef00) || !command(0x7f01))
		return false;
	static const struct {
		uint16_t command;
		unsigned wait_ms;
	} power[] = {{0xe181, 99}, {0xe202, 74}, {0xe276, 82}, {0xe183, 58}, {0x8001, 205}};
	for (unsigned i = 0; i < sizeof(power) / sizeof(power[0]); i++) {
		if (!command(power[i].command))
			return false;
		delay_us(power[i].wait_ms * 1000);
	}
	return command(0xef90) && command(0);
}

bool hal_sgold_display_write(unsigned x, unsigned y, unsigned w, unsigned h,
        const uint16_t *pixels, unsigned stride) {
	if (!pixels || x >= WIDTH || y >= HEIGHT || !w || w > WIDTH - x || !h ||
	        h > HEIGHT - y || stride < w)
		return false;
	if (pcf8882())
		return panel_byte(false, 0x2a) && panel_byte(true, x) && panel_byte(true, x + w - 1) &&
		       panel_byte(false, 0x2b) && panel_byte(true, y) && panel_byte(true, y + h - 1) &&
		       panel_byte(false, 0x2c) && sirius_pixels(pixels, stride, w, h);
	if (!window(x, y, w, h))
		return false;
	GPIO_PIN(RS) = LOW;
	for (unsigned row = 0; row < h; row++)
		for (unsigned col = 0; col < w; col++)
			if (!send_word(pixels[row * stride + col])) {
				GPIO_PIN(LCD_CS) = HIGH;
				return false;
			}
	GPIO_PIN(LCD_CS) = HIGH;
	return true;
}

/* SSD1286 register transfers. Keep the LCD selected through command,
 * parameter bytes and the following pixel burst. */
void hal_dif_panel_reset(bool active) {
	GPIO_PIN(PANEL_RESET) = active ? LOW : HIGH;
}

static int bytes_out(const uint8_t *bytes, size_t n, bool data) {
	if (!bytes || !n)
		return -EINVAL;
	if (sirius()) {
		for (size_t i = 0; i < n; i++)
			if (!panel_byte(data, bytes[i]))
				return -ETIMEDOUT;
		return 0;
	}
	GPIO_PIN(LCD_CS) = LOW;
	GPIO_PIN(RS) = data ? HIGH : LOW;
	for (size_t i = 0; i < n; i++) {
		if (!send_word(bytes[i])) {
			GPIO_PIN(LCD_CS) = HIGH;
			return -ETIMEDOUT;
		}
	}
	return 0;
}

int hal_dif_write_cmd(const uint8_t *bytes, size_t n) {
	return bytes_out(bytes, n, false);
}

int hal_dif_write_data(const uint8_t *bytes, size_t n) {
	return bytes_out(bytes, n, true);
}

int hal_dif_write_pixels_async(const uint16_t *px, size_t n, hal_dif_done_fn done, void *arg) {
	if (!px || !n)
		return -EINVAL;
	if (sirius()) {
		if (!sirius_pixels(px, n, n, 1))
			return -ETIMEDOUT;
		if (done)
			done(0, arg);
		return 0;
	}
	GPIO_PIN(RS) = HIGH;
	serial_mode(true);
	int status = 0;
	for (size_t i = 0; i < n; i++) {
		if (!send_word(px[i])) {
			status = -ETIMEDOUT;
			break;
		}
	}
	GPIO_PIN(LCD_CS) = HIGH;
	serial_mode(false);
	if (status == 0 && done)
		done(status, arg);
	return status;
}

void hal_s66_bridge_lock(void) {
	if (bridge_mutex_ready)
		hal_mutex_lock(&bridge_mutex);
}

void hal_s66_bridge_unlock(void) {
	if (bridge_mutex_ready)
		hal_mutex_unlock(&bridge_mutex);
}

/* Between frames the stock has 0014 bit 12 clear and DISP_CS_18 high (facts 9-10); FW89's
 * display keeps 0014 at 1600 and doesn't drive DISP_CS_18, so a session switches both. */
bool hal_s66_bridge_begin(void) {
	if (!bridge_up)
		return false;
	hal_mutex_lock(&bridge_mutex);
	session_narrow = !wide_mode;
	if (session_narrow)
		serial_mode(true);
	GPIO_PIN(LCD_CS) = HIGH;
	session_disp_cs = GPIO_PIN(DISP_CS_18);
	GPIO_PIN(DISP_CS_18) = HIGH;
	bridge_register(0x14, 0x0600);
	return true;
}

void hal_s66_bridge_end(void) {
	bridge_register(0x14, 0x1600);
	GPIO_PIN(DISP_CS_18) = session_disp_cs;
	if (session_narrow)
		serial_mode(false);
	hal_mutex_unlock(&bridge_mutex);
}

bool hal_s66_bridge_read(uint16_t addr, uint16_t *value) {
	return bridge_read(addr, value);
}

bool hal_s66_bridge_write(uint16_t addr, uint16_t value) {
	return bridge_register(addr, value);
}
