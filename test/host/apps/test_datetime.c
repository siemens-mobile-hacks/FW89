/* SPDX-License-Identifier: MIT */
/* Settings' date editor (apps/settings/datetime.c): a date typed while the clock is in a short
 * month. */
#include "sdk_stand_in_edit.h"

#include "datetime.c"

static struct fw89_datetime clock_now;

void fw89_now(struct fw89_datetime *t) {
	*t = clock_now;
}
int fw89_time_set(const struct fw89_datetime *t) {
	clock_now = *t;
	return 0;
}
void fw89_format_clock(char *buf, size_t len) {
	snprintf(buf, len, "-");
}
unsigned fw89_region_at(unsigned n) {
	(void)n;
	return 0;
}
const char *fw89_region_name(unsigned region) {
	(void)region;
	return NULL;
}
int fw89_region_offset(unsigned region) {
	(void)region;
	return 0;
}
int32_t st_get(int id) {
	(void)id;
	return 0;
}
int st_set(int id, int32_t value) {
	(void)id;
	(void)value;
	return 0;
}
int fw89_time_sync_start(void) {
	return 0;
}
int fw89_time_sync_result(void) {
	return 0;
}
void fw89_list_refresh(fw89_screen *s) {
	(void)s;
}
unsigned fw89_list_focus(fw89_screen *s) {
	(void)s;
	return 0;
}
void fw89_list_set_focus(fw89_screen *s, unsigned focus) {
	(void)s;
	(void)focus;
}
fw89_el fw89_panel(fw89_screen *s, int gap) {
	(void)s;
	(void)gap;
	return (fw89_el){0};
}
fw89_el fw89_el_box(fw89_screen *s, fw89_el parent, unsigned flags, int gap) {
	(void)s;
	(void)flags;
	(void)gap;
	return parent;
}
fw89_el fw89_el_text(
        fw89_screen *s, fw89_el parent, unsigned flags, int style, int color, const char *text) {
	(void)s;
	(void)flags;
	(void)style;
	(void)color;
	(void)text;
	return parent;
}
fw89_el fw89_el_icon(
        fw89_screen *s, fw89_el parent, unsigned flags, uint16_t icon, int size, int color) {
	(void)s;
	(void)flags;
	(void)icon;
	(void)size;
	(void)color;
	return parent;
}
void fw89_el_set_text(fw89_screen *s, fw89_el el, const char *text) {
	(void)s;
	(void)el;
	(void)text;
}
void fw89_el_set_color(fw89_screen *s, fw89_el el, int color) {
	(void)s;
	(void)el;
	(void)color;
}

/* Digits; '^' is Up, '=' sets the clock. */
static bool sets(const char *keys, int day, int mon, int year) {
	clock_now = (struct fw89_datetime){.year = 2027, .mon = 2, .mday = 10, .hour = 12};
	editor_push(&the_app, true);
	for (; *keys; keys++) {
		struct fw89_key k = {.type = FW89_KEY_PRESS};
		if (*keys >= '0' && *keys <= '9')
			k.code = (uint8_t)(FW89_KC_NUM0 + *keys - '0');
		else
			k.role = *keys == '^' ? FW89_ROLE_UP : FW89_ROLE_CENTER;
		editor_key(the_app.top, &k);
	}
	return !the_app.top && clock_now.mday == day && clock_now.mon == mon && clock_now.year == year;
}

int main(void) {
	CHECK(sets("31032027=", 31, 3, 2027));
	CHECK(sets("3103=", 31, 3, 2027));
	CHECK(sets("29022028=", 29, 2, 2028));
	/* A day that the month doesn't have becomes its last. */
	CHECK(sets("31=", 28, 2, 2027));
	CHECK(sets("31042027=", 30, 4, 2027));
	CHECK(sets("31^=", 31, 3, 2027));
	CHECK(sets("99=", 28, 2, 2027));
	return failures != 0;
}
