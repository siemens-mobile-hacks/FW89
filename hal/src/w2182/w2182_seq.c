/* SPDX-License-Identifier: MIT */
/*
 * The stock S75's W2182 sequences (doc/hw/w2182.md; v40 addresses there): power-up with the
 * CLK32 clock and MMICIF set-up (A02AE9EC), the host-bus pin switch (A02AEDC0), the id read
 * (A02AF36C), the GPIO block set-up (A038B3B8), register access (A03F18EC, A03F195C) and power-down
 * (A02AEF98, A02AED38).
 */
#include <errno.h>
#include <stddef.h>

#include <hal/w2182.h>

#include "w2182-internal.h"

/* SGOLD2 GPIO_PIN values: manual output low, the host-bus functions, the idle inputs. */
#define CFG_OUT_LOW   0x0500u
#define CFG_BUS_DATA  0x0033u /* in and out ALT2 */
#define CFG_BUS_CTRL  0x0030u /* out ALT2 */
#define CFG_BUS_WAIT  0xA003u /* WAITB: in ALT2, pull-up */
#define CFG_MM_INT0   0x0002u
#define CFG_MM_INT1   0x0003u
#define CFG_IDLE      0xC100u
#define CFG_IDLE_DIF0 0xA100u

/* Stock pin tables A0436704 (power), A04366BC (bus control), A043653C/A04365FC (bus data). */
static const uint8_t power_pins[] = {
        W2182_PIN_RESET, W2182_PIN_MM_EN, W2182_PIN_BYPASS, W2182_PIN_CIF_PD};
static const uint8_t ctrl_pins[] = {25, 26, 96, 97, 98};            /* DIF_CD, CS1, CS2, WR, RD */
#define PIN_WAIT 86                                                 /* CIF_PCLK = WAITB */
static const uint8_t data_pins[] = {78, 79, 80, 81, 82, 83, 84, 85, /* CIF_D0-7 = DQ0-7 */
        24, 30, 23, 91, 92, 93, 94, 95};                            /* DIF_D0-7 = DQ8-15 */
#define PIN_DIF_D0 24

const struct w2182_reg_value w2182_gpio_setup[8] = {
        {0x41C, 0x02080000},
        {0x420, 0x00060000},
        {0x424, 0x000013F7},
        {0x42C, 0x00000008},
        {0x428, 0x003C0000},
        {0x830, 0x00010000},
        {0x834, 0x0000FF02},
        {0x838, 0x003C0000},
};

static void mmicif_update(const struct w2182_io *io, uint32_t off, uint32_t clear, uint32_t set) {
	io->mmicif_write(off, (io->mmicif_read(off) & ~clear) | set);
}

static void mmicif_setup(const struct w2182_io *io) {
	io->mmicif_write(
	        W2182_MMICIF_CLC, (io->mmicif_read(W2182_MMICIF_CLC) & 0xFF0000C2u) | 0x10100u);
	mmicif_update(io, W2182_MMICIF_CONFIG, 0x3u, 0x1u);
	io->mmicif_write(W2182_MMICIF_2C, 0x02000000u);
	mmicif_update(io, W2182_MMICIF_44, 0x3D0u, 0x40u);
	io->mmicif_write(W2182_MMICIF_48, 0x0400090Au);
	io->mmicif_write(W2182_MMICIF_4C, 0);
	io->mmicif_write(W2182_MMICIF_50, 0x1F1F1F00u);
	io->mmicif_write(W2182_MMICIF_54, 0x09000200u);
	io->mmicif_write(W2182_MMICIF_IRQSC, 0xFFu);
	io->mmicif_write(W2182_MMICIF_IRQSM, 0xFFu);
	io->mmicif_write(W2182_MMICIF_80, 0);
	mmicif_update(io, W2182_MMICIF_44, 0x3C0u, 0x140u);
}

