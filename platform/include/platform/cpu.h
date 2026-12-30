/* SPDX-License-Identifier: MIT */
/*
 * The CPU clock governor (D70, doc/hw/clocks.md "Idle"). The CPU runs at 208 MHz, or at the
 * user's cap (D65: 104 MHz as the stock S68/S75, or 52); the idle thread waits for interrupts at
 * the lowest level allowed and is back at the running clock before any interrupt handler runs. A
 * service that needs a higher level while idle holds a request; the highest request wins, never
 * above the running clock. The SIM's request also lifts the running clock above a lower cap for
 * the length of an exchange. Internal to the firmware: not in the SDK.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The idle levels, lowest first (hal/clock.h's). */
enum cpu_level {
	CPU_LEVEL_6M5,
	CPU_LEVEL_52M,
	CPU_LEVEL_104M,
	CPU_LEVEL_208M,
	CPU_LEVELS
};

/* On the S65/S66 the external bus stays at 104 MHz. No 6.5 MHz level
 * exists, so slot zero represents the CPU-only /4 setting. */
#if defined(FW89_S66_RAM_104) || defined(FW89_SGOLD_FULL)
#define CPU_LEVEL_26M CPU_LEVEL_6M5
#endif
/* The SGOLD flash images: 26, 52 and 104 MHz from the stock's CPU divider, 208 with the AHB on
 * phase shifter 2; any of the four can be the cap (hal/clock.h). The governor starts at 104 and the UI applies the
 * saved cap, 208 by default. */
#if defined(FW89_SGOLD_FULL) && !defined(FW89_RAMBOOT)
#define CPU_SGOLD_DIVIDER 1
#endif

enum cpu_client {
	CPU_CLIENT_AUDIO,
	CPU_CLIENT_L1,
	CPU_CLIENT_JAVA,
	CPU_CLIENT_SIM,   /* raises the running clock too, not only the waits */
	CPU_CLIENT_RADIO, /* as SIM: a call's or packet channel's layer 1, through the cap; on SGOLD all of
	                     layer 1, and only the running clock */
	CPU_CLIENT_VIDEO, /* the video player while it plays: no waits below the cap */
	CPU_CLIENT_CAMERA, /* CIF writes SDRAM independently of the PL080. */
	CPU_CLIENT_SERIAL, /* a PC's session on the serial port: no sleep, short waits for its FIFO */
	CPU_CLIENTS
};

/* The client's minimum idle level; CPU_LEVEL_6M5 drops its request. Any thread. */
void cpu_request(enum cpu_client client, enum cpu_level min);

/* The runtime switch: off, the idle thread waits at the running clock as before the governor. */
void cpu_governor_set(bool on);
bool cpu_governor_on(void);

/* The running clock's cap: CPU_LEVEL_208M (the default), CPU_LEVEL_104M or CPU_LEVEL_52M; -EINVAL
   for another level (CPU_SGOLD_DIVIDER: also CPU_LEVEL_26M, and 104 until the first call). Any thread; applied at once and
   logged ("cpu: run=..."), as is every change of the waits' level. */
int cpu_max_set(enum cpu_level max);
enum cpu_level cpu_max(void);
#ifdef CPU_SGOLD_DIVIDER
/* The screen went dark or lit: dark, a 208 MHz cap runs at 104 so that the phone can sleep deeply.
   Any thread. */
void cpu_screen_dark(bool dark);
#endif

struct cpu_level_stats {
	uint64_t wait_us; /* time waiting for an interrupt at this level */
	uint32_t waits;
	uint32_t worst_down_us; /* from the idle call to the wait */
	uint32_t worst_up_us;   /* from the wake to the running clock */
};

struct cpu_stats {
	uint64_t since_us; /* hal_time_us() when the counts started */
	uint64_t now_us;
	struct cpu_level_stats level[CPU_LEVELS];
	uint32_t switches; /* waits below the running clock: each is a switch down and one up */
	uint8_t request[CPU_CLIENTS];
	bool on;
	uint8_t max; /* enum cpu_level: the running clock, the cap or the SIM's lift above it */
	uint8_t cap; /* enum cpu_level: the user's cap */
};

void cpu_stats(struct cpu_stats *out);
void cpu_stats_reset(void);

/* The wait counters alone, for the status bar's CPU widget: a copy, nothing added to the idle
   path. */
struct cpu_snapshot {
	uint64_t since_us; /* the counts' start: a reset in between changes it */
	uint64_t now_us;
	uint64_t wait_us[CPU_LEVELS];
	uint64_t sleep_us; /* in the SCCU sleep: the CPU stopped */
	uint8_t max; /* the running clock at the snapshot: the cap, or the SIM's lift */
};

