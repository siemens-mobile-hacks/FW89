/* SPDX-License-Identifier: MIT */
/*
 * MMCI (PL180) driver: card power and pins, the bus clock, polled commands, DMA data transfers
 * whose end comes by the MCI_INTR0 interrupt, and the card-detect edge interrupt on CAPCOM0 CC1
 * (doc/hw/mmci.md). The register values follow the stock firmware; where FW89 differs (DMA
 * channel 0, multiple blocks, waiting for DATAEND before clearing DATACTRL) the fact list says so.
 */
#include <errno.h>
#include <stddef.h>
#include <stdint.h>

#include <board.h>
#include <hal/dma.h>
#include <hal/gpio.h>
#include <hal/mmci.h>
#include <hal/os.h>
#include <pmb887x.h>

#define DMA_CH     0u
#define MCI_IRQ    VIC_MCI_INTR0_IRQ
#define CD_IRQ     VIC_CAPCOM0_CC1_IRQ
#define CC1_SRC    CAPCOM_CC1_SRC(CAPCOM0_BASE)
#define FIFO_ADDR  ((uint32_t)(uintptr_t)&MCI_FIFO(0))
#define BLOCK_LOG2 9u

#define MMCI_CLC_RUN    (4u << MOD_CLC_RMC_SHIFT) /* RMC 4: 24 MHz, 12 MHz if phase 4 is halved */
#define DIV_POWER_UP    0x77u                     /* 100 kHz */
#define POWER_UP_MS     10u
#define CLOCKS_MS       5u
#define CMD_WAIT_US     100000u
#define DATA_WAIT_MS    6000u
#define DMA_WAIT_US     100000u
#define DATA_TIMEOUT_MS 5000u /* the stock's (fact 7) */
#define OSC_PHASE4      (CGU_OSC_PHASE4_POWER_UP | CGU_OSC_PHASE4_BYPASS_N)

#define PIN_PARK (HAL_GPIO_MANUAL | HAL_GPIO_OUTPUT)
#define PIN_MMCI (HAL_GPIO_IN_ALT(0) | HAL_GPIO_OUT_ALT(0))
#define PIN_CD   HAL_GPIO_IN_ALT(3)

#define CMD_DONE \
	(MCI_STATUS_CMDCRCFAIL | MCI_STATUS_CMDTIMEOUT | MCI_STATUS_CMDRESPEND | MCI_STATUS_CMDSENT)
#define CMD_CLEAR                                                                  \
	(MCI_CLEAR_CMDCRCFAILCLR | MCI_CLEAR_CMDTIMEOUTCLR | MCI_CLEAR_CMDRESPENDCLR | \
	        MCI_CLEAR_CMDSENTCLR)
#define DATA_ERRORS                                                            \
	(MCI_STATUS_DATACRCFAIL | MCI_STATUS_DATATIMEOUT | MCI_STATUS_TXUNDERRUN | \
	        MCI_STATUS_RXOVERRUN | MCI_STATUS_STARTBITERR)
#define DATA_CLEAR                                                                     \
	(MCI_CLEAR_DATACRCFAILCLR | MCI_CLEAR_DATATIMEOUTCLR | MCI_CLEAR_TXUNDERRUNCLR |   \
	        MCI_CLEAR_RXOVERRUNCLR | MCI_CLEAR_DATAENDCLR | MCI_CLEAR_STARTBITERRCLR | \
	        MCI_CLEAR_DATABLOCKENDCLR)

static bool initialized;
static bool powered;
static uint32_t clock_hz;
static uint32_t mclk_hz = HAL_MMCI_MCLK_HZ;
static hal_sem_t data_sem;
static volatile uint32_t data_status;
static hal_mmci_cd_handler_t cd_handler;
static void *cd_arg;
static struct hal_mmci_stats stats;

static void write_gap(void) {
	/* PL180: DATACTRL and COMMAND take no write for 3 MCLK + 2 PCLK after one. */
	hal_udelay(1);
}

