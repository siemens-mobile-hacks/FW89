/* SPDX-License-Identifier: MIT */
/* The keypad lock's rules as a table: the slider's position, the key, the situation. */
#include <fw89/settings.h>

#include "../lib/check.h"
#include "ui/lock.h"

enum { OPEN, CLOSED, POSITIONS };
enum { IDLE, ASKED, CALL, ALARM, SITUATIONS };

#define P UI_LOCK_PASS
#define D UI_LOCK_DROP
#define H UI_LOCK_HINT
#define O UI_LOCK_HOLD
#define A UI_LOCK_ASK
#define S UI_LOCK_STAY
#define U UI_LOCK_OPEN

static const struct {
	const char *name;
	uint8_t role, code, type;
	/* idle, "Press OK to unlock" shown, the call screen, a ringing alarm */
	uint8_t want[POSITIONS][SITUATIONS];
} table[] = {
        {"digit", 0, FW89_KEY_CODE_0 + 5, FW89_KEY_PRESS, {{H, H, P, P}, {H, H, P, P}}},
        {"digit held", 0, FW89_KEY_CODE_0 + 5, FW89_KEY_LONG_PRESS, {{D, D, P, P}, {D, D, P, P}}},
        {"digit repeated", 0, FW89_KEY_CODE_0 + 5, FW89_KEY_REPEAT, {{D, D, P, P}, {D, D, P, P}}},
        {"star", 0, FW89_KEY_CODE_STAR, FW89_KEY_PRESS, {{H, H, P, P}, {H, H, P, P}}},
        {"hash", 0, FW89_KEY_CODE_HASH, FW89_KEY_PRESS, {{O, O, P, P}, {H, H, P, P}}},
        {"hash held", 0, FW89_KEY_CODE_HASH, FW89_KEY_LONG_PRESS, {{U, U, P, P}, {U, U, P, P}}},
        {"hash let go", 0, FW89_KEY_CODE_HASH, FW89_KEY_RELEASE, {{D, D, P, P}, {D, D, P, P}}},
        {"center", FW89_KEY_ROLE_CENTER, 100, FW89_KEY_PRESS, {{H, H, P, P}, {H, S, P, P}}},
        {"center held", FW89_KEY_ROLE_CENTER, 100, FW89_KEY_LONG_PRESS, {{D, D, P, P}, {D, D, P, P}}},
        {"left soft", FW89_KEY_ROLE_SOFT_LEFT, 100, FW89_KEY_PRESS, {{H, H, P, P}, {H, U, P, P}}},
        {"right soft", FW89_KEY_ROLE_SOFT_RIGHT, 100, FW89_KEY_PRESS, {{H, H, P, P}, {H, S, P, P}}},
        {"up", FW89_KEY_ROLE_UP, 100, FW89_KEY_PRESS, {{H, H, P, P}, {H, H, P, P}}},
        {"end", FW89_KEY_ROLE_END, 100, FW89_KEY_PRESS, {{H, H, P, P}, {A, A, P, P}}},
        {"end held", FW89_KEY_ROLE_END, 100, FW89_KEY_LONG_PRESS, {{D, D, D, P}, {D, D, D, P}}},
        {"send", FW89_KEY_ROLE_SEND, 100, FW89_KEY_PRESS, {{H, H, P, P}, {H, H, P, P}}},
        {"switcher", FW89_KEY_ROLE_APP_SWITCHER, 100, FW89_KEY_PRESS, {{H, H, P, P}, {H, H, P, P}}},
        {"camera", FW89_KEY_ROLE_CAMERA, 100, FW89_KEY_PRESS, {{H, H, P, P}, {H, H, P, P}}},
        {"music", FW89_KEY_ROLE_MUSIC, 100, FW89_KEY_PRESS, {{H, H, P, P}, {H, H, P, P}}},
        {"play", FW89_KEY_ROLE_PLAY_PAUSE, 100, FW89_KEY_PRESS, {{H, H, P, P}, {H, H, P, P}}},
        {"play held", FW89_KEY_ROLE_PLAY_PAUSE, 100, FW89_KEY_LONG_PRESS, {{D, D, P, P}, {D, D, P, P}}},
        {"volume up", FW89_KEY_ROLE_VOLUME_UP, 100, FW89_KEY_PRESS, {{H, H, P, P}, {H, H, P, P}}},
        {"volume down", FW89_KEY_ROLE_VOLUME_DOWN, 100, FW89_KEY_PRESS, {{H, H, P, P}, {H, H, P, P}}},
        {"volume held", FW89_KEY_ROLE_VOLUME_UP, 100, FW89_KEY_REPEAT, {{D, D, P, P}, {D, D, P, P}}},
};

int main(void) {
	for (unsigned i = 0; i < sizeof(table) / sizeof(table[0]); i++)
		for (int pos = 0; pos < POSITIONS; pos++)
			for (int sit = 0; sit < SITUATIONS; sit++) {
				struct ui_lock_at at = {.closed = pos == CLOSED,
				        .asking = sit == ASKED,
				        .call = sit == CALL,
				        .call_screen = sit == CALL,
				        .alarm = sit == ALARM};
				struct fw89_key k = {
				        .type = table[i].type, .role = table[i].role, .code = table[i].code};
				int got = ui_lock_key(&at, &k);
				if (got != table[i].want[pos][sit]) {
					fprintf(stderr, "%s, %s, situation %d: %d, want %d\n", table[i].name,
					        pos ? "closed" : "open", sit, got, table[i].want[pos][sit]);
					failures++;
				}
			}

	/* A call without its screen in front: its volume, nothing else. */
	struct ui_lock_at away = {.closed = true, .call = true};
	CHECK_INT(ui_lock_key(&away, &(struct fw89_key){.type = FW89_KEY_PRESS,
	                                     .role = FW89_KEY_ROLE_VOLUME_UP}), P);
	CHECK_INT(ui_lock_key(&away, &(struct fw89_key){.type = FW89_KEY_PRESS,
	                                     .role = FW89_KEY_ROLE_CAMERA}), H);
	CHECK_INT(ui_lock_key(&away, &(struct fw89_key){.type = FW89_KEY_PRESS,
	                                     .role = FW89_KEY_ROLE_PLAY_PAUSE}), H);

	for (int idle = 0; idle < 2; idle++) {
		CHECK(!ui_lock_on_close(FW89_SLIDER_LOCK_NEVER, idle));
		CHECK_INT(ui_lock_on_close(FW89_SLIDER_LOCK_ON_IDLE_SCREEN, idle), idle);
		CHECK(ui_lock_on_close(FW89_SLIDER_LOCK_ALWAYS, idle));
	}
	return check_result("test_lock");
}
