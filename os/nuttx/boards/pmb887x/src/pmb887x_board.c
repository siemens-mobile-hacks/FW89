/* SPDX-License-Identifier: MIT */
/*
 * FW89's board: the memory map the chip's MMU code builds (doc/architecture.md section 4,
 * "Memory map at run time"), from boardgen's board.h, and NuttX's late board init.
 */
#include <stdbool.h>
#include <nuttx/config.h>

#include <assert.h>
#include <stddef.h>
#include <string.h>
#include <syslog.h>

#include <nuttx/board.h>
#include <nuttx/random.h>
#include <nuttx/fs/fs.h>
#include <nuttx/kthread.h>
#include <nuttx/sched.h>

#include <board.h>
#include <hal/adc.h>
#if defined(CONFIG_PMB887X_SGOLD_DIAG) && !defined(CONFIG_FW89_RAMBOOT)
#include <hal/sgold_adc.h>
#endif
#include <hal/boot.h>
#include <hal/os.h>
#include <hal/rtc.h>
#ifdef CONFIG_PMB887X_SGOLD_DIAG
#include <hal/sgold.h>
#endif
#include <hal/stm.h>
#include <hal/tcm.h>
#include <hal/wdt.h>
#if defined(CONFIG_PMB887X_SGOLD_FULL) && !defined(CONFIG_FW89_RAMBOOT)
#endif
#ifdef CONFIG_RTC
#include <platform/power.h>
#include <platform/rtc.h>
#endif
#include <platform/display.h>
#include <platform/watchdog.h>

#include "chip.h"

#include "board_init.h"
#include "fw89_card.h"
#include "fw89_data.h"
#if defined(CONFIG_FS_SIEFFS) && \
        (!defined(CONFIG_PMB887X_SGOLD_DIAG) || defined(CONFIG_PMB887X_SGOLD_FULL))
#include "fw89_crash_stop.h"
#include "fw89_logs.h"
#endif
#include "fw89_sgold_storage.h"
#include "fw89_rom.h"
#include "fw89_appfs.h"
#include "fw89_syslog.h"

static_assert(CONFIG_RAM_START == HAL_SDRAM_BASE && CONFIG_RAM_SIZE == FW89_BOARD_RAM_SIZE,
        "NuttX's RAM is the board's SDRAM");

#define MIB(n)        ((uint32_t)(n) << 20)
/* The lowest place /data may start on the image's boards (D154): above it, flash may be written.
 * The storage makes what is the apps area's on this phone a code bank (fw89_data.c). */
#ifdef CONFIG_FW89_RAMBOOT
#define DATA_SECTIONS (FW89_FLASH_DATA_MIN_START & ~(MIB(1) - 1))
#else
#define DATA_SECTIONS FW89_FLASH_APPS_MIN
#endif