static void mmci_clock(bool on) {
	hal_irqstate_t s = hal_irq_save();

	if (on) {
		if ((CGU_OSC & OSC_PHASE4) != OSC_PHASE4) {
			CGU_OSC |= OSC_PHASE4;
			/* Let phase 4 settle before routing it to MMCI (doc/hw/mmci.md fact 29). */
			hal_udelay(1);
		}
		CGU_CON3 = (CGU_CON3 & ~(CGU_CON3_MMCI_CLKSEL | CGU_CON3_MMCI_CLKDIV)) |
		           CGU_CON3_MMCI_CLKSEL_PHASE4 | CGU_CON3_MMCI_CLKDIV_DIV1;
	} else {
		CGU_CON3 = (CGU_CON3 & ~CGU_CON3_MMCI_CLKSEL) | CGU_CON3_MMCI_CLKSEL_DISABLE;
		if (!(CGU_CON3 & CGU_CON3_CLKOUT2_EN) &&
		        (CGU_CON2 & CGU_CON2_CLK48M_CLKSEL) != CGU_CON2_CLK48M_CLKSEL_PHASE4)
			CGU_OSC &= ~OSC_PHASE4;
	}
	hal_irq_restore(s);
}

static void mci_irq(int irq, void *arg) {
	(void)irq;
	(void)arg;
	uint32_t status = MCI_STATUS;

	if (status & MCI_MASK0) {
		MCI_MASK0 = 0;
		data_status = status;
		hal_sem_post(&data_sem);
	}
}

static void cd_irq(int irq, void *arg) {
	(void)irq;
	(void)arg;
	CC1_SRC = MOD_SRC_SRE | MOD_SRC_CLRR;
	stats.cd_edges++;
	if (cd_handler)
		cd_handler(cd_arg);
}

int hal_mmci_init(void) {
	if (initialized)
		return 0;

	hal_gpio_config(GPIO_MMCI_CMD, PIN_PARK);
	hal_gpio_config(GPIO_MMCI_DAT0, PIN_PARK);
	hal_gpio_config(GPIO_MMCI_CLK, PIN_PARK);
	hal_gpio_config(FW89_GPIO_MMC_VCC_EN, PIN_PARK);
	hal_gpio_config(FW89_GPIO_MMC_CD, PIN_CD);

	hal_irqstate_t s = hal_irq_save();
	if (CAPCOM_CLC(CAPCOM0_BASE) & MOD_CLC_DISS)
		CAPCOM_CLC(CAPCOM0_BASE) = 1u << MOD_CLC_RMC_SHIFT;
	CAPCOM_CCM0(CAPCOM0_BASE) =
	        (CAPCOM_CCM0(CAPCOM0_BASE) & ~CAPCOM_CCM0_MOD1) | CAPCOM_CCM0_MOD1_BOTH_EDGES;
	CC1_SRC = MOD_SRC_CLRR;
	SCU_DMARS = (SCU_DMARS & ~BIT(MCI_DMA_TX_REQUEST)) | (MCI_DMA_TX_SELECT << MCI_DMA_TX_REQUEST);
	DMAC_CONFIG |= DMAC_CONFIG_ENABLE;
	DMAC_CH_CONFIG(DMA_CH) = 0;
	DMAC_TC_CLEAR = BIT(DMA_CH);
	DMAC_ERR_CLEAR = BIT(DMA_CH);
	hal_irq_restore(s);

	hal_sem_init(&data_sem, 0);
	int ret = hal_irq_attach(MCI_IRQ, mci_irq, NULL);
	if (ret < 0)
		return ret;
	hal_irq_set_prio(MCI_IRQ, HAL_IRQ_PRIO_DEFAULT);
	hal_irq_enable(MCI_IRQ);
	ret = hal_irq_attach(CD_IRQ, cd_irq, NULL);
	if (ret < 0)
		return ret;
	hal_irq_set_prio(CD_IRQ, HAL_IRQ_PRIO_DEFAULT);
	hal_irq_enable(CD_IRQ);
	initialized = true;
	return 0;
}

