/* SPDX-License-Identifier: MIT */
/*
 * The TPU's registers (doc/hw/gsm-l1.md): the counter set-up and interrupt acknowledge are the
 * stock firmware's (facts 1-3, 9, 10); the event and telegram word layouts are facts 4 and 7, as
 * the bsp's unit/dsp/hle/gsm-l1 writes them.
 */
#include <errno.h>
#include <stddef.h>
#include <stdint.h>

#include <hal/rf.h>
#include <hal/tpu.h>
#include <pmb887x.h>

#include "bank.h"

#define RAM_WORDS      1024u
#define RF_RAM         64u /* first RF control RAM word */
#define SLOT_WORDS     4u
#define RAMP_RAM       224u /* after the 40 telegram slots */
#define RAMP_RUN       18u  /* a zero, 16 values, a zero */
#define EVENT_WORDS    3u
#define SRC0_ACK (MOD_SRC_CLRR)

#define TX_REST_TICKS 1083u /* 0.5 ms for the battery to recover after a burst */

/* The transmit burst of the window published last and of the running one: from << 16 | to, in ticks of
   its frame; 0 none. A window runs from the frame after its publishing, and again until the next. */
static volatile uint32_t tx_next, tx_now;

static hal_irq_handler_t burst_handler;
static bool clocked;
static struct tpu_bank banks[HAL_TPU_BANKS];
static uint32_t telegrams[HAL_TPU_BANKS][HAL_TPU_RF_SLOTS];

static volatile uint32_t late_frame, late_mid, late_commit;
static volatile uint32_t first_late_mid;
/* CORRECTION applies to just this frame. Its readback can outlive it (gsm-l1.md fact 8). */
static volatile uint32_t corrected_ticks;

void hal_tpu_first_late_mid(uint16_t *tick, uint16_t *scheduled) {
	uint32_t sample = first_late_mid;
	*tick = (uint16_t)sample;
	*scheduled = (uint16_t)(sample >> 16);
}

void hal_tpu_late_counts(uint32_t *frame, uint32_t *mid, uint32_t *commit) {
	*frame = late_frame;
	*mid = late_mid;
	*commit = late_commit;
}

void hal_tpu_init(uint32_t ticks) {
	late_frame = late_mid = late_commit = first_late_mid = 0;
	corrected_ticks = 0;
	tx_next = tx_now = 0;
	TPU_CLC = 1u << MOD_CLC_RMC_SHIFT;
	TPU_RFCON1 = TPU_RFCON1_STBSEL_ACTIVE_HIGH;
	TPU_RFCON2 = 0;
	for (unsigned int i = 0; i < RAM_WORDS; i++)
		TPU_RAM(i) = 0;
	for (unsigned int bank = 0; bank < HAL_TPU_BANKS; bank++) {
		banks[bank].count = 0;
		for (unsigned int i = 0; i < HAL_TPU_RF_SLOTS; i++)
			telegrams[bank][i] = 0;
	}
	TPU_GSMCLK1 = 1u << TPU_GSMCLK1_K_SHIFT;
	TPU_GSMCLK2 = 4u << TPU_GSMCLK2_L_SHIFT;
	TPU_GSMCLK3 = TPU_GSMCLK3_INIT;
	TPU_OVERFLOW = ticks - 1u;
	TPU_OFFSET = 0;
	TPU_INT(0) = 0;
	TPU_SRC(1) = MOD_SRC_CLRR;
	TPU_SRC(0) = MOD_SRC_CLRR | MOD_SRC_SRE;
	TPU_GP_SRC(0) = MOD_SRC_CLRR | (burst_handler ? MOD_SRC_SRE : 0);
	clocked = true;
}

void hal_tpu_strobe(bool high) {
	if (clocked)
		TPU_RFCON1 = high ? TPU_RFCON1_STBSEL_ACTIVE_HIGH : TPU_RFCON1_STBSEL_ACTIVE_LOW;
}

void hal_tpu_start(void) {
	TPU_PARAM = TPU_PARAM_TINI | TPU_PARAM_FDIS;
}

void hal_tpu_stop(void) {
	TPU_PARAM = 0;
	tx_next = tx_now = 0;
	TPU_SRC(0) = MOD_SRC_CLRR;
}

bool hal_tpu_crash_stop(void) {
	if ((TPU_CLC & MOD_CLC_DISS) || !(TPU_PARAM & TPU_PARAM_TINI))
		return false;
	/* TGER is taken over at the frame's end (gsm-l1.md fact 6), so a burst on the air still ends as
	   its window says. The events stay as they are: which bank runs isn't known here. */
	TPU_TGER = HAL_TPU_GROUP(31);
	TPU_PARAM = TPU_PARAM_TINI;
	TPU_FADE = 0;
	return true;
}