static int bus_wait_ready(const struct w2182_io *io, uint32_t status) {
	const uint64_t start = io->time_us();

	/* The time comes before each look: a thread held off past the deadline looks once more. */
	for (;;) {
		const bool past = io->time_us() - start > W2182_BUS_TIMEOUT_US;

		if (io->bus_read16(status) & W2182_BUS_READY)
			return 0;
		if (past)
			return -ETIMEDOUT;
	}
}

/*
 * After a write to 0x018 the chip no longer raises the ready bit but still answers (fact 49); the
 * stock never waits for it on register reads (fact 46). Cleared by the next power-up.
 */
static bool ready_bit_lost;

static uint32_t read_unpolled(const struct w2182_io *io, uint32_t reg) {
	io->bus_write16(W2182_BUS_STATUS_ATI, 0);
	io->bus_write32(W2182_BUS_DATA, W2182_BUS_REG_CMD + reg);
	return io->bus_read32(W2182_BUS_DATA);
}

static int bus_read(const struct w2182_io *io, uint32_t status, uint32_t reg, uint32_t *value) {
	io->bus_write16(status, 0);
	io->bus_write32(W2182_BUS_DATA, W2182_BUS_REG_CMD + reg);
	const int ret = bus_wait_ready(io, status);
	*value = ret < 0 ? 0 : io->bus_read32(W2182_BUS_DATA);
	return ret;
}

/* Fact 6 (A02AEDC0); out of the pin bypass the clock comes back before GPIO 87 goes low. */
static void host_bus_on(const struct w2182_io *io, bool clk32) {
	io->pin_config(W2182_PIN_MM_INT0, CFG_MM_INT0);
	io->pin_config(W2182_PIN_MM_INT1, CFG_MM_INT1);
	for (size_t i = 0; i < sizeof(ctrl_pins); i++)
		io->pin_config(ctrl_pins[i], CFG_BUS_CTRL);
	io->pin_config(PIN_WAIT, CFG_BUS_WAIT);
	if (clk32)
		io->clk32(true);
	io->pin_write(W2182_PIN_BYPASS, false);
	io->sleep_ms(W2182_FRAMES_MS(4));
	for (size_t i = 0; i < sizeof(data_pins); i++)
		io->pin_config(data_pins[i], CFG_BUS_DATA);
}

/* Fact 9 (A02AEF98). */
static void host_bus_off(const struct w2182_io *io) {
	for (size_t i = 0; i < sizeof(data_pins); i++)
		io->pin_config(data_pins[i], data_pins[i] == PIN_DIF_D0 ? CFG_IDLE_DIF0 : CFG_IDLE);
	io->pin_write(W2182_PIN_BYPASS, true);
}

int w2182_seq_power_up(const struct w2182_io *io, uint32_t *id) {
	ready_bit_lost = false;
	for (size_t i = 0; i < sizeof(power_pins); i++)
		io->pin_config(power_pins[i], CFG_OUT_LOW);
	io->clk32(true);
	mmicif_setup(io);
	io->pin_write(W2182_PIN_RESET, false);
	io->pin_write(W2182_PIN_MM_EN, true);
	io->pin_write(W2182_PIN_BYPASS, false);
	io->sleep_ms(W2182_FRAMES_MS(4));
	io->pin_write(W2182_PIN_RESET, true);
	io->sleep_ms(W2182_FRAMES_MS(4));
	host_bus_on(io, false);

	uint32_t value;
	int ret = bus_read(io, W2182_BUS_STATUS_FW, 0, &value);
	if (id)
		*id = value;
	if (ret < 0)
		return ret;
	if (value != HAL_W2182_CHIP_ID)
		return -ENODEV;
	mmicif_update(io, W2182_MMICIF_44, 0, 0x18u);
	return 0;
}

int w2182_seq_read(const struct w2182_io *io, uint32_t reg, uint32_t *value) {
	if (ready_bit_lost) {
		*value = read_unpolled(io, reg);
		return 0;
	}
	return bus_read(io, W2182_BUS_STATUS_ATI, reg, value);
}