struct cpu_load {
	uint32_t khz; /* the average CPU clock: running at b's running clock, each wait at its level */
	uint8_t pct;  /* the time not waiting, 0-100 */
};

void cpu_stats_snapshot(struct cpu_snapshot *out);
/* The busiest threads since the last call, "name=percent ..."; empty in a release build. */
void cpu_threads(char *out, size_t size);
/* What the CPU did from a to b; false when no time passed or the counts were reset. */
bool cpu_load(const struct cpu_snapshot *a, const struct cpu_snapshot *b, struct cpu_load *out);
uint32_t cpu_level_hz(enum cpu_level level);
const char *cpu_level_name(enum cpu_level level);
const char *cpu_client_name(enum cpu_client client);

/* The clocks as the CGU has them now, in Hz: the CPU, the AHB and FPI1 (USART, SIM). */
struct cpu_clocks {
	uint32_t cpu_hz, ahb_hz, fpi1_hz;
	uint32_t flash_load_us, flash_load_restarts; /* hal_cfi_load_stats() */
	uint32_t pll_lost; /* how often the PLL lost its lock */
};
void cpu_clocks(struct cpu_clocks *out);

/*
 * The SCCU sleep (D86, doc/hw/clocks.md "SCCU sleep"), the idle thread's deepest wait: the
 * oscillator and the PLL off, the CPU and the GSM timer stopped for whole TDMA frames, the OS tick
 * paused. It runs only while layer 1 is its client and gives frames, no client asks for more than
 * the lowest level, no veto holds, the 32 kHz reference was measured, and the OS's next timer
 * and the PMIC watchdog leave at least HAL_SCCU_MIN_FRAMES. The screen may be on.
 * Not in the SGOLD's RAM image, which has no governor, nor in RAM-booted application images (FW89_RAMBOOT with
 * FW89_DIAGNOSTICS in CMake's layers, FW89_RAMBOOT_DEBUG in NuttX's): their SRAM has no room
 * for the sleep routine (the EL71's is full), and a RAM boot comes over the boot box or a cable,
 * with which the stock doesn't sleep either (doc/hw/clocks.md fact 48).
 */
#ifdef FW89_SGOLD_FULL
#ifndef FW89_RAMBOOT
#define CPU_SCCU_SLEEP 1
#endif
#elif !defined(FW89_S66_RAM_104) && !defined(FW89_SGOLD_ONLY) && \
        !(defined(FW89_RAMBOOT) && defined(FW89_DIAGNOSTICS)) && !defined(FW89_RAMBOOT_DEBUG)
#define CPU_SCCU_SLEEP 1
#endif

/*
 * On the SGOLD no phone has shown yet that its sleep ends well, so FW89 watches it: a wake-up that took
 * too long ends the sleeping until the next start, and so does a start after the watchdog had to switch
 * the phone off in one (doc/sleep.md, "The SGOLD phones"). Each has a line in the log.
 */
enum cpu_sleep_stop {
	CPU_SLEEP_GOES_ON,
	CPU_SLEEP_STOP_LATE,    /* a wake-up took too long */
	CPU_SLEEP_STOP_HUNG,    /* the last run ended in a sleep */
	CPU_SLEEP_STOP_ROUTINE, /* the routine isn't in its place */
	CPU_SLEEP_STOP_HANGS,   /* cpu_sleep_forbid(): it hung in more than one run */
};
/* What keeps the SGOLD awake, bits: whatever the sleep would take the clock from (the stock's, doc/hw/
   sgold-sleep.md fact 4), then what FW89 adds. */
enum cpu_sleep_busy {
	CPU_SLEEP_BUSY_DSP,    /* sound, a recording, layer 1 */
	CPU_SLEEP_BUSY_CHARGE, /* the charging tick */
	CPU_SLEEP_BUSY_FAST,   /* 208 MHz */
	CPU_SLEEP_BUSY_FLASH,  /* a flash operation */
	CPU_SLEEP_BUSY_CARD,   /* a card operation */
	CPU_SLEEP_BUSY_MOTOR,  /* vibration */
	CPU_SLEEP_BUSY_KEYS,   /* the keypad's light */
	CPU_SLEEP_BUSY_COUNT
};
const char *cpu_sleep_busy_name(enum cpu_sleep_busy busy);
#ifdef FW89_SGOLD_FULL
/* Whether the last run ended in a sleep that the PMIC's watchdog cut off; not one whose battery was taken
   out meanwhile. */
bool cpu_sleep_hung(void);
/* No deep sleep in this run. Before the first cpu_sleep_temperature(). */
void cpu_sleep_forbid(void);
#endif
/* hal_sccu_routine() */
const char *cpu_sleep_order(void);

/* Reserve the TPU across layer 1 setup and teardown, including failed starts. */
void cpu_sleep_radio(bool active);
/* Powerd's board temperature in tenths of a kelvin, zero if unavailable. */
void cpu_sleep_temperature(int dk);