static uint32_t tx_span(const struct hal_tpu_event *events, size_t n, uint32_t groups) {
	uint32_t from = UINT32_MAX, to = 0;
	int32_t offset = 0;

	for (size_t i = 0; i < n; i++) {
		if (events[i].op == HAL_TPU_ADVANCE) {
			offset += (int16_t)events[i].tick;
			continue;
		}
		if (!(groups & HAL_TPU_GROUP(events[i].group)))
			continue;
		uint32_t tick = (uint32_t)((int32_t)events[i].tick + offset) & 0x7FFFu;
		uint32_t decoder = (events[i].triggers >> 6) & 0x1Fu;
		if (decoder == HAL_TPU_TXON && tick < from)
			from = tick;
		if (decoder == HAL_TPU_TXOFF && tick > to)
			to = tick;
	}
	if (from == UINT32_MAX)
		return 0;
	return from << 16 | (to > from ? to : 0x7FFFu);
}

bool hal_tpu_transmitting(void) {
	uint32_t span = tx_now;

	if (!span)
		return false;
	uint32_t tick = TPU_COUNTER & TPU_COUNTER_VALUE;
	return tick >= span >> 16 && tick <= (span & 0xFFFFu) + TX_REST_TICKS;
}

void hal_tpu_publish(unsigned int bank, const struct hal_tpu_event *events, size_t n,
        uint32_t groups) {
	unsigned int first = bank ? HAL_TPU_BANK1_FIRST : 0;

	if (bank >= HAL_TPU_BANKS || n > HAL_TPU_MAX_EVENTS)
		return;
	for (size_t i = 0; i < n; i++) {
		if (!tpu_event_changed(&banks[bank], i, &events[i]))
			continue;
		uint32_t trig = events[i].triggers;
		unsigned int slot = trig & 0x3Fu;
		/* Triggers 8..27 of bank 1 are slots 20..39 (fact 7). */
		if (bank && slot >= 8u && slot < 8u + HAL_TPU_RF_SLOTS)
			trig += HAL_TPU_RF_SLOTS;
		unsigned int w = 512u + first + i * EVENT_WORDS;

		TPU_RAM(w) = events[i].op | (uint32_t)events[i].group << 9 | ((trig >> 16) & 0x1FFu);
		TPU_RAM(w + 1) = events[i].tick | (uint32_t)((trig >> 25) & 1u) << 15;
		TPU_RAM(w + 2) = trig & 0xFFFFu;
	}
	banks[bank].count = n;
	if (hal_tpu_commit_late(TPU_COUNTER, TPU_OVERFLOW, corrected_ticks))
		late_commit++;
	TPU_EAPT = first + n * EVENT_WORDS;
	TPU_EAPB = first;
	TPU_TGER = groups;
	tx_next = tx_span(events, n, groups);
}

void hal_tpu_slot(unsigned int bank, unsigned int slot, uint32_t telegram, unsigned int bytes) {
	unsigned int w = RF_RAM + (bank * HAL_TPU_RF_SLOTS + slot) * SLOT_WORDS;

	if (bank >= HAL_TPU_BANKS || slot >= HAL_TPU_RF_SLOTS || bytes < 1 || bytes > 3)
		return;
	/* Valid keys are nonzero, including a telegram of all zero bytes. */
	uint32_t key = bytes << 24 | (telegram & 0xFFFFFFu);

	if (telegrams[bank][slot] == key)
		return;
	telegrams[bank][slot] = key;
	/* Control: bits 5:4 = bytes - 1, strobe 0, bit 9 MSB first (fact 7). */
	TPU_RAM(w) = 0x0300u | (bytes - 1u) << 4;
	for (unsigned int i = 0; i < 3; i++)
		TPU_RAM(w + 1 + i) = i < bytes ? (telegram >> (8 * (bytes - 1 - i))) & 0xFFu : 0;
}

void hal_tpu_slot_disable(unsigned int bank, unsigned int slot) {
	/* What the stock sends at the end of every receive window, harmless on its own. */
	hal_tpu_slot(bank, slot, hal_rf_end(), hal_rf_end_bytes());
}