void hal_mmci_power_on(void) {
	mmci_clock(true);
	MMCI_CLC = MMCI_CLC_RUN;
	MCI_MASK0 = 0;
	MCI_MASK1 = 0;
	MCI_COMMAND = 0;
	MCI_DATACTRL = 0;
	MCI_POWER = MCI_POWER_CTRL_POWER_OFF;
	MCI_CLOCK = MCI_CLOCK_PWRSAVE | DIV_POWER_UP;

	hal_gpio_config(GPIO_MMCI_CMD, PIN_MMCI);
	hal_gpio_config(GPIO_MMCI_DAT0, PIN_MMCI);
	hal_gpio_config(GPIO_MMCI_CLK, PIN_MMCI);
	hal_gpio_config(FW89_GPIO_MMC_VCC_EN, PIN_PARK | HAL_GPIO_HIGH);
	MCI_POWER = MCI_POWER_CTRL_POWER_UP;
	hal_msleep(POWER_UP_MS);
	MCI_POWER = MCI_POWER_CTRL_POWER_ON;
	write_gap();
	/* The card needs at least 74 clocks before CMD0: no PWRSAVE until then. */
	MCI_CLOCK = MCI_CLOCK_ENABLE | DIV_POWER_UP;
	hal_msleep(CLOCKS_MS);
	MCI_CLOCK = MCI_CLOCK_ENABLE | MCI_CLOCK_PWRSAVE | DIV_POWER_UP;
	clock_hz = mclk_hz / (2u * (DIV_POWER_UP + 1u));
	powered = true;
}

void hal_mmci_power_off(bool keep_vcc) {
	MCI_MASK0 = 0;
	MCI_DATACTRL = 0;
	MCI_COMMAND = 0;
	DMAC_CH_CONFIG(DMA_CH) = 0;
	hal_gpio_config(GPIO_MMCI_CMD, PIN_PARK);
	hal_gpio_config(GPIO_MMCI_DAT0, PIN_PARK);
	if (!keep_vcc)
		hal_gpio_config(FW89_GPIO_MMC_VCC_EN, PIN_PARK);
	MCI_POWER = MCI_POWER_CTRL_POWER_OFF;
	MCI_CLOCK = MCI_CLOCK_PWRSAVE | DIV_POWER_UP;
	hal_msleep(3);
	hal_gpio_config(GPIO_MMCI_CLK, PIN_PARK);
	mmci_clock(false);
	clock_hz = 0;
	powered = false;
}

bool hal_mmci_powered(void) {
	return powered;
}

/* The stock's order (MMCI_Periph_Enable, doc/hw/mmci.md fact 1). */
void hal_mmci_run(bool on) {
	if (!powered)
		return;
	if (on) {
		mmci_clock(true);
		MCI_CLOCK |= MCI_CLOCK_ENABLE;
		write_gap();
	} else {
		MCI_CLOCK &= ~MCI_CLOCK_ENABLE;
		write_gap();
		mmci_clock(false);
	}
}

uint32_t hal_mmci_set_clock(uint32_t hz) {
	if (hz >= mclk_hz) {
		MCI_CLOCK = MCI_CLOCK_ENABLE | MCI_CLOCK_PWRSAVE | MCI_CLOCK_BYPASS;
		write_gap();
		clock_hz = mclk_hz;
		return clock_hz;
	}
	if (hz == 0)
		hz = 1;
	uint32_t div = (mclk_hz + 2u * hz - 1u) / (2u * hz);
	div = div == 0 ? 0 : div - 1u;
	if (div > 0xFFu)
		div = 0xFFu;
	MCI_CLOCK = MCI_CLOCK_ENABLE | MCI_CLOCK_PWRSAVE | div;
	write_gap();
	clock_hz = mclk_hz / (2u * (div + 1u));
	return clock_hz;
}

/* The CDC ACM example uses 104 MHz * 12 / (4 * 6 + 2) directly.
 * MMCI accepts RMC 4, not 2. Stop the card clock across the change.
 * CLKOUT2's divider is a power of two: /2 and /8 become /1 and /4. */