void w2182_seq_write(const struct w2182_io *io, uint32_t reg, uint32_t value) {
	if (reg == 0x018)
		ready_bit_lost = true;
	io->bus_write16(W2182_BUS_STATUS_ATI, 0);
	io->bus_write32(W2182_BUS_DATA, W2182_BUS_REG_CMD + reg);
	io->bus_write32(W2182_BUS_DATA, value);
}

int w2182_seq_gpio_safe(const struct w2182_io *io, uint32_t *gpio_0_15, uint32_t *gpio_16_31) {
	uint32_t lo, hi;

	for (size_t i = 0; i < sizeof(w2182_gpio_setup) / sizeof(w2182_gpio_setup[0]); i++)
		w2182_seq_write(io, w2182_gpio_setup[i].reg, w2182_gpio_setup[i].value);
	int ret = w2182_seq_read(io, HAL_W2182_REG_GPIO_0_15, &lo);
	if (ret == 0)
		ret = w2182_seq_read(io, HAL_W2182_REG_GPIO_16_31, &hi);
	else
		hi = 0;
	if (gpio_0_15)
		*gpio_0_15 = lo;
	if (gpio_16_31)
		*gpio_16_31 = hi;
	if (ret < 0)
		return ret;
	return (lo & (HAL_W2182_GPIO3_OE | HAL_W2182_GPIO3_LEVEL)) == HAL_W2182_GPIO3_OE ? 0 : -EIO;
}

void w2182_seq_power_down(const struct w2182_io *io) {
	host_bus_off(io);

	io->pin_write(W2182_PIN_RESET, false);
	io->sleep_ms(W2182_FRAMES_MS(3));
	io->pin_write(W2182_PIN_RESET, true);
	io->sleep_ms(W2182_FRAMES_MS(3));
	io->pin_write(W2182_PIN_MM_EN, false);
	io->sleep_ms(W2182_FRAMES_MS(3));
	io->pin_write(W2182_PIN_RESET, false);
	io->clk32(false);
}

int w2182_seq_hold_flash_off(const struct w2182_io *io, struct hal_w2182_report *r) {
	r->gpio = -ENODEV;
	r->gpio_0_15 = 0;
	r->gpio_16_31 = 0;
	r->power_up = w2182_seq_power_up(io, &r->id);
	if (r->power_up == 0)
		r->gpio = w2182_seq_gpio_safe(io, &r->gpio_0_15, &r->gpio_16_31);
	if (r->gpio < 0) {
		w2182_seq_power_down(io);
		return r->power_up < 0 ? r->power_up : r->gpio;
	}
	return 0;
}

