/* SPDX-License-Identifier: MIT */
/* The SGOLD's trial of 208 MHz (ui/sdk/sdk_ui.c, doc/hw/sgold-s66-clocks.md "208 MHz"): its 30 s are
   of that clock, which is at 104 MHz in the dark. */
#undef NDEBUG
#include <assert.h>

#define settings_open      test_open
#define settings_set_bool  test_set_bool
#define settings_get_bool  test_get_bool
#define val                __val /* glibc's fsid_t */
#include "../../../ui/sdk/sdk_ui.c"
#undef val

static uint32_t clock_ms;
static bool mark;
static struct cpu_stats clocks;

struct bus *sdk_port_bus(void) { return NULL; }
struct settings *test_open(const struct settings_ns *ns, const char *dir, struct bus *bus) {
	(void)ns, (void)dir, (void)bus;
	return (struct settings *)&mark;
}
int test_set_bool(struct settings *s, uint16_t key, bool value) {
	assert(s && key == SYS_CPU_TRIAL);
	mark = value;
	return 0;
}
bool test_get_bool(struct settings *s, uint16_t key) {
	assert(s && key == SYS_CPU_TRIAL);
	return mark;
}

void cpu_stats(struct cpu_stats *out) { *out = clocks; }
int cpu_max_set(enum cpu_level max) {
	clocks.cap = clocks.max = max;
	return 0;
}

static uint32_t tick_now(void) { return clock_ms; }

static void pass(unsigned int s) {
	while (s--) {
		clock_ms += 1000;
		lv_timer_handler();
	}
}

static void screen(bool dark) {
	clocks.max = dark ? CPU_LEVEL_104M : clocks.cap;
	set_dark(dark);
}

static void start(void) {
	assert(!cpu_apply(CPU_LEVEL_208M) && mark);
}

int main(void) {
	lv_init();
	lv_tick_set_cb(tick_now);
	lv_display_delete_refr_timer(lv_display_create(132, 176));

	start();
	pass(29);
	assert(mark);
	pass(2);
	assert(!mark && !trial_timer);

	/* The screen is dark until the first frame, the clock isn't: those seconds count. */
	ui_power.dark = true;
	start();
	pass(10);
	screen(false);
	pass(19);
	assert(mark);
	pass(2);
	assert(!mark && !trial_timer);

	/* Dark when the 30 s are over, and for long: no mark, as a stop now isn't the clock's. */
	start();
	pass(10);
	screen(true);
	assert(!mark);
	pass(600);
	assert(!mark && trial_timer);
	screen(false);
	assert(mark);
	pass(10);
	screen(false); /* powerd's next event, such as a new level */
	pass(9);
	assert(mark);
	pass(2);
	assert(!mark && !trial_timer);

	/* Lit for 5 s at a time. */
	start();
	for (int i = 0; i < 5; i++) {
		pass(5);
		screen(true);
		pass(20);
		screen(false);
		assert(mark && trial_timer);
	}
	pass(6);
	assert(!mark && !trial_timer);

	/* The switch back to it failed its checks: 104 MHz is the cap. */
	start();
	pass(10);
	screen(true);
	clocks.cap = CPU_LEVEL_104M;
	screen(false);
	pass(31);
	assert(!mark);
	assert(!cpu_apply(CPU_LEVEL_104M) && !trial_timer);

	/* A switch-off that was asked for. */
	start();
	pass(10);
	trial_leave();
	assert(!mark && !trial_timer);
	lv_deinit();
	return 0;
}