void hal_tpu_ramp(const uint16_t up[HAL_TPU_RAMP_STEPS], const uint16_t down[HAL_TPU_RAMP_STEPS]) {
	TPU_RAM(RAMP_RAM) = 0;
	TPU_RAM(RAMP_RAM + RAMP_RUN) = 0;
	for (unsigned int i = 0; i < HAL_TPU_RAMP_STEPS; i++) {
		TPU_RAM(RAMP_RAM + 1 + i) = up[i];
		TPU_RAM(RAMP_RAM + RAMP_RUN + 1 + i) = down[i];
	}
	TPU_RAM(RAMP_RAM + 1 + HAL_TPU_RAMP_STEPS) = 0;
	TPU_RAM(RAMP_RAM + RAMP_RUN + 1 + HAL_TPU_RAMP_STEPS) = 0;
}

void hal_tpu_frame_ticks(uint32_t ticks) {
	if (ticks >= 1u && ticks <= 0x7FFFu) {
		TPU_CORRECTION = ticks - 1u;
		corrected_ticks = ticks;
	}
}

uint16_t hal_tpu_counter(void) {
	return (uint16_t)TPU_COUNTER;
}

static hal_irq_handler_t frame_handler;
static void *frame_arg;

static void on_frame(int irq, void *arg) {
	(void)irq;
	(void)arg;
	TPU_SRC(0) = TPU_SRC(0) | SRC0_ACK;
	corrected_ticks = 0;
	tx_now = tx_next;
	if (tx_now && hal_rf_tx_layout() == HAL_RF_TX_S68) {
		/* Only the next frame is affected (gsm-l1.md fact 6). Let this burst
		 * finish, including TXONPA low. A stalled mid-frame handler must
		 * not repeat the same burst. Each new uplink reopens its own groups. */
		TPU_TGER = HAL_TPU_GROUP(31) | HAL_TPU_GROUP(0);
		tx_next = 0;
	}
	if (frame_handler)
		frame_handler(irq, frame_arg);
	if (hal_tpu_frame_late(TPU_COUNTER))
		late_frame++;
}

int hal_tpu_irq_attach(hal_irq_handler_t handler, void *arg, unsigned int priority) {
	if (handler == NULL)
		return -EINVAL;
	frame_handler = handler;
	frame_arg = arg;
	int ret = hal_irq_attach(VIC_TPU_INT0_IRQ, on_frame, NULL);

	if (ret < 0)
		return ret;
	return hal_irq_set_prio(VIC_TPU_INT0_IRQ, priority);
}

void hal_tpu_irq_enable(bool enable) {
	if (enable)
		hal_irq_enable(VIC_TPU_INT0_IRQ);
	else
		hal_irq_disable(VIC_TPU_INT0_IRQ);
}

static hal_irq_handler_t mid_handler;
static void *mid_arg;

static void on_mid(int irq, void *arg) {
	(void)irq;
	(void)arg;
	TPU_SRC(1) = TPU_SRC(1) | SRC0_ACK;
	uint32_t tick = TPU_COUNTER;
	uint32_t scheduled = TPU_INT(1);
	if (hal_tpu_mid_late(tick, scheduled)) {
		if (!late_mid)
			first_late_mid = (scheduled << 16) | (uint16_t)tick;
		late_mid++;
	}
	if (mid_handler)
		mid_handler(irq, mid_arg);
}

int hal_tpu_mid_irq_attach(hal_irq_handler_t handler, void *arg, unsigned int priority) {
	if (handler == NULL)
		return -EINVAL;
	mid_handler = handler;
	mid_arg = arg;
	TPU_SRC(1) = MOD_SRC_CLRR | MOD_SRC_SRE;
	int ret = hal_irq_attach(VIC_TPU_INT1_IRQ, on_mid, NULL);

	if (ret < 0)
		return ret;
	return hal_irq_set_prio(VIC_TPU_INT1_IRQ, priority);
}

static void on_burst(int irq, void *arg) {
	TPU_GP_SRC(0) = MOD_SRC_CLRR | MOD_SRC_SRE;
	burst_handler(irq, arg);
}

int hal_tpu_burst_irq_attach(hal_irq_handler_t handler) {
	if (handler == NULL)
		return -EINVAL;
	burst_handler = handler;
	int ret = hal_irq_attach(VIC_TPU_INT_GP0_IRQ, on_burst, NULL);

	if (ret < 0)
		return ret;
	if (clocked)
		TPU_GP_SRC(0) = MOD_SRC_CLRR | MOD_SRC_SRE;
	hal_irq_enable(VIC_TPU_INT_GP0_IRQ);
	return 0;
}

void hal_tpu_mid_irq_tick(uint32_t tick) {
	TPU_INT(1) = tick;
}

void hal_tpu_mid_irq_enable(bool enable) {
	if (enable)
		hal_irq_enable(VIC_TPU_INT1_IRQ);
	else
		hal_irq_disable(VIC_TPU_INT1_IRQ);
}
