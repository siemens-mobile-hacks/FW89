/* SPDX-License-Identifier: MIT */
/*
 * RTC access in the stock firmware's order (doc/hw/rtc.md has each step with its address). The
 * shell's registers need the RTC interface enabled (SCU_RTCIF) and, for CNT and CON, the
 * synchronous clock (CLK_SEL) with ACCPOS set. Each access runs with interrupts masked: it
 * takes about 70 us.
 */
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>

#include <hal/os.h>
#include <hal/rtc.h>
#include <pmb887x.h>

#define RTCIF_ENABLE 0xAAu
/* T14 counts 4096 Hz (32768 Hz through PRE) up from 0xF000: one CNT step per second. */
#define T14_ONE_SECOND 0xF000F000u
#define T14_RELOAD     0xF000u
/* ALARM markers: the time was reset and never set, or it was set. */
#define ALARM_NOT_SET 0xFFFFADADu
#define ALARM_SET     0xFFFFAD00u
#define ACCESS_US     62u

enum status {
	STATUS_OK,
	STATUS_OFF,
	STATUS_BAD,
	STATUS_NO_CLOCK
};

bool hal_rtc_start(void) {
	bool started = false;

	RTC_CLC = 1u << MOD_CLC_RMC_SHIFT;
	SCU_RTCIF = RTCIF_ENABLE;
	uint32_t ctrl = RTC_CTRL;
	if ((ctrl & RTC_CTRL_RTCBAD) != 0 || (ctrl & RTC_CTRL_PU32K) == 0 ||
	        (ctrl & RTC_CTRL_CLK32KEN) == 0) {
		RTC_CTRL = RTC_CTRL_PU32K;
		started = true;
	}
	SCU_RTCIF = 0;
	return started;
}

void hal_rtc_clock_enable(void) {
	SCU_RTCIF = RTCIF_ENABLE;
	uint32_t ctrl = RTC_CTRL | RTC_CTRL_CLK32KEN;
	RTC_CTRL = ctrl;
	RTC_CTRL = ctrl;
	SCU_RTCIF = 0;
}

/* Stock A057BD50. */
static enum status status(void) {
	SCU_RTCIF = RTCIF_ENABLE;
	uint32_t clc = RTC_CLC, ctrl = RTC_CTRL;
	SCU_RTCIF = 0;

	if ((clc & MOD_CLC_DISS) != 0)
		return STATUS_OFF;
	if ((ctrl & RTC_CTRL_RTCBAD) != 0)
		return STATUS_BAD;
	if ((ctrl & RTC_CTRL_PU32K) == 0 || (ctrl & RTC_CTRL_CLK32KEN) == 0)
		return STATUS_NO_CLOCK;
	return STATUS_OK;
}

/* Stock A057B980(2): synchronous access on. */
static int open_access(void) {
	SCU_RTCIF = RTCIF_ENABLE;
	uint32_t ctrl = RTC_CTRL | RTC_CTRL_CLK_SEL;
	RTC_CTRL = ctrl;
	RTC_CTRL = ctrl;
	if ((RTC_CTRL & RTC_CTRL_CLK_SEL) == 0)
		return -EIO;
	hal_udelay(ACCESS_US);
	return (RTC_CON & RTC_CON_ACCPOS) != 0 ? 0 : -EIO;
}

/* Stock A057B980(1). */
static void close_access(void) {
	uint32_t ctrl = RTC_CTRL & ~RTC_CTRL_CLK_SEL;
	RTC_CTRL = ctrl;
	RTC_CTRL = ctrl;
	SCU_RTCIF = 0;
}

/* Stock A057BC58: 0 valid and set, 1 valid but never set, 2 invalid. */
static int validate(void) {
	uint32_t con = RTC_CON, alarm = RTC_ALARM, t14 = RTC_T14;

	if ((con & RTC_CON_RUN) == 0)
		return 2;
	if ((t14 & RTC_T14_REL) != T14_RELOAD)
		return 2;
	return alarm == ALARM_NOT_SET ? 1 : 0;
}

/* Stock A057BAF4, inside an open access. */
static int reset_counter(uint32_t seconds) {
	RTC_CON &= ~RTC_CON_RUN;
	RTC_CON = RTC_CON_PRE;
	RTC_T14 = T14_ONE_SECOND;
	RTC_CNT = seconds;
	RTC_REL = 0;
	RTC_ALARM = ALARM_NOT_SET;
	RTC_ISNC = 0;
	RTC_ISNRC = 0;
	uint32_t ctrl = RTC_CTRL | RTC_CTRL_CLK_SEL | RTC_CTRL_CLR_RTCINT | RTC_CTRL_CLR_RTCBAD;
	RTC_CTRL = ctrl;
	RTC_CTRL = ctrl;
	if ((RTC_CTRL & RTC_CTRL_RTCBAD) != 0)
		return -EIO;
	RTC_CON |= RTC_CON_RUN;
	return 0;
}