const uint16_t w2182_dump_regs[W2182_DUMP_REGS] = {
        0x000, 0x004, 0x010, 0x014, 0x018, 0x01C, 0x020, 0x024, 0x028, 0x02C, 0x030, 0x034, 0x038,
        0x03C, 0x040, 0x044, 0x058, 0x080, 0x084, 0x088, 0x08C, 0x090, 0x094, 0x098, 0x09C, 0x0A0,
        0x0B4, 0x0B8, 0x0BC, 0x0C0, 0x0C4, 0x0CC, 0x0D0, 0x0D4, 0x0D8, 0x0DC, 0x144, 0x148, 0x158,
        0x15C, 0x188, 0x18C, 0x190, 0x194, 0x198, 0x19C, 0x1A4, 0x1C4, 0x1CC, 0x1F4, 0x204, 0x214,
        0x21C, 0x244, 0x24C, 0x2F8, 0x400, 0x404, 0x408, 0x40C, 0x410, 0x414, 0x418, 0x41C, 0x420,
        0x424, 0x428, 0x42C, 0x44C, 0x450, 0x458, 0x46C, 0x470, 0x478, 0x48C, 0x490, 0x494, 0x4B0,
        0x4B4, 0x4BC, 0x4D0, 0x4D4, 0x4D8, 0x4DC, 0x4E0, 0x4E4, 0x4F0, 0x510, 0x550, 0x55C, 0x560,
        0x564, 0x568, 0x56C, 0x570, 0x574, 0x578, 0x57C, 0x584, 0x588, 0x58C, 0x590, 0x598, 0x59C,
        0x5A0, 0x5A4, 0x5A8, 0x5AC, 0x5B0, 0x5B4, 0x5B8, 0x5BC, 0x5C4, 0x610, 0x614, 0x618, 0x61C,
        0x620, 0x624, 0x628, 0x62C, 0x634, 0x638, 0x644, 0x64C, 0x654, 0x658, 0x65C, 0x660, 0x664,
        0x674, 0x678, 0x758, 0x75C, 0x760, 0x764, 0x768, 0x76C, 0x778, 0x77C, 0x784, 0x794, 0x79C,
        0x7A4, 0x7AC, 0x7B4, 0x7B8, 0x7BC, 0x7C0, 0x7C4, 0x7C8, 0x808, 0x80C, 0x810, 0x814, 0x818,
        0x81C, 0x820, 0x824, 0x830, 0x834, 0x838, 0x83C, 0x844, 0x848, 0x84C, 0x850, 0x854, 0x858,
        0x85C, 0x860, 0x864, 0x868, 0x86C, 0x870, 0x908, 0xA48, 0xA54, 0xC10, 0xC14, 0xC1C, 0xC20,
        0xC2C, 0xF08, 0xF0C, 0xF10, 0xF18, 0x1008, 0x1020, 0x1024, 0x102C, 0x1040, 0x1044, 0x1060,
        0x1064, 0x107C, 0x1080, 0x1108, 0x110C, 0x1114, 0x1208, 0x1214, 0x1220, 0x1224, 0x1228,
        0x122C, 0x1240, 0x1244, 0x1248, 0x124C, 0x1250, 0x1254, 0x1258, 0x125C, 0x1260, 0x1264,
        0x1268, 0x126C, 0x127C, 0x130C, 0x1310, 0x1318, 0x131C, 0x1320, 0x1324, 0x1328, 0x1330,
        0x1334, 0x1338, 0x133C, 0x1340, 0x1344, 0x1348, 0x134C, 0x1350, 0x1354, 0x1358, 0x135C,
        0x1360, 0x1364, 0x1368, 0x136C, 0x1370, 0x1374, 0x1378, 0x137C, 0x1380, 0x1384, 0x1388,
        0x138C, 0x1390, 0x1394, 0x1398, 0x139C, 0x13A0, 0x13A4, 0x13A8, 0x13AC, 0x13B0, 0x13B4,
        0x13B8, 0x13BC, 0x13C0, 0x13C4, 0x13C8, 0x13CC, 0x13D0, 0x13D4, 0x13D8, 0x13DC, 0x13E0,
        0x13E4, 0x13E8, 0x13EC, 0x13F0, 0x13F8, 0x13FC, 0x1408, 0x140C, 0x1410, 0x1D18, 0x1D24,
        0x1D30, 0x1D40, 0x1D44, 0x1D54, 0x1D5C, 0x1D6C, 0x1D84, 0x1D88, 0x1D8C, 0x1D90, 0x1D94,
        0x1DA4, 0x1DA8, 0x1DAC, 0x1DB0, 0x1DB4, 0x1DB8, 0x20A8, 0x23E8,
};

