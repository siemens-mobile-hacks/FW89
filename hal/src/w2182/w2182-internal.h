/* SPDX-License-Identifier: MIT */
/*
 * The W2182 sequences (w2182_seq.c) run on these accessors so that the host test
 * (test/host/hal/test_w2182.c) can check them write by write; w2182_chip.c binds them to the
 * hardware.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <hal/w2182.h>

/* SGOLD2 pins (doc/hw/board-s75.md facts 25-27); w2182_chip.c checks them against the bsp's names.
 */
#define W2182_PIN_RESET   89  /* CLKOUT2 = DIF_RESET */
#define W2182_PIN_MM_EN   112 /* I2S1_CLK1 = MM_EN */
#define W2182_PIN_BYPASS  87  /* CIF_HSYNC = DIF_BYPASS (the W2182's AD2) */
#define W2182_PIN_CIF_PD  113
#define W2182_PIN_MM_INT0 90 /* CIF_RESET */
#define W2182_PIN_MM_INT1 63 /* DSPIN1 */

/* MMICIF register offsets (bsp pmb8876_regs.h names). */
#define W2182_MMICIF_CLC    0x00u
#define W2182_MMICIF_CONFIG 0x08u
#define W2182_MMICIF_2C     0x2Cu
#define W2182_MMICIF_44     0x44u
#define W2182_MMICIF_48     0x48u
#define W2182_MMICIF_4C     0x4Cu
#define W2182_MMICIF_50     0x50u
#define W2182_MMICIF_54     0x54u
#define W2182_MMICIF_IRQSM  0x70u
#define W2182_MMICIF_IRQSC  0x78u
#define W2182_MMICIF_80     0x80u

/* Offsets in the MMICIF's W2182 window (MMICIF_MMAP_BASE). */
#define W2182_BUS_DATA       0x00000u
#define W2182_BUS_STATUS_FW  0xF0000u /* the stock's own driver (id read) */
#define W2182_BUS_STATUS_ATI 0x20000u /* the stock's ATI library (registers) */
#define W2182_BUS_READY      0x80u
#define W2182_BUS_REG_CMD    0x10000u
/* Longest wait for the ready bit (the stock gives up after a count of 5000, unit unknown). */
#define W2182_BUS_TIMEOUT_US 10000u

/* The stock waits in GSM frames of 4.615 ms; FW89 waits the whole frames in real time. */
#define W2182_FRAMES_MS(n) (((n) * 4615u + 999u) / 1000u)

struct w2182_io {
	void (*pin_config)(unsigned int pin, uint32_t config);
	void (*pin_write)(unsigned int pin, bool high);
	/* The W2182's only clock, CLK32 on GPIO 61 (doc/hw/w2182.md fact 26). */
	void (*clk32)(bool on);
	uint32_t (*mmicif_read)(uint32_t off);
	void (*mmicif_write)(uint32_t off, uint32_t value);
	void (*bus_write16)(uint32_t off, uint16_t value);
	uint16_t (*bus_read16)(uint32_t off);
	void (*bus_write32)(uint32_t off, uint32_t value);
	uint32_t (*bus_read32)(uint32_t off);
	void (*bus_read32s)(uint32_t off, uint32_t *out, unsigned int n); /* one port, n times */
	void (*bus_write8)(uint32_t off, uint8_t value);
	uint8_t (*bus_read8)(uint32_t off);
	void (*sleep_ms)(uint32_t ms);
	uint64_t (*time_us)(void);
};

const struct w2182_io *w2182_host_bus(void);

struct w2182_reg_value {
	uint32_t reg;
	uint32_t value;
};

/* The stock's GPIO block writes, in its order (doc/hw/w2182.md, "GPIO block"). */
extern const struct w2182_reg_value w2182_gpio_setup[8];

int w2182_seq_power_up(const struct w2182_io *io, uint32_t *id);
int w2182_seq_read(const struct w2182_io *io, uint32_t reg, uint32_t *value);
void w2182_seq_write(const struct w2182_io *io, uint32_t reg, uint32_t value);
int w2182_seq_gpio_safe(const struct w2182_io *io, uint32_t *gpio_0_15, uint32_t *gpio_16_31);
void w2182_seq_power_down(const struct w2182_io *io);
/* hal_w2182_hold_flash_off()'s sequence; r must not be NULL. */
int w2182_seq_hold_flash_off(const struct w2182_io *io, struct hal_w2182_report *r);
/* The chip-side panel strap and the panel's reset release (doc/hw/w2182.md facts 37-39). */
int w2182_seq_panel_detect(const struct w2182_io *io, struct hal_w2182_panel *p);
void w2182_seq_panel_reset_release(const struct w2182_io *io);
/* One of the stock's set-up stages (enum hal_w2182_stage); -EINVAL for an unknown one. */
int w2182_seq_stage(const struct w2182_io *io, unsigned int stage);
/* Pin bypass on (host bus off, CLK32 off, DIF pins on the DIF) or off (fact 40). */
void w2182_seq_bypass(const struct w2182_io *io, bool on);
/*
 * The registers the stock's code reads or writes by a constant number (v40, the chip library
 * A0350000-A0440000: 297), and four more the stock's set-up writes through other paths (0x190,
 * the PLL; 0x400 and 0x7C0, the display port, facts 45 and 47; 0x490, the strap input, fact 38),
 * for hal_w2182_snapshot() and hal_w2182_dump().
 */
#define W2182_DUMP_REGS 301
extern const uint16_t w2182_dump_regs[W2182_DUMP_REGS];
/*
 * Reads, without a write to the chip, a chip that something else powered and set up (the stock
 * before the memory card boot): the host bus on with CLK32, the id through the stock driver's
 * status (polled, then without the ready bit), then every w2182_dump_regs register without the
 * ready bit. *id is what the id read returned; -ENODEV if it isn't the W2182's.
 */
int w2182_seq_snapshot(const struct w2182_io *io, uint32_t *id, uint32_t values[W2182_DUMP_REGS]);
/* RAM boot writes only the stock's (register, value) pairs (D38). */
bool w2182_write_allowed(uint32_t reg, uint32_t value);
