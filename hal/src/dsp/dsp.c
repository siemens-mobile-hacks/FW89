/* SPDX-License-Identifier: MIT */
/*
 * The DSP's ARM side. Clock, start and boot pipe follow the stock firmware (doc/hw/dsp-boot.md
 * facts 3-9); the reset is the bsp's validated one (unit/dsp/dsp-hw.c); the interrupt
 * acknowledge is the stock's (doc/hw/dsp-audio-el71.md fact 31).
 */
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <board.h>
#include <hal/dsp.h>
#include <hal/gpio.h>
#ifdef FW89_S66_RAM_104
#include <hal/keypad.h>
#endif
#include <hal/os.h>
#ifdef FW89_BOARD_CPU_PMB8875
#define FW89_REGS_PMB8875
#endif
#include <pmb887x.h>

#define SHARED ((volatile uint16_t *)DSP_RAM_BASE)

#define BOOT_TYPE    2u
#define BOOT_ADDRESS 3u
#define BOOT_COUNT   4u
#define BOOT_DATA    5u
#define BOOT_FLAG    BIT(0)

#define START_TIMEOUT_US  100000u
#define RECORD_TIMEOUT_US 20000u
#define RESET_FLAGS_US    1000u

#ifndef FW89_BOARD_CPU_PMB8875
#define CON2_FIELDS   (CGU_CON2_DSP_CLKSEL | CGU_CON2_MS_CLKSEL)
#define CON2_RUNNING  (CGU_CON2_DSP_CLKSEL_PHASE1 | CGU_CON2_MS_CLKSEL_PLL)
#define CON2_GATED    (CGU_CON2_DSP_CLKSEL_DISABLE | CGU_CON2_MS_CLKSEL_DISABLE_01)
#define OSC_PHASE1_ON (CGU_OSC_PHASE1_POWER_UP | CGU_OSC_PHASE1_BYPASS_N)

#endif

static struct {
	hal_irq_handler_t handler;
	void *arg;
} lines[HAL_DSP_IRQ_LINES];

static bool wait_flags_clear(uint16_t flags, uint32_t timeout_us) {
	uint64_t start = hal_time_us();

	while ((DSP_COM_STATUS & flags) != 0) {
		if (hal_time_us() - start >= timeout_us)
			return (DSP_COM_STATUS & flags) == 0;
	}
	return true;
}

static bool mask_rom_ready(void) {
	uint16_t family = SHARED[0] & 0xFF00u;

	return (family == 0x0800u || family == 0x0600u) && (DSP_COM_STATUS & BOOT_FLAG) == 0;
}

static int wait_mask_rom(uint16_t *mask) {
	uint64_t start = hal_time_us();

	while (!mask_rom_ready()) {
		if (hal_time_us() - start >= START_TIMEOUT_US) {
			if (!mask_rom_ready())
				return -ETIMEDOUT;
			break;
		}
	}
	if (mask)
		*mask = SHARED[0];
	return 0;
}

#ifndef FW89_BOARD_CPU_PMB8875
void hal_dsp_clock(bool on) {
	hal_irqstate_t state = hal_irq_save();

	if (on) {
		CGU_OSC |= OSC_PHASE1_ON;
		CGU_CON2 = (CGU_CON2 & ~CON2_FIELDS) | CON2_RUNNING;
	} else {
		CGU_CON2 = (CGU_CON2 & ~CON2_FIELDS) | CON2_GATED;
	}
	hal_irq_restore(state);
}

void hal_dsp_i2s_pins(void) {
	static const uint8_t pins[] = {GPIO_I2S2_CLK0, GPIO_I2S2_RX, GPIO_I2S2_TX, GPIO_I2S2_WA0,
	        GPIO_I2S2_CLK1, GPIO_I2S2_WA1};

	for (size_t i = 0; i < sizeof(pins); i++) {
		unsigned int pin = pins[i];

		hal_gpio_config(pin, hal_gpio_get_config(pin) | HAL_GPIO_ENAQ);
		if (pin == GPIO_I2S2_RX)
			hal_gpio_config(pin, HAL_GPIO_IN_ALT(0) | HAL_GPIO_PULLUP);
		else
			hal_gpio_config(pin, HAL_GPIO_OUT_ALT(0) | HAL_GPIO_OUTPUT | HAL_GPIO_PULLUP);
	}
}

