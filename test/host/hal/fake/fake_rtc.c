/* SPDX-License-Identifier: MIT */
/*
 * The fake applies a write's side effects at the next register access: CLR_RTCBAD and
 * CLR_RTCINT, RTCBAD kept read-only, ACCPOS following CLK_SEL. The shell's registers answer only
 * with SCU_RTCIF = 0xAA, CON/T14/CNT/REL/ISNC/ISNRC/ALARM only with CLK_SEL as well.
 */
#include <hal/os.h>
#include <hal/stm.h>
#include <hal/wdt.h>
#include <pmb887x.h>

#include "fake_rtc.h"

#define REGS       (0x30 / 4)
#define CTRL       rtc[0x10 / 4]
#define CON        rtc[0x14 / 4]
#define T14        rtc[0x18 / 4]
#define CNT        rtc[0x1c / 4]
#define ISNC       rtc[0x24 / 4]
#define ISNRC      rtc[0x28 / 4]
#define ALARM      rtc[0x2c / 4]
#define OSC        (RTC_CTRL_PU32K | RTC_CTRL_CLK32KEN)
#define CTRL_CLEAR (RTC_CTRL_CLR_RTCINT | RTC_CTRL_CLR_RTCBAD)

static uint32_t rtc[REGS], rtcif, scratch, last_cnt;
static bool rtcbad;
static unsigned cnt_writes, closed_accesses;
/* pu32k_at and clk32ken_at are 0 until seen, so the time starts at 1. */
static uint64_t now_us = 1, pu32k_at, clk32ken_at;

static void settle(void) {
	if (CTRL & RTC_CTRL_CLR_RTCBAD)
		rtcbad = false;
	if (CTRL & RTC_CTRL_CLR_RTCINT)
		CTRL &= ~RTC_CTRL_RTCINT;
	if (ISNRC & RTC_ISNRC_ALARM)
		ISNC &= ~RTC_ISNC_ALARMIR;
	ISNRC = 0;
	CTRL = (CTRL & ~(CTRL_CLEAR | RTC_CTRL_RTCBAD)) | (rtcbad ? RTC_CTRL_RTCBAD : 0);
	CON = (CON & ~RTC_CON_ACCPOS) | ((CTRL & RTC_CTRL_CLK_SEL) ? RTC_CON_ACCPOS : 0);

	if ((CTRL & OSC) == RTC_CTRL_PU32K && pu32k_at == 0)
		pu32k_at = now_us;
	if ((CTRL & OSC) == OSC && pu32k_at != 0 && clk32ken_at == 0)
		clk32ken_at = now_us;
	if (CNT != last_cnt) {
		cnt_writes++;
		last_cnt = CNT;
	}
}

volatile uint32_t *fake_mmio32(uint32_t addr) {
	settle();
	if (addr == SCU_BASE + 0x64u)
		return &rtcif;
	scratch = 0;
	if (addr < RTC_BASE || addr >= RTC_BASE + sizeof(rtc))
		return &scratch;

	uint32_t off = addr - RTC_BASE;
	if (off == 0)
		return &rtc[0];
	if (rtcif != 0xaa)
		return &scratch;
	if (off >= 0x14 && (CTRL & RTC_CTRL_CLK_SEL) == 0)
		return &scratch;
	return &rtc[off / 4];
}

hal_irqstate_t hal_irq_save(void) {
	return 0;
}

void hal_irq_restore(hal_irqstate_t state) {
	(void)state;
	settle();
	if (rtcif == 0 && (CTRL & RTC_CTRL_CLK_SEL) == 0)
		closed_accesses++;
}

void hal_udelay(uint32_t us) {
	now_us += us;
}

uint32_t hal_stm_us(void) {
	return (uint32_t)(now_us += 1000);
}

bool hal_pmic_wdt_poll(void) {
	return false;
}

void fake_rtc_power_on_reset(void) {
	for (unsigned i = 0; i < REGS; i++)
		rtc[i] = 0;
	rtc[0] = MOD_CLC_DISR | MOD_CLC_DISS;
	T14 = 0xdead0123;
	CNT = 0x12345678;
	rtcbad = false;
}

void fake_rtc_switched_off(uint32_t seconds) {
	settle();
	if (!(CON & RTC_CON_RUN) || (CTRL & OSC) != OSC || rtcbad)
		return;
	if (ALARM - CNT < seconds) {
		ISNC |= RTC_ISNC_ALARMIR;
		if (ISNC & RTC_ISNC_ALARMIE)
			CTRL |= RTC_CTRL_RTCINT;
	}
	CNT += seconds;
}

bool fake_rtc_request(void) {
	settle();
	return (CTRL & RTC_CTRL_RTCINT) || (ISNC & RTC_ISNC_ALARMIR);
}

void fake_rtc_half_second(void) {
	T14 = 0xf800f000;
}

void fake_rtc_supply_drop(void) {
	rtcbad = true;
	settle();
}

void fake_rtc_counter_stopped(void) {
	CTRL = OSC;
	CON &= ~RTC_CON_RUN;
}

void fake_rtc_restart(void) {
	rtcif = 0;
	settle();
	last_cnt = CNT;
	cnt_writes = closed_accesses = 0;
	pu32k_at = clk32ken_at = 0;
}

bool fake_rtc_clock_on(void) {
	settle();
	return (CTRL & (OSC | RTC_CTRL_RTCBAD)) == OSC;
}

bool fake_rtc_rtcbad(void) {
	return rtcbad;
}

bool fake_rtc_counting(void) {
	return (CON & (RTC_CON_RUN | RTC_CON_PRE)) == (RTC_CON_RUN | RTC_CON_PRE) &&
	       (T14 & RTC_T14_REL) == 0xf000;
}

bool fake_rtc_closed(void) {
	return rtcif == 0 && (CTRL & RTC_CTRL_CLK_SEL) == 0 && closed_accesses > 0;
}

void fake_rtc_alarm_left(uint32_t value) {
	ALARM = value;
}

uint32_t fake_rtc_alarm(void) {
	return ALARM;
}

unsigned fake_rtc_cnt_writes(void) {
	settle();
	return cnt_writes;
}

int64_t fake_rtc_osc_wait_us(void) {
	if (pu32k_at == 0)
		return -1;
	return clk32ken_at != 0 ? (int64_t)(clk32ken_at - pu32k_at) : 0;
}