const struct pmb887x_map g_pmb887x_map[] = {
#if defined(CONFIG_PMB887X_SGOLD_FULL) && !defined(CONFIG_FW89_RAMBOOT)
        {0xa0000000, 0x20000, PMB887X_ROM_CACHED},
        {0xa0020000, 0x60000, PMB887X_RAM_UNCACHED},
        {0xa0080000, 0x20000, PMB887X_ROM_CACHED},
        {0xa00a0000, 0x60000, PMB887X_RAM_UNCACHED},
        {0xa0100000, MIB(1), PMB887X_RAM_UNCACHED},
        {0xa0200000, 0x20000, PMB887X_RAM_UNCACHED},
        {0xa0220000, 0x40000, PMB887X_RAM_UNCACHED},
        {0xa0260000, 0xa0000, PMB887X_RAM_UNCACHED},
        {0xa0300000, MIB(5), PMB887X_RAM_UNCACHED},
        {0xa0800000, MIB(6), PMB887X_ROM_CACHED},
        /* EELITE of layout A is in here: the storage makes it read-only (protect_eelite()). */
        {0xa0e00000, MIB(18), PMB887X_RAM_UNCACHED},
#elif defined(CONFIG_PMB887X_SGOLD_FULL)
        /* RAM boot: the stock firmware stays read-only, so a stray store faults. The storage opens
         * the stock's volumes once it knows where this phone has them (memprot_flash_data()). */
        {0xa0000000, MIB(32), PMB887X_ROM_CACHED},
#elif defined(CONFIG_PMB887X_SGOLD_DIAG)
        {FW89_FLASH_BASE, FW89_FLASH_SIZE, PMB887X_ROM_CACHED},
#else
        /* Code banks: BCORE, EELITE, fw and apps; read-only, a store to them
         * faults before it reaches the bus (XIP in a flash image, the stock firmware in a RAM boot). */
        {FW89_FLASH_BASE, DATA_SECTIONS - FW89_FLASH_BASE, PMB887X_ROM_CACHED},
        /* Data banks: sieffs keeps its own copies in RAM, and CFI status reads must not be cached.
         * A RAM boot's stock FFS volumes lie here; the NOR driver writes nothing else (hal/cfi.h). */
        {DATA_SECTIONS, FW89_FLASH_BASE + FW89_FLASH_SIZE - DATA_SECTIONS, PMB887X_RAM_UNCACHED},
#endif
        {HAL_SDRAM_BASE, FW89_BOARD_RAM_SIZE, PMB887X_RAM_CACHED},
        /* Internal SRAM shares the first MiB with VA 0, which stays unmapped. */
        {0x00080000, 0x00018000, PMB887X_RAM_CACHED},
        /* ITCM, as hal/src/boot/head.S places it. */
        {0x01000000, 0x00002000, PMB887X_RAM_CACHED},
        /* The data TCM, from hal_dtcm_on() on. */
        {HAL_DTCM_BASE, HAL_DTCM_SIZE, PMB887X_RAM_CACHED},
        /* Peripherals up to the vector page's MiB. */
        {0xF0000000, MIB(255), PMB887X_DEVICE},
};
const size_t g_pmb887x_nmap = sizeof(g_pmb887x_map) / sizeof(g_pmb887x_map[0]);

#ifdef CONFIG_BOARD_INITRNGSEED
/* The entropy pool's first seed (crypto/random_pool.c, for /dev/urandom: the TLS client's keys,
   doc/browser.md). The chip has no hardware RNG that FW89 knows of, so this is what the board
   has when /dev/urandom registers: the system timer read around the slower RTC and ADC
   conversions, the converter's low bits of the battery input (noise on the real phone, fixed
   values in the emulator), and an address. The pool keeps growing with the interrupt timing
   (CONFIG_CRYPTO_RANDOM_POOL_COLLECT_IRQ_RANDOMNESS). */
void board_init_rngseed(void) {
	uint32_t words[16];
	size_t n = 0;
	unsigned i;

	words[n++] = hal_stm_us();
	hal_rtc_read(&words[n++]);
	words[n++] = hal_stm_us();
	words[n++] = (uint32_t)(uintptr_t)&words;
#ifdef CONFIG_PMB887X_SGOLD_DIAG
	/* SGOLD: the S66/S65 battery converter (hal/sgold_adc.h) on flash images; elsewhere the
	   timer, the RTC and the address alone. */
#ifndef CONFIG_FW89_RAMBOOT
	for (i = 0; i < 4; i++) {
		uint16_t code;
		uint32_t t = hal_stm_us();

		if (hal_s66_battery_adc(&code))
			break;
		words[n++] = code;
		words[n++] = hal_stm_us() - t;
	}
#endif
	(void)i;
#else
	hal_adc_init();
	for (i = 0; i < 4; i++) {
		uint16_t normal, inverted;
		uint32_t t = hal_stm_us();

		if (hal_adc_measure(fw89_board()->adc_battery, &normal, &inverted))
			break;
		words[n++] = ((uint32_t)normal << 16) | inverted;
		words[n++] = hal_stm_us() - t;
	}
#endif
	up_rngaddentropy(RND_SRC_HW, words, n);
}
#endif