int w2182_seq_snapshot(const struct w2182_io *io, uint32_t *id, uint32_t values[W2182_DUMP_REGS]) {
	/*
	 * The stock's MMICIF set-up is kept as it is (fact 59): FW89's mmicif_setup() over it plus
	 * 0x44 |= 0x18 made the first read a data abort on the owner's S75. Without the stock's 0x18
	 * the chip isn't set up for register reads yet, and nothing is read.
	 */
	if ((io->mmicif_read(W2182_MMICIF_44) & 0x18u) != 0x18u)
		return -EAGAIN;
	host_bus_on(io, true);
	if (bus_read(io, W2182_BUS_STATUS_FW, 0, id) < 0) {
		io->bus_write16(W2182_BUS_STATUS_FW, 0);
		io->bus_write32(W2182_BUS_DATA, W2182_BUS_REG_CMD);
		*id = io->bus_read32(W2182_BUS_DATA);
	}
	if (*id != HAL_W2182_CHIP_ID)
		return -ENODEV;
	for (size_t i = 0; i < W2182_DUMP_REGS; i++)
		values[i] = read_unpolled(io, w2182_dump_regs[i]);
	return 0;
}

static uint8_t index_read(const struct w2182_io *io, unsigned int index) {
	io->bus_write16(W2182_BUS_STATUS_ATI, (uint16_t)((index & 0xFu) | ((index & 0x10u) << 3)));
	return io->bus_read8(W2182_BUS_DATA);
}

static void index_write(const struct w2182_io *io, unsigned int index, uint8_t value) {
	io->bus_write16(W2182_BUS_STATUS_ATI, (uint16_t)((index & 0xFu) | ((index & 0x10u) << 3)));
	io->bus_write8(W2182_BUS_DATA, value);
}

static int update(const struct w2182_io *io, uint32_t reg, uint32_t clear, uint32_t set) {
	uint32_t v;
	const int ret = w2182_seq_read(io, reg, &v);

	if (ret == 0)
		w2182_seq_write(io, reg, (v & ~clear) | set);
	return ret;
}

/* The registers the chip-side strap uses, saved and restored in this order (A035D284-A035D30C). */
static const uint16_t strap_regs[] = {0x408, 0x40C, 0x410, 0x470, 0x48C, 0x494};
#define STRAP_SETTLE_MS 20u
#define STRAP_BIT       (1u << 18)

int w2182_seq_panel_detect(const struct w2182_io *io, struct hal_w2182_panel *p) {
	uint32_t saved[sizeof(strap_regs) / sizeof(strap_regs[0])];
	int ret;

	index_write(io, 0xD, index_read(io, 0xD) & ~1u);
	(void)index_read(io, 6);
	(void)index_read(io, 5);
	(void)index_read(io, 4);
	if ((ret = update(io, 0x040, 0, 0x00400000u)) < 0 || (ret = update(io, 0x058, 0x2u, 0x4u)) < 0)
		return ret;
	index_write(io, 7, 0x0E);

	for (size_t i = 0; i < sizeof(strap_regs) / sizeof(strap_regs[0]); i++) {
		if ((ret = w2182_seq_read(io, strap_regs[i], &saved[i])) < 0)
			return ret;
	}
	w2182_seq_write(io, 0x408, 0);
	w2182_seq_write(io, 0x40C, 0);
	w2182_seq_write(io, 0x410, 0x00004000u);
	w2182_seq_write(io, 0x470, 0x00800000u);
	w2182_seq_write(io, 0x48C, 0x80400000u);
	io->sleep_ms(STRAP_SETTLE_MS);
	ret = w2182_seq_read(io, 0x490, &p->raw_a);
	if (ret == 0) {
		w2182_seq_write(io, 0x48C, 0x80500000u);
		io->sleep_ms(STRAP_SETTLE_MS);
		ret = w2182_seq_read(io, 0x490, &p->raw_b);
	}
	for (size_t i = 0; i < sizeof(strap_regs) / sizeof(strap_regs[0]); i++)
		w2182_seq_write(io, strap_regs[i], saved[i]);
	if (ret < 0)
		return ret;

	p->a = (p->raw_a & STRAP_BIT) != 0;
	p->b = (p->raw_b & STRAP_BIT) != 0;
	static const int types[4] = {HAL_W2182_PANEL_PCF8882, HAL_W2182_PANEL_UNKNOWN,
	        HAL_W2182_PANEL_LR38826A, HAL_W2182_PANEL_SSD1286};
	p->type = types[p->a | p->b << 1];
	return 0;
}