/* Layer 1's frames (gsm_l1_sleep_frames(), gsm_l1_slept() in siegsm/gsm_l1.h); NULLs end it. */
void cpu_sleep_client(uint32_t (*frames)(void), void (*slept)(uint32_t frames));

enum cpu_sleep_veto {
	CPU_SLEEP_VETO_USER,  /* fw89 sleep off */
	CPU_SLEEP_VETO_CABLE, /* a UART peer on the connector (accessory_uart_peer()), as the stock */
	CPU_SLEEP_VETO_USB,   /* USB needs the PLL even while waiting for a bus reset */
	CPU_SLEEP_VETOES
};
/* Threads set USER and USB. The idle thread checks CABLE itself. */
void cpu_sleep_veto(enum cpu_sleep_veto veto, bool on);

/* What an idle phone waited for instead of sleeping. */
enum cpu_awake {
	CPU_AWAKE_BUSY, /* + enum cpu_sleep_busy, SGOLD: the first that holds */
	CPU_AWAKE_RADIO = CPU_SLEEP_BUSY_COUNT, /* layer 1 busy, or its next work too close */
	CPU_AWAKE_CLIENT, /* another client asked for quicker waits (cpu_request()) */
	CPU_AWAKE_OS,     /* the OS's next timer too close */
	CPU_AWAKE_WDT,    /* the PMIC watchdog's toggle too close */
	CPU_AWAKE_UART,
	CPU_AWAKE_BT,
	CPU_AWAKE_USB,
	CPU_AWAKE_CABLE,
	CPU_AWAKE_OTHER, /* switched off, stopped, or the 32 kHz reference is being measured */
	CPU_AWAKE_COUNT
};
struct cpu_sleep_stats {
	uint64_t awake_us[CPU_AWAKE_COUNT]; /* idle but awake */
	uint64_t slept_us;    /* real time asleep: from the consumed frame interrupt to the return */
	uint64_t stm_lost_us; /* the part of it the STM didn't count, added to the time (hal/stm.h) */
	uint32_t sleeps;      /* ended by the SCCU (full) */
	uint32_t early;       /* ended early by another interrupt */
	uint32_t abandoned;   /* the CPU clock didn't stop */
	uint32_t missed;      /* no frame interrupt ended the wait before it */
	uint32_t dma;         /* a DMA channel ran in the wait before it */
	uint32_t frames;      /* frame interrupts skipped */
	uint32_t longest;     /* frames, one sleep */
	uint32_t short_os;    /* refused: the OS's next timer too close */
	uint32_t short_wdt;   /* refused: the PMIC watchdog's toggle too close */
	uint32_t short_bt;    /* refused: the Bluetooth controller awake (hal/bluetooth.h) */
	uint32_t short_uart;  /* refused: the console sending or just received (platform/console.h) */
	uint32_t short_busy[CPU_SLEEP_BUSY_COUNT]; /* refused, SGOLD */
	uint32_t late;        /* wake-ups that took too long, SGOLD */
	uint32_t worst_awake_us; /* the longest that a sleep's way in and out took, SGOLD */
	uint8_t stop;         /* enum cpu_sleep_stop, now */
	uint32_t limited_os;  /* shortened by the OS's next timer */
	/* The OS timers' owners (hal/os.h) that refused or shortened sleeps most, with their counts:
	   what keeps the phone awake. */
	struct {
		char who[16];
		uint32_t n;
	} os_limit[6];
	uint32_t refs;        /* reference measurements started */
	uint32_t ref_failed;
	uint8_t vetoes;       /* 1 << enum cpu_sleep_veto, now */
	bool client;          /* layer 1 is the client */
	bool ref_valid;
	bool timer;           /* the TPU runs without layer 1 */
	uint32_t rtc_syncs;
};
void cpu_sleep_stats(struct cpu_sleep_stats *out);

/* The idle thread's body, from os/, with IRQ masked. */
void cpu_idle(void);
/* Microseconds since boot (the hardware timer), for timing below the system tick. */
uint64_t cpu_time_us(void);

/* The OS's wake-ups since boot or the last reset (doc/power-wakeups.md, `fw89 wakeups`): the
   timers that expired by owner, the ticks in which any did, and the interrupts per source. */
#define CPU_WAKE_MAX 48
struct cpu_wake {
	char owner[24];
	uint32_t count;
};
struct cpu_wakeups {
	uint64_t ms;
	uint32_t instants;
	size_t n;
	struct cpu_wake wake[CPU_WAKE_MAX];
};
void cpu_wakeups(struct cpu_wakeups *out);
void cpu_wakeups_reset(void);
uint32_t cpu_irq_count(unsigned int irq);