#if defined(CONFIG_PMB887X_SGOLD_DIAG) && defined(CONFIG_SYSTEM_NSH)
static void s66_pattern(void) {
	static uint16_t frame[176][132];
	static const uint16_t bars[] = {0xf800, 0x07e0, 0x001f, 0xffe0, 0xf81f, 0x07ff};
	for (unsigned y = 0; y < 176; y++)
		for (unsigned x = 0; x < 132; x++) {
			uint16_t color = bars[x / 22];
			if (x == 0 || y == 0 || x == 131 || y == 175)
				color = 0xffff;
			else if (x < 16 && y < 16)
				color = 0;
			frame[y][x] = color;
		}
	bool ready = hal_sgold_display_init();
	uint32_t start = hal_stm_us();
	bool ok = ready && hal_sgold_display_write(0, 0, 132, 176, frame[0], 132);
	uint32_t elapsed = hal_stm_us() - start;
#ifdef FW89_S66_PULSE
	bool light = ok && hal_s66_light_pulse();
#else
	bool light = ok && hal_sgold_light(true);
#endif
	syslog(LOG_INFO, "s66: LR38826 %d pattern %d in %u us light %d\n", ready, ok, (unsigned)elapsed, light);
}
#endif

#ifdef CONFIG_RTC
/* up_rtc_initialize() started the clock and read the time before the syslog was up. */
static void rtc_report(void) {
	uint32_t seconds;

	rtc_read(&seconds);
	syslog(LOG_INFO, "rtc: 32 kHz clock %s, time %s %lu\n",
	        rtc_clock_started() ? "started" : "running", rtc_state_name(rtc_state()),
	        (unsigned long)seconds);
	rtc_last_mark();
}
#elif defined(CONFIG_PMB887X_SGOLD_DIAG)
/* The keypad scanner runs on the RTC's 32 kHz clock, which is off after the RTC loses power
 * (doc/hw/rtc.md facts 13-15). The stock's two steps with its 700 ms between them. */
static void sgold_rtc_32k(void) {
	bool started = hal_rtc_start();

	if (started) {
		uint32_t start = hal_stm_us();
		while (hal_stm_us() - start < HAL_RTC_OSC_STARTUP_US)
			hal_pmic_wdt_poll();
	}
	hal_rtc_clock_enable();
	syslog(LOG_INFO, "rtc: 32 kHz clock %s\n", started ? "started" : "running");
}
#endif

/* The panel's bring-up is mostly waits for its supplies (hundreds of ms on the S66's LR38826):
 * in the UI's builds it runs on a thread of its own while the storage mounts, and the boot image
 * follows the mounts at once. Nothing else uses the display before board_late_initialize()
 * returns, which waits for it; the UI's display_init() then finds it up. */
#if defined(CONFIG_PMB887X_SGOLD_FULL) && !defined(CONFIG_FW89_RAMBOOT)
extern void ui_early_boot(void);
#define DISPLAY_STACK 4096
#else
#define DISPLAY_STACK 2048
#endif

static hal_sem_t display_done;
static int display_ret;
static bool display_started;

static int display_thread(int argc, char *argv[]) {
	(void)argc;
	(void)argv;
	display_ret = display_init();
#if defined(CONFIG_PMB887X_SGOLD_FULL) && !defined(CONFIG_FW89_RAMBOOT)
	if (!display_ret && power_start_reason() == POWER_START_KEY)
		ui_early_boot();
#endif
	hal_sem_post(&display_done);
	return 0;
}

#define NAME_OF(x) #x
#define ENTRY_NAME(x) NAME_OF(x)

bool pmb887x_has_ui(void) {
	return strcmp(ENTRY_NAME(CONFIG_INIT_ENTRYPOINT), "fw89_main") == 0;
}