/* Stock A057BD9C. */
int hal_rtc_read(uint32_t *seconds) {
	hal_irqstate_t irq = hal_irq_save();
	enum status st = status();
	int ret, valid = 0;

	if (st == STATUS_OFF) {
		hal_irq_restore(irq);
		return -EIO;
	}
	ret = open_access();
	if (ret == 0 && st != STATUS_OK)
		ret = reset_counter(HAL_RTC_DEFAULT_TIME);
	if (ret == 0) {
		valid = validate();
		if (valid > 1)
			ret = reset_counter(HAL_RTC_DEFAULT_TIME);
	}
	if (ret == 0) {
		RTC_CON &= ~RTC_CON_RUN;
		*seconds = RTC_CNT;
		RTC_CON |= RTC_CON_RUN;
	}
	close_access();
	hal_irq_restore(irq);
	if (ret < 0)
		return ret;
	if (st != STATUS_OK || valid > 1)
		return HAL_RTC_RESTARTED;
	return valid == 1 ? HAL_RTC_NOT_SET : HAL_RTC_OK;
}

bool hal_rtc_snapshot(uint64_t *us) {
	hal_irqstate_t irq = hal_irq_save();
	bool ok = false;

	if (status() == STATUS_OK) {
		if (open_access() == 0 && validate() <= 1) {
			uint32_t sec = RTC_CNT;
			uint32_t ticks = (RTC_T14 & RTC_T14_CNT) >> RTC_T14_CNT_SHIFT;

			if (sec == RTC_CNT && ticks >= T14_RELOAD) {
				*us = (uint64_t)sec * 1000000u + (ticks - T14_RELOAD) * 1000000u / 4096u;
				ok = true;
			}
		}
		close_access();
	}
	hal_irq_restore(irq);
	return ok;
}

/* Stock A057BC9C. */
int hal_rtc_write(uint32_t seconds) {
	hal_irqstate_t irq = hal_irq_save();
	int ret = open_access();

	if (ret == 0) {
		RTC_CON &= ~RTC_CON_RUN;
		RTC_CNT = seconds;
		RTC_CON |= RTC_CON_RUN;
		if (validate() == 1)
			RTC_ALARM = ALARM_SET;
	}
	close_access();
	hal_irq_restore(irq);
	return ret;
}

/* Stock A057C1E4, inside an open access. */
static void alarm_off(void) {
	RTC_ISNC = 0;
	RTC_ISNRC |= RTC_ISNRC_ALARM;
	uint32_t ctrl = RTC_CTRL | RTC_CTRL_CLR_RTCINT;
	RTC_CTRL = ctrl;
	RTC_CTRL = ctrl;
	RTC_SRC |= MOD_SRC_CLRR;
}

int hal_rtc_unset(void) {
	hal_irqstate_t irq = hal_irq_save();
	int ret = open_access();

	if (ret == 0) {
		alarm_off();
		RTC_ALARM = ALARM_NOT_SET;
	}
	close_access();
	hal_irq_restore(irq);
	return ret;
}

/* Stock A057C0B4. */
int hal_rtc_alarm_set(uint32_t seconds) {
	if (seconds == ALARM_NOT_SET)
		return -EINVAL;
	hal_irqstate_t irq = hal_irq_save();
	int ret = status() == STATUS_OK ? open_access() : -EIO;

	if (ret == 0) {
		int valid = validate();
		if (valid != 0) {
			ret = valid == 1 ? -EAGAIN : -EIO;
		} else {
			RTC_ALARM = seconds;
			RTC_ISNRC |= RTC_ISNRC_ALARM;
			uint32_t ctrl = RTC_CTRL | RTC_CTRL_CLR_RTCINT | RTC_CTRL_RTCOUTEN;
			RTC_CTRL = ctrl;
			RTC_CTRL = ctrl;
			RTC_ISNC = RTC_ISNC_ALARMIE;
		}
	}
	close_access();
	hal_irq_restore(irq);
	return ret;
}

int hal_rtc_alarm_get(uint32_t *seconds) {
	hal_irqstate_t irq = hal_irq_save();
	int ret = status() == STATUS_OK ? open_access() : -EIO;

	if (ret == 0 && validate() == 0 && (RTC_ISNC & RTC_ISNC_ALARMIE) != 0) {
		*seconds = RTC_ALARM;
		ret = 1;
	}
	close_access();
	hal_irq_restore(irq);
	return ret;
}

/* Stock A057BFF0, whose two answers for "yes" differ only in ALARMIR. */
bool hal_rtc_alarm_fired(void) {
	const uint32_t fired = RTC_CTRL_RTCOUTEN | RTC_CTRL_RTCINT;
	hal_irqstate_t irq = hal_irq_save();
	enum status st = status();

	SCU_RTCIF = RTCIF_ENABLE;
	bool ret = st == STATUS_OK && (RTC_CTRL & fired) == fired;
	SCU_RTCIF = 0;
	hal_irq_restore(irq);
	return ret;
}

int hal_rtc_alarm_disable(void) {
	hal_irqstate_t irq = hal_irq_save();
	int ret = open_access();

	if (ret == 0)
		alarm_off();
	close_access();
	hal_irq_restore(irq);
	return ret;
}

void hal_rtc_mark_set(uint32_t mark) {
	hal_irqstate_t irq = hal_irq_save();

	if (status() == STATUS_OK) {
		if (open_access() == 0 && validate() == 0 && (RTC_ISNC & RTC_ISNC_ALARMIE) == 0)
			RTC_ALARM = mark;
		close_access();
	}
	hal_irq_restore(irq);
}

uint32_t hal_rtc_mark_get(void) {
	hal_irqstate_t irq = hal_irq_save();
	uint32_t mark = 0;

	if (status() == STATUS_OK) {
		if (open_access() == 0)
			mark = RTC_ALARM;
		close_access();
	}
	hal_irq_restore(irq);
	return mark >> 24 == HAL_RTC_MARK_ID ? mark : 0;
}
