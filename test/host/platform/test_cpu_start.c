/* SPDX-License-Identifier: MIT */
/* platform/cpu with a serial cable on the connector, which allows no deep sleep: the PLL's lock is
   watched from the first idle on (doc/hw/clocks.md fact 51), once. */
#include <string.h>

#include <hal/bluetooth.h>
#include <hal/cfi.h>
#include <hal/clock.h>
#include <hal/os.h>
#include <hal/rtc.h>
#include <hal/sccu.h>
#include <hal/stm.h>
#include <hal/tpu.h>
#include <hal/wdt.h>
#include <platform/accessory.h>
#include <platform/console.h>
#include <platform/cpu.h>

#include "../lib/check.h"

static unsigned int watches, inits, sleeps;
static uint64_t now_us;

void hal_sccu_lock_watch(void) { watches++; }
void hal_sccu_init(void) { inits++; }
uint32_t hal_sccu_lock_lost(void) { return 0; }
void hal_sccu_ref_start(void) {}
uint32_t hal_sccu_ref_out(void) { return 1504; }
enum hal_sccu_ref hal_sccu_ref_state(void) { return HAL_SCCU_REF_VALID; }
void hal_sccu_sleep(uint32_t frames, struct hal_sccu_sleep *out) {
	(void)frames;
	memset(out, 0, sizeof(*out));
	sleeps++;
}

static bool cable;
bool accessory_uart_peer(void) { return cable; }
int platform_console_busy(void) { return 0; }

bool hal_bt_sleep_enter(void) { return true; }
void hal_bt_sleep_exit(void) {}
void hal_cfi_load_stats(uint32_t *us, uint32_t *n) { *us = 0, *n = 0; }
uint32_t hal_clock_ahb_hz(void) { return 104000000; }
uint32_t hal_clock_cpu_hz(void) { return 208000000; }
uint32_t hal_clock_fpi1_hz(void) { return 52000000; }
uint32_t hal_clock_level_hz(enum hal_clock_level level) { return level ? 52000000 : 6500000; }
uint32_t hal_clock_measure_cpu_khz(void) { return 208000; }
bool hal_clock_run(enum hal_clock_level level) { return level != HAL_CLOCK_6M5; }
uint32_t hal_clock_run_fault(void) { return 0; }
void hal_clock_wait(enum hal_clock_level level, struct hal_clock_wait *out) {
	memset(out, 0, sizeof(*out));
	out->level = level;
}
hal_irqstate_t hal_irq_save(void) { return 0; }
void hal_irq_restore(hal_irqstate_t state) { (void)state; }
void hal_log(enum hal_log_level level, const char *fmt, ...) { (void)level, (void)fmt; }
uint32_t hal_os_sleep_budget_us(void) { return 1000000; }
void hal_os_sleep_enter(void) {}
void hal_os_sleep_exit(void) {}
void hal_os_sleep_limit(char *who, size_t size) { strncpy(who, "test", size); }
bool hal_os_sleep_sync(uint32_t refout) { (void)refout; return true; }
uint32_t hal_pmic_wdt_sleep_us(void) { return 1000000; }
void hal_rtc_mark_set(uint32_t mark) { (void)mark; }
void hal_stm_add_us(uint32_t us) { now_us += us; }
uint64_t hal_stm_us64(void) { return now_us += 1000; }
uint64_t hal_time_us(void) { return now_us += 1000; }
void hal_tpu_init(uint32_t ticks) { (void)ticks; }
int hal_tpu_irq_attach(hal_irq_handler_t h, void *arg, unsigned int prio) { (void)h, (void)arg, (void)prio; return 0; }
void hal_tpu_irq_enable(bool on) { (void)on; }
void hal_tpu_publish(unsigned int bank, const struct hal_tpu_event *events, size_t n, uint32_t flags) {
	(void)bank, (void)events, (void)n, (void)flags;
}
void hal_tpu_start(void) {}
void hal_tpu_stop(void) {}

int main(void) {
	cable = true;
	cpu_sleep_temperature(2980); /* powerd runs, GSM off: a sleep would be allowed */
	cpu_idle();
	CHECK_INT(watches, 1);
	for (int i = 0; i < 20; i++)
		cpu_idle();
	cpu_request(CPU_CLIENT_AUDIO, CPU_LEVEL_52M);
	cpu_request(CPU_CLIENT_AUDIO, CPU_LEVEL_6M5);
	CHECK_INT(inits, 0);
	CHECK_INT(sleeps, 0);

	cable = false;
	for (int i = 0; i < 20; i++)
		cpu_idle();
	CHECK_INT(inits, 1);
	CHECK(sleeps > 0);
	CHECK_INT(watches, 1);
	return check_result("test_cpu_start");
}