static void display_start(void) {
	if (!pmb887x_has_ui())
		return;
	/* Above the mounting thread, which never sleeps; the display thread mostly does. */
	struct sched_param param;
	if (nxsched_get_param(0, &param) < 0)
		return;
	int prio = param.sched_priority < SCHED_PRIORITY_MAX ? param.sched_priority + 1
	                                                      : SCHED_PRIORITY_MAX;
	hal_sem_init(&display_done, 0);
	display_started = kthread_create("display", prio, DISPLAY_STACK, display_thread, NULL) > 0;
}

static void display_join(void) {
	if (!display_started)
		return;
	hal_sem_wait(&display_done);
	display_started = false;
	if (display_ret < 0)
		syslog(LOG_ERR, "display: early start %d, again with the UI\n", display_ret);
}

#ifdef CONFIG_FW89_WATCHDOG
static volatile bool g_started;
#endif

void pmb887x_start_goes_on(void) {
#ifdef CONFIG_FW89_WATCHDOG
	if (!g_started)
		hal_pmic_wdt_lease(WATCHDOG_BOOT_LEASE_MS * 1000u);
#endif
}

/* The drivers it calls are in every image but the SGOLD's RAM and diagnostic ones. */
#if !defined(CONFIG_PMB887X_SGOLD_DIAG) || \
        (defined(CONFIG_PMB887X_SGOLD_FULL) && !defined(CONFIG_FW89_RAMBOOT))
#define CRASH_STOP 1
#endif

void board_late_initialize(void) {
#ifdef CRASH_STOP
	fw89_crash_stop_initialize();
#endif
	fw89_syslog_initialize();
#if !defined(CONFIG_PMB887X_SGOLD_DIAG) || defined(CONFIG_PMB887X_SGOLD_FULL)
	pmb887x_power_initialize();
#elif defined(CONFIG_SYSTEM_NSH)
	s66_pattern();
#endif
#ifdef CONFIG_FS_PROCFS
	int ret = nx_mount(NULL, "/proc", "procfs", 0, NULL);

	if (ret < 0)
		syslog(LOG_ERR, "procfs mount failed: %d\n", ret);
#endif
#ifdef CONFIG_RTC
	rtc_report();
#elif defined(CONFIG_PMB887X_SGOLD_DIAG)
	sgold_rtc_32k();
#endif
#ifdef CONFIG_PMB887X_SGOLD_DIAG
	hal_sgold_bluetooth_hold();
#endif
	pmb887x_input_initialize();
#ifdef CONFIG_FS_ROMFS
	fw89_rom_mount();
#endif
#ifdef CONFIG_FW89_APPFS
	fw89_appfs_mount();
#endif
#ifdef CONFIG_PMB887X_SGOLD_FULL
	/* The writer waits for /data's sieffs; without storage the lines stay in its ring. */
	fw89_logs_initialize();
#ifndef CONFIG_FW89_RAMBOOT
	/* The battery calibration is read from the EEPROM before the storage can keep its bank
	 * busy. The audio data is the image's own (D118); writes are gated by the layout check
	 * (flashmap_identify, fw89_sgold_storage.c), not by the firmware (D124). */
	if (power_init() < 0)
		syslog(LOG_INFO, "sgold: no battery calibration on %s\n", fw89_board()->name);
#endif
	display_start();
	if (fw89_sgold_storage() < 0)
		syslog(LOG_ERR, "sgold: storage mount failed\n");
	fw89_logs_mounts_done();
	display_join();
#elif defined(CONFIG_FS_SIEFFS)
	display_start();
	fw89_data_mount();
	display_join();
#ifndef CONFIG_PMB887X_SGOLD_DIAG
	fw89_logs_initialize();
#endif
#endif
#ifdef CONFIG_FS_FAT
	fw89_card_initialize();
#endif
#if !defined(CONFIG_PMB887X_SGOLD_DIAG) || defined(CONFIG_PMB887X_SGOLD_FULL)
#ifdef CONFIG_FW89_WATCHDOG
	g_started = true;
#endif
	pmb887x_watchdog_start();
#endif
}