uint32_t hal_mmci_usb_clock(bool on, uint32_t hz) {
	static uint32_t saved_phase, saved_clock, saved_div;
	/* The S75's and C81's stocks keep phase 4 at 96 MHz and divide only CLK48M.
	 * Leave MMCI and the camera's CLKOUT2 running at their existing rates. */
	bool div2 = fw89_board()->usb_clk48m_div2;
	if (!div2 && powered) {
		MCI_CLOCK &= ~MCI_CLOCK_ENABLE;
		write_gap();
	}
	hal_irqstate_t irq = hal_irq_save();
	uint32_t clock = CGU_CON3;
	if (on) {
		saved_phase = CGU_CON0 & CGU_CON0_PHASE4_CONFIG;
		saved_clock = CGU_CON2 & CGU_CON2_CLK48M_CLKSEL;
		saved_div = clock & CGU_CON3_CLK48M_CLKDIV;
		CGU_OSC |= CGU_OSC_PHASE4_POWER_UP | CGU_OSC_PHASE4_BYPASS_N;
		if (!div2) {
			CGU_CON0 = (CGU_CON0 & ~CGU_CON0_PHASE4_CONFIG) |
			           (4u << CGU_CON0_PHASE4_K1_SHIFT) | (2u << CGU_CON0_PHASE4_K2_SHIFT);
			if (clock & CGU_CON3_CLKOUT2_EN)
				clock &= ~CGU_CON3_CLKOUT2_CLKDIV_DIV2;
			mclk_hz = HAL_MMCI_MCLK_HZ / 2;
		}
		CGU_CON2 = (CGU_CON2 & ~CGU_CON2_CLK48M_CLKSEL) | CGU_CON2_CLK48M_CLKSEL_PHASE4;
		CGU_CON3 = (clock & ~CGU_CON3_CLK48M_CLKDIV) |
		           (div2 ? CGU_CON3_CLK48M_CLKDIV_DIV2 : CGU_CON3_CLK48M_CLKDIV_DIV1);
	} else {
		CGU_CON2 = (CGU_CON2 & ~CGU_CON2_CLK48M_CLKSEL) | saved_clock;
		if (!div2 && (clock & CGU_CON3_CLKOUT2_EN))
			clock |= CGU_CON3_CLKOUT2_CLKDIV_DIV2;
		CGU_CON3 = (clock & ~CGU_CON3_CLK48M_CLKDIV) | saved_div;
		if (!div2)
			CGU_CON0 = (CGU_CON0 & ~CGU_CON0_PHASE4_CONFIG) | saved_phase;
		if (saved_clock != CGU_CON2_CLK48M_CLKSEL_PHASE4 && !(clock & CGU_CON3_CLKOUT2_EN) &&
		        (clock & CGU_CON3_MMCI_CLKSEL) == CGU_CON3_MMCI_CLKSEL_DISABLE)
			CGU_OSC &= ~(CGU_OSC_PHASE4_POWER_UP | CGU_OSC_PHASE4_BYPASS_N);
		mclk_hz = HAL_MMCI_MCLK_HZ;
	}
	hal_irq_restore(irq);
	if (div2 && powered && hz == clock_hz)
		return clock_hz;
	return powered && hz ? hal_mmci_set_clock(hz) : 0;
}

int hal_mmci_cmd(unsigned int index, uint32_t arg, enum hal_mmci_resp type, uint32_t resp[4]) {
	uint32_t flags = 0;

	if (index > 63)
		return -EINVAL;
	if (type == HAL_MMCI_RESP_SHORT || type == HAL_MMCI_RESP_SHORT_NOCRC)
		flags = MCI_COMMAND_RESPONSE;
	else if (type == HAL_MMCI_RESP_LONG)
		flags = MCI_COMMAND_RESPONSE | MCI_COMMAND_LONGRSP;

	MCI_CLEAR = CMD_CLEAR;
	MCI_ARGUMENT = arg;
	MCI_COMMAND = index | flags | MCI_COMMAND_ENABLE;

	/* The time comes before each look: a thread held off past the deadline looks once more. */
	uint64_t start = hal_time_us();
	uint32_t status;
	for (;;) {
		bool past = hal_time_us() - start > CMD_WAIT_US;

		status = MCI_STATUS;
		if ((status & CMD_DONE) != 0 || past)
			break;
	}
	MCI_COMMAND = 0;
	write_gap();

	if (resp) {
		resp[0] = MCI_RESPONSE0;
		if (type == HAL_MMCI_RESP_LONG) {
			resp[1] = MCI_RESPONSE1;
			resp[2] = MCI_RESPONSE2;
			resp[3] = MCI_RESPONSE3;
		}
	}
	if (status & (MCI_STATUS_CMDRESPEND | MCI_STATUS_CMDSENT))
		return 0;
	if (status & MCI_STATUS_CMDCRCFAIL) {
		if (type == HAL_MMCI_RESP_SHORT_NOCRC)
			return 0;
		stats.cmd_crc_errors++;
		return -EILSEQ;
	}
	stats.cmd_timeouts++;
	return (status & MCI_STATUS_CMDTIMEOUT) ? -ETIMEDOUT : -EIO;
}