void hal_dsp_i2s_park(void) {
	static const struct {
		uint8_t pin;
		uint16_t config;
	} park[] = {
	        {GPIO_I2S2_CLK0, HAL_GPIO_MANUAL | HAL_GPIO_OUTPUT},
	        {GPIO_I2S2_RX, HAL_GPIO_ENAQ | HAL_GPIO_MANUAL},
	        {GPIO_I2S2_TX, HAL_GPIO_MANUAL | HAL_GPIO_OUTPUT},
	        {GPIO_I2S2_WA0, HAL_GPIO_MANUAL | HAL_GPIO_HIGH | HAL_GPIO_OUTPUT},
	        {GPIO_I2S2_CLK1, HAL_GPIO_MANUAL | HAL_GPIO_OUTPUT},
	        {GPIO_I2S2_WA1, HAL_GPIO_MANUAL | HAL_GPIO_HIGH | HAL_GPIO_OUTPUT},
	};

	for (size_t i = 0; i < sizeof(park) / sizeof(park[0]); i++)
		hal_gpio_config(park[i].pin, park[i].config);
}

#else

/* Two writes in the stock's order both ways (doc/hw/sgold-s66-dsp.md "The DSP's clock"). */
void hal_dsp_clock(bool on) {
	hal_irqstate_t state = hal_irq_save();

	CGU_CON2 = (CGU_CON2 & ~CGU_CON2_MS_CLKSEL) |
	           (on ? CGU_CON2_MS_CLKSEL_PLL : CGU_CON2_MS_CLKSEL_DISABLE_01);
	CGU_CON2 = (CGU_CON2 & ~CGU_CON2_DSP_CLKSEL) |
	           (on ? CGU_CON2_DSP_CLKSEL_PLL : CGU_CON2_DSP_CLKSEL_DISABLE);
	hal_irq_restore(state);
}

#endif

bool hal_dsp_active(void) {
	return (CGU_STAT & CGU_STAT_DSP_CLK) != 0;
}

#if defined(FW89_BOARD_CPU_PMB8875) && defined(FW89_S66_RAM)
/* doc/hw/sgold-s66-dsp.md. Keep both system buses on the oscillator
 * for cable boot. A faster boot may already have selected the PLL. */
static int s66_audio_clock(void) {
	const uint32_t fields = CGU_CON2_DSP_CLKSEL | CGU_CON2_MS_CLKSEL;
	const uint32_t running = CGU_CON2_DSP_CLKSEL_PLL | CGU_CON2_MS_CLKSEL_PLL;
	uint32_t osc = CGU_OSC, con2 = CGU_CON2;
	uint32_t n = 1 + ((osc & CGU_OSC_NDIV) >> CGU_OSC_NDIV_SHIFT);
	uint32_t m = 1 + ((osc & CGU_OSC_MDIV) >> CGU_OSC_MDIV_SHIFT);
	if (n != 4 * m || !(osc & CGU_OSC_PLL_POWER_UP))
		return -ENOTSUP;
	if ((osc & CGU_OSC_PLL_BYPASS_N) && (con2 & fields) == running)
		return (CGU_STAT & CGU_STAT_LOCK) ? 0 : -EIO;
	if (osc != 0x01070001 || CGU_CON1 || con2)
		return -ENOTSUP;

	uint64_t start = hal_time_us();
	while (!(CGU_STAT & CGU_STAT_LOCK)) {
		if (hal_time_us() - start >= START_TIMEOUT_US)
			return -ETIMEDOUT;
	}

	CGU_OSC = osc | CGU_OSC_PLL_BYPASS_N;
	CGU_CON2 = running;
	if (CGU_CON2 != running || CGU_OSC != (osc | CGU_OSC_PLL_BYPASS_N) ||
	        !(CGU_STAT & CGU_STAT_LOCK)) {
		CGU_CON2 = con2;
		CGU_OSC = osc;
		return -EIO;
	}
#ifdef FW89_S66_RAM_104
	hal_s66_keypad_after_clock();
#endif
	return 0;
}
#endif

