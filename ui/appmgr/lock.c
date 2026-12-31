/* SPDX-License-Identifier: MIT */
#include <fw89/settings.h>

#include "ui/lock.h"

enum ui_lock_act ui_lock_key(const struct ui_lock_at *at, const struct fw89_key *k) {
	bool press = k->type == FW89_KEY_PRESS;
	bool volume = k->role == FW89_KEY_ROLE_VOLUME_UP || k->role == FW89_KEY_ROLE_VOLUME_DOWN;

	if (at->alarm)
		return UI_LOCK_PASS;
	if (k->role == FW89_KEY_ROLE_END && k->type == FW89_KEY_LONG_PRESS)
		return UI_LOCK_DROP;
	/* What a key is set to (ui/keys.h) comes after the call's keys: only those may pass. */
	if (at->call_screen || (at->call && volume))
		return UI_LOCK_PASS;
	if (k->code == FW89_KEY_CODE_HASH) {
		if (k->type == FW89_KEY_LONG_PRESS)
			return UI_LOCK_OPEN;
		return press ? at->closed ? UI_LOCK_HINT : UI_LOCK_HOLD : UI_LOCK_DROP;
	}
	if (!press)
		return UI_LOCK_DROP;
	if (at->closed && k->role == FW89_KEY_ROLE_END)
		return UI_LOCK_ASK;
	if (at->closed && at->asking) {
		if (k->role == FW89_KEY_ROLE_SOFT_LEFT)
			return UI_LOCK_OPEN;
		if (k->role == FW89_KEY_ROLE_SOFT_RIGHT || k->role == FW89_KEY_ROLE_CENTER)
			return UI_LOCK_STAY;
	}
	return UI_LOCK_HINT;
}

bool ui_lock_on_close(int32_t setting, bool idle) {
	return setting == FW89_SLIDER_LOCK_ALWAYS || (setting == FW89_SLIDER_LOCK_ON_IDLE_SCREEN && idle);
}