/* The pin's bit in 0x48C and 0x494 (A038BA44-A038BC0C). */
#define PANEL_RESET_BIT (1u << 22)

void w2182_seq_panel_reset_release(const struct w2182_io *io) {
	(void)update(io, 0x48C, 0, PANEL_RESET_BIT);
	(void)update(io, 0x494, 0, PANEL_RESET_BIT);
	(void)update(io, 0x470, PANEL_RESET_BIT, 0);
}

/*
 * The stock's writes between the strap and its panel session, in its order, as stages the probe
 * payload can try one by one (doc/hw/w2182.md facts 44-46).
 */
enum { OP_WRITE, OP_UPDATE, OP_INDEX };

struct stage_op {
	uint8_t kind;
	uint16_t reg;
	uint32_t clear;
	uint32_t set;
};

#define WR(reg, v)       {OP_WRITE, reg, 0, v}
#define UPD(reg, c, s)   {OP_UPDATE, reg, c, s}
#define IDX(index, v)    {OP_INDEX, index, 0, v}

/* The display port's registers (A0354438-A0354498). */
static const struct stage_op stage_port[] = {
        WR(0x400, 0x00000003),
        WR(0x404, 0x00808080),
        WR(0x408, 0x00F000FF),
        WR(0x40C, 0x0003FF00),
        WR(0x410, 0x00A160F1),
        WR(0x414, 0x000B40F1),
        WR(0x418, 0x00000000),
};

/* The first session after the strap up to the clock registers (A0389A64-A0389C44, A03AE3AC-
 * A03AE4D0), then 0x58 bit 9 of the second (A0355F04). */
static const struct stage_op stage_setup[] = {
        WR(0x144, 0),
        WR(0x058, 0),
        WR(0x1A4, 0x00007800),
        UPD(0x23E8, 0x00000302, 0x00000400),
        WR(0x158, 0x00000244),
        WR(0x20A8, 0x1FFF1FFF),
        WR(0x5C4, 0x000C0000),
        WR(0x107C, 1),
        WR(0x127C, 1),
        UPD(0x03C, 0x00000080, 0),
        UPD(0x1C4, 0x00000003, 0),
        UPD(0x1DA4, 0x0703F000, 0x00800000),
        UPD(0x1DA8, 0x0703F000, 0),
        UPD(0x19C, 0x100F100F, 0x100D1003),
        UPD(0x19C, 0x20F020F0, 0x20D02030),
        UPD(0x19C, 0x4F004F00, 0x4D004300),
        UPD(0x058, 0, 0x00000200),
};

/* Init bypass's 0x7C0 (A03A9EE0), then the second session's bits (A0355F04). */
static const struct stage_op stage_7c0[] = {
        UPD(0x7C0, 0x0003007E, 0x00000019),
        UPD(0x7C0, 0, 0x00000060),
};

/* Fact 20's writes, each on its own (A03A9B30, A03A9B74, A03A9BA0, A00A38D8). */
static const struct stage_op stage_clk28[] = {UPD(0x028, 0x00000300, 0x32000083)};
static const struct stage_op stage_clk18[] = {UPD(0x018, 0x00000B00, 0x0C000000)};
static const struct stage_op stage_clk24[] = {UPD(0x024, 0, 0x08000000)};
static const struct stage_op stage_idx5[] = {IDX(5, 0x11)};

/* The glue's mode 0xC002 (A035D03C-A035D0A8, called at A038E4A0 in the set-up); its other write,
   0x28 |= 0x30000000, is already in stage_clk28's value. */
static const struct stage_op stage_c002[] = {UPD(0x810, 0, 0x00004000)};

/* The glue's clock switch with its flag set (A035DA18-A035DA60): bit 16 and bit 0. */
static const struct stage_op stage_830[] = {UPD(0x830, 0, 0x00010001)};