int hal_dsp_start(uint16_t *mask) {
#if defined(FW89_BOARD_CPU_PMB8875) && defined(FW89_S66_RAM)
	int ret = s66_audio_clock();
	if (ret < 0)
		return ret;
#endif
	DSP_CLC = 1u << MOD_CLC_RMC_SHIFT;
#ifndef FW89_BOARD_CPU_PMB8875
	hal_dsp_clock(true);
#endif
	SCU_DSP_INT = 0;
#ifdef FW89_BOARD_CPU_PMB8875
	if (!wait_flags_clear(BOOT_FLAG, START_TIMEOUT_US))
		return -ETIMEDOUT;
#endif
	return wait_mask_rom(mask);
}

#ifdef FW89_BOARD_CPU_PMB8875
/* The stock's steps (doc/hw/sgold-s66-dsp.md "Restarting the DSP"). */
int hal_dsp_reset(uint16_t *mask) {
	DSP_CLC = 1u << MOD_CLC_RMC_SHIFT;
	DSP_COM_CLEAR = UINT16_MAX;
	SHARED[0] = 0;
	SCU_RST_REQ |= SCU_RST_REQ_DSP;
	wait_flags_clear(BOOT_FLAG, RESET_FLAGS_US);
	SCU_RST_REQ &= ~SCU_RST_REQ_DSP;
	SCU_DSP_INT &= ~SCU_DSP_INT_REQ;
	return wait_mask_rom(mask);
}
#else
int hal_dsp_reset(uint16_t *mask) {
	DSP_CLC = 1u << MOD_CLC_RMC_SHIFT;
	hal_dsp_clock(true);
	DSP_COM_CLEAR = UINT16_MAX;
	SCU_DSP_INT = 0;
	SHARED[0] = 0;
	SCU_RST_REQ = SCU_RST_REQ_DSP;
	/* As the stock (doc/hw/dsp-boot.md fact 47); a hung DSP may never clear them. */
	wait_flags_clear(UINT16_MAX, RESET_FLAGS_US);
	SCU_RST_REQ = 0;
	return wait_mask_rom(mask);
}

#endif

static int boot_submit(void) {
	DSP_COM_SET = BOOT_FLAG;
	SCU_DSP_INT = BOOT_FLAG;
	SCU_DSP_INT = 0;
	return wait_flags_clear(BOOT_FLAG, RECORD_TIMEOUT_US) ? 0 : -ETIMEDOUT;
}

int hal_dsp_boot_write(enum hal_dsp_boot type, uint16_t address, const uint16_t *words, size_t n) {
	if ((type != HAL_DSP_PLOAD && type != HAL_DSP_DLOAD) || n > HAL_DSP_BOOT_MAX_WORDS)
		return -EINVAL;
	SHARED[BOOT_TYPE] = (uint16_t)type;
	SHARED[BOOT_ADDRESS] = address;
	SHARED[BOOT_COUNT] = (uint16_t)n;
	for (size_t i = 0; i < n; i++)
		SHARED[BOOT_DATA + i] = words[i];
	return boot_submit();
}

int hal_dsp_boot_read(enum hal_dsp_boot type, uint16_t address, uint16_t *words, size_t n) {
	int ret;

	if ((type != HAL_DSP_PREAD && type != HAL_DSP_DREAD) || n > HAL_DSP_BOOT_MAX_WORDS)
		return -EINVAL;
	SHARED[BOOT_TYPE] = (uint16_t)type;
	SHARED[BOOT_ADDRESS] = address;
	SHARED[BOOT_COUNT] = (uint16_t)n;
	if ((ret = boot_submit()) < 0)
		return ret;
	for (size_t i = 0; i < n; i++)
		words[i] = SHARED[BOOT_DATA + i];
	return 0;
}

int hal_dsp_boot_branch(uint16_t address) {
	SHARED[BOOT_TYPE] = HAL_DSP_BRANCH;
	SHARED[BOOT_ADDRESS] = address;
	return boot_submit();
}

uint16_t hal_dsp_shared_get(unsigned int word) {
	return SHARED[word];
}

void hal_dsp_shared_set(unsigned int word, uint16_t value) {
	SHARED[word] = value;
}

void hal_dsp_shared_read(unsigned int word, uint16_t *dst, size_t n) {
	for (size_t i = 0; i < n; i++)
		dst[i] = SHARED[word + i];
}

