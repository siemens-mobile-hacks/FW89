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
 * phase shifter 2; any of the four can be the cap, 104 the default (hal/clock.h). */
#if defined(FW89_SGOLD_FULL) && !defined(FW89_RAMBOOT)
#define CPU_SGOLD_DIVIDER 1
#endif

enum cpu_client {
	CPU_CLIENT_AUDIO,
	CPU_CLIENT_L1,
	CPU_CLIENT_JAVA,
	CPU_CLIENT_SIM,   /* raises the running clock too, not only the waits */
	CPU_CLIENT_RADIO, /* as SIM: a call's or packet channel's layer 1, through the cap */
	CPU_CLIENT_VIDEO, /* the video player while it plays: no waits below the cap */
	CPU_CLIENT_CAMERA, /* CIF writes SDRAM independently of the PL080. */
	CPU_CLIENTS
};

/* The client's minimum idle level; CPU_LEVEL_6M5 drops its request. Any thread. */
void cpu_request(enum cpu_client client, enum cpu_level min);

/* The runtime switch: off, the idle thread waits at the running clock as before the governor. */
void cpu_governor_set(bool on);
bool cpu_governor_on(void);

/* The running clock's cap: CPU_LEVEL_208M (the default), CPU_LEVEL_104M or CPU_LEVEL_52M; -EINVAL
   for another level (CPU_SGOLD_DIVIDER: also CPU_LEVEL_26M, and 104 is the default). Any thread; applied at once and
   logged ("cpu: run=..."), as is every change of the waits' level. */
int cpu_max_set(enum cpu_level max);
enum cpu_level cpu_max(void);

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
	uint8_t max; /* the running clock at the snapshot: the cap, or the SIM's lift */
};

struct cpu_load {
	uint32_t khz; /* the average CPU clock: running at b's running clock, each wait at its level */
	uint8_t pct;  /* the time not waiting, 0-100 */
};

void cpu_stats_snapshot(struct cpu_snapshot *out);
/* What the CPU did from a to b; false when no time passed or the counts were reset. */
bool cpu_load(const struct cpu_snapshot *a, const struct cpu_snapshot *b, struct cpu_load *out);
uint32_t cpu_level_hz(enum cpu_level level);
const char *cpu_level_name(enum cpu_level level);
const char *cpu_client_name(enum cpu_client client);

/* The clocks as the CGU has them now, in Hz: the CPU, the AHB and FPI1 (USART, SIM). */
struct cpu_clocks {
	uint32_t cpu_hz, ahb_hz, fpi1_hz;
};
void cpu_clocks(struct cpu_clocks *out);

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