/* The Siemens driver's property 4 at its context open (v47 A035D1C8-A035D320; doc/hw/w2182.md
 * fact 66): the chip's I2S routing, in the stock's order. */
static const struct stage_op stage_route[] = {
        WR(0x1D88, 0x00000010),
        WR(0x1D8C, 0x00000001),
        WR(0x1D90, 0x00000021),
        WR(0x1D84, 0x800000F3),
        UPD(0x1DB0, 0x00444000, 0),
        UPD(0x1DB4, 0x00444000, 0),
        UPD(0x1DA4, 0x07000000, 0),
        UPD(0x1DA8, 0x07000000, 0),
};

#define STAGE(t) {t, sizeof(t) / sizeof(t[0])}
static const struct {
	const struct stage_op *ops;
	size_t n;
} stages[] = {
        [HAL_W2182_STAGE_PORT] = STAGE(stage_port),
        [HAL_W2182_STAGE_SETUP] = STAGE(stage_setup),
        [HAL_W2182_STAGE_7C0] = STAGE(stage_7c0),
        [HAL_W2182_STAGE_CLK28] = STAGE(stage_clk28),
        [HAL_W2182_STAGE_CLK18] = STAGE(stage_clk18),
        [HAL_W2182_STAGE_CLK24] = STAGE(stage_clk24),
        [HAL_W2182_STAGE_IDX5] = STAGE(stage_idx5),
        [HAL_W2182_STAGE_C002] = STAGE(stage_c002),
        [HAL_W2182_STAGE_830] = STAGE(stage_830),
        [HAL_W2182_STAGE_ROUTE] = STAGE(stage_route),
};

int w2182_seq_stage(const struct w2182_io *io, unsigned int stage) {
	if (stage >= sizeof(stages) / sizeof(stages[0]) || !stages[stage].ops)
		return -EINVAL;
	for (size_t i = 0; i < stages[stage].n; i++) {
		const struct stage_op *op = &stages[stage].ops[i];
		int ret = 0;

		if (op->kind == OP_WRITE)
			w2182_seq_write(io, op->reg, op->set);
		else if (op->kind == OP_INDEX)
			index_write(io, op->reg, (uint8_t)op->set);
		else
			ret = update(io, op->reg, op->clear, op->set);
		if (ret < 0)
			return ret;
	}
	return 0;
}

/* DIF pin table A043530C: the DIF's own functions, as the stock sets them around a panel session.
 */
static const struct {
	uint8_t pin;
	uint16_t config;
} dif_pins[] = {
        {25, 0x0211},
        {26, 0x0211},
        {96, 0x0210},
        {97, 0x0211},
        {98, 0x0211}, /* CD CS1 CS2 WR RD */
        {24, 0x2211},
        {30, 0x4011},
        {23, 0x4011},
        {91, 0x4011},
        {92, 0x4011}, /* DIF_D0-D4 */
        {93, 0x4011},
        {94, 0x4011},
        {95, 0x4011}, /* DIF_D5-D7 */
};

void w2182_seq_bypass(const struct w2182_io *io, bool on) {
	if (!on) {
		host_bus_on(io, true);
		return;
	}
	host_bus_off(io);
	io->clk32(false);
	for (size_t i = 0; i < sizeof(dif_pins) / sizeof(dif_pins[0]); i++)
		io->pin_config(dif_pins[i].pin, dif_pins[i].config);
}

bool w2182_write_allowed(uint32_t reg, uint32_t value) {
	if (reg == HAL_W2182_REG_GPIO_0_15 && value == 0x02080008u)
		return true; /* S75v47 steady LED, doc/hw/torch-control.md. */
	for (size_t i = 0; i < sizeof(w2182_gpio_setup) / sizeof(w2182_gpio_setup[0]); i++) {
		if (w2182_gpio_setup[i].reg == reg && w2182_gpio_setup[i].value == value)
			return true;
	}
	return false;
}
