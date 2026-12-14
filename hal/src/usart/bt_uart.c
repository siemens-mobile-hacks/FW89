/* SPDX-License-Identifier: MIT */
/* EL71 TI BRF6150, doc/hw/bluetooth.md. USART0 remains the console. */
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>

#include <board.h>
#include <hal/bluetooth.h>
#include <hal/boot.h>
#include <hal/os.h>
#include <hal/pmic.h>
#include <hal/stm.h>
#include <pmb887x.h>
#include <peripheral/pmic/D1094XX.h>

#if FW89_IMAGE_HAS_EL71
#define BT_BAUD       115200u
#define FIFO_SIZE     8u
#define RX_SIZE       1024u
#define RESET_LOW     0x02u
#define RESET_HIGH    (RESET_LOW | D1094XX_OUTPORT_CONTROL_LEVEL)
#define STALL_US      250000u

static const uint8_t pins[] = {FW89_GPIO_BT_RX, FW89_GPIO_BT_TX, FW89_GPIO_BT_RTS, FW89_GPIO_BT_CTS};
static uint32_t saved[sizeof(pins)];
static bool active;
static uint8_t rx[RX_SIZE];
static unsigned head, tail;
static int fault;

/* In the IRQ or with IRQs masked. Leave the FIFO occupied when the ring
 * fills. Hardware deasserts RTS at six bytes, allowing two in flight. */
static void drain(void) {
	if (USART_CON(USART1) & (USART_CON_OE | USART_CON_FE)) {
		fault = -EIO;
		USART_IMSC(USART1) = 0;
		return;
	}
	while (USART_FSTAT(USART1) & USART_FSTAT_RXFFL) {
		if (head - tail == RX_SIZE) {
			USART_IMSC(USART1) = 0;
			return;
		}
		rx[head++ % RX_SIZE] = (uint8_t)USART_RXB(USART1);
	}
}

static void receive_irq(int irq, void *arg) {
	(void)irq;
	(void)arg;
	USART_ICR(USART1) = USART_ICR_RX;
	drain();
}

static void setup(uint32_t rate) {
	uint32_t div = rate / BT_BAUD;
	uint32_t fdv = (uint32_t)(((uint64_t)BT_BAUD * div * 512 + rate / 2) / rate);

	USART_CLC(USART1) = 1u << MOD_CLC_RMC_SHIFT;
	USART_IMSC(USART1) = 0;
	USART_CON(USART1) = 0;
	USART_WHBABCON(USART1) = USART_WHBABCON_CLRABEN;
	USART_ABCON(USART1) = 0;
	USART_BG(USART1) = div - 1;
	USART_FDV(USART1) = fdv & 511u;
	USART_RXFCON(USART1) = USART_RXFCON_RXFEN | USART_RXFCON_RXFFLU |
	                       (1u << USART_RXFCON_RXFITL_SHIFT);
	USART_TXFCON(USART1) = USART_TXFCON_TXFEN | USART_TXFCON_TXFFLU;
	USART_FCCON(USART1) = USART_FCCON_CTSEN | USART_FCCON_RTSEN |
	                      (6u << USART_FCCON_RTS_TRIGGER_SHIFT);
	GPIO_PIN(FW89_GPIO_BT_RX) = GPIO_IS_ALT0 | GPIO_PS_ALT | GPIO_DIR_IN;
	GPIO_PIN(FW89_GPIO_BT_CTS) = GPIO_IS_ALT0 | GPIO_PS_ALT | GPIO_DIR_IN;
	GPIO_PIN(FW89_GPIO_BT_RTS) = GPIO_OS_ALT0 | GPIO_PS_ALT | GPIO_DIR_IN;
	/* The ordinary TXD pin is LIGHT_PWM3. BT_TX is IRDA_TX ALT2. */
	GPIO_PIN(FW89_GPIO_BT_TX) = GPIO_OS_ALT2 | GPIO_PS_ALT | GPIO_DIR_IN;
	USART_CON(USART1) = USART_CON_M_ASYNC_8BIT | USART_CON_STP_ONE | USART_CON_REN |
	                    USART_CON_FDE | USART_CON_FEN | USART_CON_OEN | USART_CON_CON_R;
	USART_WHBCON(USART1) = USART_WHBCON_SETREN | USART_WHBCON_CLROE | USART_WHBCON_CLRFE;
	USART_ICR(USART1) = 0xff;
}