static void data_stop(void) {
	MCI_MASK0 = 0;
	MCI_DATACTRL = 0;
	write_gap();
	DMAC_CH_CONFIG(DMA_CH) = 0;
	DMAC_TC_CLEAR = BIT(DMA_CH);
	DMAC_ERR_CLEAR = BIT(DMA_CH);
	MCI_CLEAR = DATA_CLEAR;
	while (hal_sem_timedwait(&data_sem, 0))
		;
}

static void data_setup(bool read, uint32_t mem, unsigned int blocks) {
	uint32_t words = blocks * HAL_MMCI_BLOCK / 4u;

	data_stop();
	DMAC_CH_LLI(DMA_CH) = 0;
	if (read) {
		DMAC_CH_SRC_ADDR(DMA_CH) = FIFO_ADDR;
		DMAC_CH_DST_ADDR(DMA_CH) = mem;
		DMAC_CH_CONTROL(DMA_CH) = words | DMAC_CH_CONTROL_SB_SIZE_SZ_8 |
		                          DMAC_CH_CONTROL_DB_SIZE_SZ_8 | DMAC_CH_CONTROL_S_WIDTH_DWORD |
		                          DMAC_CH_CONTROL_D_WIDTH_DWORD | MCI_DMA_RX_AHB |
		                          DMAC_CH_CONTROL_D_AHB1 | DMAC_CH_CONTROL_DI | DMAC_CH_CONTROL_I;
		DMAC_CH_CONFIG(DMA_CH) = (MCI_DMA_RX_REQUEST << DMAC_CH_CONFIG_SRC_PERIPH_SHIFT) |
		                         DMAC_CH_CONFIG_FLOW_CTRL_PER2MEM_PER | DMAC_CH_CONFIG_ENABLE;
	} else {
		DMAC_CH_SRC_ADDR(DMA_CH) = mem;
		DMAC_CH_DST_ADDR(DMA_CH) = FIFO_ADDR;
		DMAC_CH_CONTROL(DMA_CH) = words | DMAC_CH_CONTROL_SB_SIZE_SZ_8 |
		                          DMAC_CH_CONTROL_DB_SIZE_SZ_8 | DMAC_CH_CONTROL_S_WIDTH_DWORD |
		                          DMAC_CH_CONTROL_D_WIDTH_DWORD | DMAC_CH_CONTROL_S_AHB1 |
		                          MCI_DMA_TX_AHB | DMAC_CH_CONTROL_SI | DMAC_CH_CONTROL_I;
		DMAC_CH_CONFIG(DMA_CH) = (MCI_DMA_TX_REQUEST << DMAC_CH_CONFIG_DST_PERIPH_SHIFT) |
		                         DMAC_CH_CONFIG_FLOW_CTRL_MEM2PER_PER | DMAC_CH_CONFIG_ENABLE;
	}

	uint64_t timer = (uint64_t)clock_hz * DATA_TIMEOUT_MS / 1000u;
	MCI_DATATIMER = timer > 0xFFFFFFFFu ? 0xFFFFFFFFu : (uint32_t)timer;
	MCI_DATALENGTH = blocks * HAL_MMCI_BLOCK;
	data_status = 0;
	MCI_MASK0 = MCI_MASK0_DATAEND | DATA_ERRORS;
}

static int data_finish(void) {
	int ret = 0;

	if (!hal_sem_timedwait(&data_sem, DATA_WAIT_MS)) {
		stats.data_timeouts++;
		ret = -ETIMEDOUT;
	} else if (data_status & MCI_STATUS_DATATIMEOUT) {
		stats.data_timeouts++;
		ret = -ETIMEDOUT;
	} else if (data_status & DATA_ERRORS) {
		stats.data_errors++;
		ret = (data_status & MCI_STATUS_DATACRCFAIL) ? -EILSEQ : -EIO;
	} else {
		uint64_t start = hal_time_us();
		for (;;) {
			bool past = hal_time_us() - start > DMA_WAIT_US;

			if ((DMAC_RAW_TC_STATUS & BIT(DMA_CH)) != 0)
				break;
			if ((DMAC_RAW_ERR_STATUS & BIT(DMA_CH)) || past) {
				stats.data_errors++;
				ret = -EIO;
				break;
			}
		}
	}
	if (ret) {
		stats.failed_status = data_status;
		stats.failed_left = MCI_DATACNT;
	}
	data_stop();
	return ret;
}

