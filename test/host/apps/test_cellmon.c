/* SPDX-License-Identifier: MIT */
/* The cell monitor's list (apps/cellmon/cellmon.c) as neighbour cells come and go. */
#include "sdk_stand_in_edit.h"

#include "cellmon.c"

static unsigned neighbours, refreshed;

int fw89_cell_get(struct fw89_cell *out) {
	*out = (struct fw89_cell){.neigh_n = (uint8_t)neighbours};
	return 0;
}
unsigned fw89_cell_rows(const struct fw89_cell *c) {
	return 16u + c->neigh_n;
}
bool fw89_cell_line(
        const struct fw89_cell *c, unsigned i, const char **label, char *value, size_t len) {
	if (i >= fw89_cell_rows(c))
		return false;
	*label = "line";
	snprintf(value, len, "%u", i);
	return true;
}
void fw89_list_refresh(fw89_screen *s) {
	(void)s;
	refreshed++;
}

int main(void) {
	CHECK(cellmon_create(&the_app) == 0 && the_app.top->rows == 16);
	fire_timers();
	CHECK(refreshed == 1 && the_app.top->rows == 16);
	neighbours = 3;
	fire_timers();
	CHECK(the_app.top->rows == 19);
	neighbours = 1;
	fire_timers();
	CHECK(the_app.top->rows == 17 && refreshed == 1);
	fire_timers();
	CHECK(refreshed == 2);
	fw89_screen_pop(the_app.top);
	return failures != 0;
}