void hal_dsp_shared_read_stride(unsigned int word, uint16_t *dst, size_t n, unsigned int stride) {
	for (size_t i = 0; i < n; i++)
		dst[i * stride] = SHARED[word + i];
}

void hal_dsp_shared_write(unsigned int word, const uint16_t *src, size_t n) {
	for (size_t i = 0; i < n; i++)
		SHARED[word + i] = src[i];
}

static inline void store_pair(volatile uint16_t *dst, uint32_t value) {
	dst[0] = value;
	dst[1] = value >> 16;
}

/* Transpose six slots directly into the shared window, newest first.
 * Keep the halfword stores in column pairs within ARMv5's immediate range. */
void hal_dsp_shared_transpose6(unsigned word, const int32_t *src, unsigned stride) {
	volatile uint16_t *dst = SHARED + word;
	for (unsigned i = 0; i < 32; i++) {
		const int32_t *p = src + i * stride;
		store_pair(dst + 0 * 64, p[0]);
		store_pair(dst + 1 * 64, p[-1]);
		store_pair(dst + 2 * 64, p[-2]);
		store_pair(dst + 3 * 64, p[-3]);
		store_pair(dst + 4 * 64, p[-4]);
		store_pair(dst + 5 * 64, p[-5]);
		dst += 2;
	}
}

void hal_dsp_shared_write_s32(unsigned int word, const int32_t *src, size_t n) {
	for (size_t i = 0; i < n; i++) {
		uint32_t v = (uint32_t)src[i];
		SHARED[word++] = (uint16_t)v;
		SHARED[word++] = (uint16_t)(v >> 16);
	}
}

void hal_dsp_shared_write_be(unsigned int word, const uint8_t *src, size_t bytes) {
	while (bytes >= 2) {
		SHARED[word++] = (uint16_t)(src[0] << 8 | src[1]);
		src += 2;
		bytes -= 2;
	}
	if (bytes)
		SHARED[word] = (uint16_t)(src[0] << 8);
}

void hal_dsp_shared_fill(unsigned int word, uint16_t value, size_t n) {
	for (size_t i = 0; i < n; i++)
		SHARED[word + i] = value;
}

void hal_dsp_flags_set(uint16_t flags) {
	DSP_COM_SET = flags;
}

void hal_dsp_flags_clear(uint16_t flags) {
	DSP_COM_CLEAR = flags;
}

uint16_t hal_dsp_flags(void) {
	return (uint16_t)DSP_COM_STATUS;
}

void hal_dsp_signal(uint16_t mask) {
	SCU_DSP_INT = mask & SCU_DSP_INT_REQ;
	SCU_DSP_INT = 0;
}

static void dsp_irq(int irq, void *arg) {
	unsigned int line = (unsigned int)(irq - VIC_SCU_DSP0_IRQ);

	(void)arg;
	SCU_DSP_SRC(line) = SCU_DSP_SRC(line) | MOD_SRC_CLRR;
	if (lines[line].handler)
		lines[line].handler(irq, lines[line].arg);
}

int hal_dsp_irq_attach(unsigned int line, hal_irq_handler_t handler, void *arg) {
	int irq = VIC_SCU_DSP0_IRQ + (int)line;
	int ret;

	if (line >= HAL_DSP_IRQ_LINES || handler == NULL)
		return -EINVAL;
	lines[line].handler = handler;
	lines[line].arg = arg;
	if ((ret = hal_irq_attach(irq, dsp_irq, NULL)) < 0)
		return ret;
	hal_irq_set_prio(irq, HAL_IRQ_PRIO_DEFAULT);
	hal_dsp_irq_enable(line, true);
	return 0;
}

void hal_dsp_irq_enable(unsigned int line, bool enable) {
	int irq = VIC_SCU_DSP0_IRQ + (int)line;

	if (line >= HAL_DSP_IRQ_LINES)
		return;
	if (enable) {
		SCU_DSP_SRC(line) = MOD_SRC_SRE | MOD_SRC_CLRR;
		hal_irq_enable(irq);
	} else {
		hal_irq_disable(irq);
		SCU_DSP_SRC(line) = MOD_SRC_CLRR;
	}
}