static bool data_args_ok(const void *buf, unsigned int blocks) {
	return buf && ((uintptr_t)buf % HAL_DCACHE_LINE) == 0 && blocks >= 1 &&
	       blocks <= HAL_MMCI_MAX_BLOCKS && powered;
}

static int read_blocks(
        unsigned int index, uint32_t arg, void *buf, unsigned int blocks, uint32_t *r1) {
	hal_dcache_invalidate(buf, blocks * HAL_MMCI_BLOCK);
	data_setup(true, (uint32_t)(uintptr_t)buf, blocks);
	MCI_DATACTRL = MCI_DATACTRL_ENABLE | MCI_DATACTRL_DIRECTION_READ | MCI_DATACTRL_MODE_BLOCK |
	               MCI_DATACTRL_DMAENABLE | (BLOCK_LOG2 << MCI_DATACTRL_BLOCKSIZE_SHIFT);
	write_gap();

	uint32_t resp[4];
	int ret = hal_mmci_cmd(index, arg, HAL_MMCI_RESP_SHORT, resp);
	if (r1)
		*r1 = resp[0];
	if (ret < 0) {
		data_stop();
		return ret;
	}
	ret = data_finish();
	/* Lines the CPU may have fetched while the DMA ran are stale. */
	hal_dcache_invalidate(buf, blocks * HAL_MMCI_BLOCK);
	return ret;
}

int hal_mmci_read(unsigned int index, uint32_t arg, void *buf, unsigned int blocks, uint32_t *r1) {
	if (!data_args_ok(buf, blocks))
		return -EINVAL;
	if (!hal_dma_card_rx_take())
		return -EBUSY;
	int ret = read_blocks(index, arg, buf, blocks, r1);
	hal_dma_card_rx_give();
	return ret;
}

int hal_mmci_write(
        unsigned int index, uint32_t arg, const void *buf, unsigned int blocks, uint32_t *r1) {
	if (!data_args_ok(buf, blocks))
		return -EINVAL;
	hal_dcache_clean(buf, blocks * HAL_MMCI_BLOCK);
	data_setup(false, (uint32_t)(uintptr_t)buf, blocks);
	uint32_t ctrl = MCI_DATACTRL_DIRECTION_WRITE | MCI_DATACTRL_MODE_BLOCK |
	                MCI_DATACTRL_DMAENABLE | (BLOCK_LOG2 << MCI_DATACTRL_BLOCKSIZE_SHIFT);
	MCI_DATACTRL = ctrl;
	write_gap();

	uint32_t resp[4];
	int ret = hal_mmci_cmd(index, arg, HAL_MMCI_RESP_SHORT, resp);
	if (r1)
		*r1 = resp[0];
	if (ret < 0) {
		data_stop();
		return ret;
	}
	MCI_DATACTRL = ctrl | MCI_DATACTRL_ENABLE;
	return data_finish();
}

bool hal_mmci_cd_level(void) {
	return hal_gpio_read(FW89_GPIO_MMC_CD);
}

bool hal_mmci_cd_poll(void) {
	static bool last;
	bool was = last;

	last = hal_mmci_cd_level();
	return last != was;
}

int hal_mmci_cd_attach(hal_mmci_cd_handler_t handler, void *arg) {
	if (!initialized)
		return -EINVAL;
	hal_irqstate_t s = hal_irq_save();
	cd_handler = handler;
	cd_arg = arg;
	hal_irq_restore(s);
	return 0;
}

void hal_mmci_cd_enable(bool on) {
	if (on) {
		CC1_SRC = MOD_SRC_CLRR;
		CC1_SRC = MOD_SRC_SRE;
	} else {
		CC1_SRC = MOD_SRC_CLRR;
	}
}

void hal_mmci_get_stats(struct hal_mmci_stats *out) {
	hal_irqstate_t s = hal_irq_save();
	*out = stats;
	hal_irq_restore(s);
}
