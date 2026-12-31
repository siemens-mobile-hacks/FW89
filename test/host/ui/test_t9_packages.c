/* SPDX-License-Identifier: MIT */
#include <fw89/system/t9.h>
#include <assert.h>
#include <string.h>

#include <fw89/settings.h>
#include <fw89/system/store.h>

#include "ui/t9.h"
#include "t9_dictionary.h"
#include "t9en.inc"
#include "t9ru.inc"

int fw89_system_setting_get(enum fw89_system_setting id, int32_t *value) {
	(void)id, (void)value;
	return -1;
}

static const struct fw89_store_pin *pins[2];

int fw89_store_pin(const struct fw89_store_pin *pin) {
	bool ru = !strcmp(pin->library, "t9ru");
	assert(ru || !strcmp(pin->library, "t9en"));
	assert(!pins[ru] && pin->count == 1);
	assert(!strcmp(pin->names[0], ru ? "t9ru_v3" : "t9en_v3"));
	assert(!strcmp(pin->fallback, ru ? "t9ru_v2" : "t9en_v2"));
	pins[ru] = pin;
	return 0;
}

static void install(bool ru) {
	*pins[ru]->addrs = (void *)(ru ? &t9ru_v3 : &t9en_v3);
	pins[ru]->changed(true);
}

static void check(bool en, bool ru) {
	struct t9_choices c;
	assert(t9_available(false) == en && t9_available(true) == ru);
	t9_lookup("4663", false, &c);
	assert(en ? c.exact && !strcmp(c.word[0], "home") : !c.count);
	t9_lookup("664237", true, &c);
	assert(ru ? c.exact && !strcmp(c.word[0], "привет") : !c.count);
	t9_next("hello", false, &c);
	assert(en ? c.count && !strcmp(c.word[0], "how") : !c.count);
	t9_next("привет", true, &c);
	assert(ru ? c.count && !strcmp(c.word[0], "как") : !c.count);
}

/* A v2 package with just "home" in bucket 4663. Five zero length bits, then
   keypad positions 1, 2, 0, 1. No personal words may mask the result. */
static void old_package(void) {
	static const uint32_t base[475] = {0};
	static const uint16_t start[1900] = {[1899] = 13};
	static const uint8_t bits[] = {0x20, 0x09, 0, 0};
	struct t9_dictionary old = t9en_v3;
	old.words = (struct t9_index){base, start, bits};
	pins[0]->addrs[0] = NULL;
	pins[0]->addrs[1] = &old;
	pins[0]->changed(true);
	struct t9_choices c;
	t9_lookup("4663", false, &c);
	assert(c.count == 1 && c.exact == 1 && !strcmp(c.word[0], "home"));
	pins[0]->changed(false);
	pins[0]->addrs[1] = NULL;
}

int main(void) {
	t9_start();
	assert(!fw89_t9_delete(NULL));
	old_package();
	assert(!fw89_t9_dictionary_add_word("home"));
	check(false, false);
	struct t9_dictionary damaged = t9en_v3;
	*pins[0]->addrs = &damaged;
	damaged.width[2] = 32;
	pins[0]->changed(true);
	check(false, false);
	damaged = t9en_v3;
	damaged.alphabet[0] = 0xffff;
	pins[0]->changed(true);
	check(false, false);
	install(false);
	check(true, false);
	install(true);
	check(true, true);
	pins[0]->changed(false);
	check(false, true);
	pins[1]->changed(false);
	check(false, false);
	install(true);
	install(false);
	check(true, true);
	assert(!fw89_t9_delete(NULL));
	return 0;
}