void hal_bt_close(void) {
	if (!active)
		return;
	hal_irq_disable(VIC_USART1_RX_IRQ);
	USART_IMSC(USART1) = 0;
	if (hal_pmic_write(D1094XX_OUTPORT_CONTROL, RESET_LOW) < 0)
		hal_log(HAL_LOG_ERR, "bt: controller reset failed");
	USART_FCCON(USART1) = 0;
	USART_CON(USART1) = 0;
	USART_CLC(USART1) = 0;
	for (unsigned i = 0; i < sizeof(pins); i++)
		GPIO_PIN(pins[i]) = saved[i];
	active = false;
}

int hal_bt_open(void) {
	if (!fw89_board_is(FW89_PHONE_EL71))
		return -ENODEV;
	if (active)
		return -EBUSY;
	uint32_t rate = hal_clock_fpi1_hz() / 16;
	if (rate < BT_BAUD)
		return -ERANGE;
	int ret = hal_irq_attach(VIC_USART1_RX_IRQ, receive_irq, NULL);
	if (ret < 0)
		return ret;
	hal_irq_disable(VIC_USART1_RX_IRQ);
	ret = hal_pmic_write(D1094XX_OUTPORT_CONTROL, RESET_LOW);
	if (ret < 0)
		return ret;
	hal_msleep(10);
	for (unsigned i = 0; i < sizeof(pins); i++)
		saved[i] = GPIO_PIN(pins[i]);
	setup(rate);
	head = tail = 0;
	fault = 0;
	active = true;
	ret = hal_pmic_write(D1094XX_OUTPORT_CONTROL, RESET_HIGH);
	if (ret < 0) {
		hal_bt_close();
		return ret;
	}
	uint32_t start = hal_stm_us();
	hal_msleep(80);
	while (!(USART_FCSTAT(USART1) & USART_FCSTAT_CTS)) {
		if (hal_stm_us() - start >= STALL_US) {
			hal_bt_close();
			return -ETIMEDOUT;
		}
		hal_msleep(1);
	}
	USART_IMSC(USART1) = USART_IMSC_RX;
	hal_irq_enable(VIC_USART1_RX_IRQ);
	return 0;
}

int hal_bt_write(const uint8_t *data, size_t size) {
	if (!active)
		return -ENODEV;
	if (!data && size)
		return -EINVAL;
	for (size_t i = 0; i < size; i++) {
		uint32_t start = hal_stm_us();
		while (((USART_FSTAT(USART1) & USART_FSTAT_TXFFL) >> USART_FSTAT_TXFFL_SHIFT) >= FIFO_SIZE) {
			if (hal_stm_us() - start >= STALL_US)
				return -ETIMEDOUT;
			hal_udelay(20);
		}
		USART_TXB(USART1) = data[i];
	}
	return 0;
}

int hal_bt_read(uint8_t *data, size_t size) {
	if (!active)
		return -ENODEV;
	if (!data && size)
		return -EINVAL;
	hal_irqstate_t flags = hal_irq_save();
	drain();
	int count = 0;
	if (fault) {
		count = fault;
	} else {
		while ((size_t)count < size && tail != head)
			data[count++] = rx[tail++ % RX_SIZE];
		if (head - tail < RX_SIZE)
			USART_IMSC(USART1) = USART_IMSC_RX;
	}
	hal_irq_restore(flags);
	return count;
}

#else
int hal_bt_open(void) {
	return -ENODEV;
}

void hal_bt_close(void) {
}

int hal_bt_write(const uint8_t *data, size_t size) {
	(void)data;
	(void)size;
	return -ENODEV;
}

int hal_bt_read(uint8_t *data, size_t size) {
	(void)data;
	(void)size;
	return -ENODEV;
}
#endif
