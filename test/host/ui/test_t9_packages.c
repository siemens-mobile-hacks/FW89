/* SPDX-License-Identifier: MIT */
#include <assert.h>
#include <string.h>

#include <fw89/settings.h>
#include <fw89/system/store.h>

#include "ui/t9.h"
#include "t9_dictionary.h"
#include "t9en.inc"
#include "t9ru.inc"

int fw89_sys_get(int id, int32_t *value) {
	(void)id, (void)value;
	return -1;
}

static const struct fw89_store_pin *pins[2];

int fw89_store_pin(const struct fw89_store_pin *pin) {
	bool ru = !strcmp(pin->library, "t9ru");
	assert(ru || !strcmp(pin->library, "t9en"));
	assert(!pins[ru] && pin->count == 1);
	assert(!strcmp(pin->names[0], ru ? "t9ru_v1" : "t9en_v1"));
	pins[ru] = pin;
	return 0;
}

static void install(bool ru) {
	*pins[ru]->addrs = (void *)(ru ? &t9ru_v1 : &t9en_v1);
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

int main(void) {
	t9_start();
	assert(!fw89_t9_delete(NULL));
	assert(!fw89_t9_add("home"));
	check(false, false);
	struct t9_dictionary damaged = t9en_v1;
	*pins[0]->addrs = &damaged;
	damaged.width[2] = 32;
	pins[0]->changed(true);
	check(false, false);
	damaged = t9en_v1;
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
