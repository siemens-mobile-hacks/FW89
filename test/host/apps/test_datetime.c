/* SPDX-License-Identifier: MIT */
/* Settings' date and time editors (apps/settings/datetime.c): a date typed while the clock is in a
 * short month, and values that are refused. */
#include <fw89/system/clock.h>
#include <fw89/clock.h>
#include "sdk_stand_in_edit.h"

#include "datetime.c"

static struct fw89_date_time clock_now;
static bool automatic; /* the time comes from the network */

void fw89_clock_get(struct fw89_date_time *t) {
	*t = clock_now;
}
int fw89_clock_set(const struct fw89_date_time *t) {
	clock_now = *t;
	return 0;
}
int fw89_format_current_time(char *buf, size_t len) {
	snprintf(buf, len, "-");
	return 0;
}
unsigned fw89_time_region_at(unsigned n) {
	(void)n;
	return 0;
}
const char *fw89_time_region_city(unsigned region) {
	(void)region;
	return NULL;
}
int fw89_time_region_offset_minutes(unsigned region) {
	(void)region;
	return 0;
}
int32_t st_get(int id) {
	(void)id;
	return 0;
}
int st_set(int id, int32_t value) {
	if (id == FW89_SYSTEM_SETTING_AUTOMATIC_TIME)
		automatic = value;
	return 0;
}
int fw89_clock_sync_start(void) {
	return 0;
}
int fw89_clock_sync_result(void) {
	return 0;
}
void fw89_list_refresh_visible_rows(fw89_screen *s) {
	(void)s;
}
unsigned fw89_list_focused_row(fw89_screen *s) {
	(void)s;
	return 0;
}
void fw89_list_set_focused_row(fw89_screen *s, unsigned focus) {
	(void)s;
	(void)focus;
}
fw89_element fw89_screen_set_panel(fw89_screen *s, enum fw89_gap gap) {
	(void)s;
	(void)gap;
	return (fw89_element){0};
}
fw89_element fw89_panel_add_box(fw89_screen *s, fw89_element parent, uint32_t flags, enum fw89_gap gap) {
	(void)s;
	(void)flags;
	(void)gap;
	return parent;
}
fw89_element fw89_panel_add_text(
        fw89_screen *s, fw89_element parent, uint32_t flags, enum fw89_text_style style, enum fw89_color color, const char *text) {
	(void)s;
	(void)flags;
	(void)style;
	(void)color;
	(void)text;
	return parent;
}
fw89_element fw89_panel_add_icon(
        fw89_screen *s, fw89_element parent, uint32_t flags, uint16_t icon, enum fw89_icon_size size, enum fw89_color color) {
	(void)s;
	(void)flags;
	(void)icon;
	(void)size;
	(void)color;
	return parent;
}
void fw89_element_set_text(fw89_screen *s, fw89_element el, const char *text) {
	(void)s;
	(void)el;
	(void)text;
}
void fw89_element_set_color(fw89_screen *s, fw89_element el, enum fw89_color color) {
	(void)s;
	(void)el;
	(void)color;
}

/* Digits; '^' is Up, '>' Right, '<' Clear, '=' sets the clock. */
static void types(bool date, const char *keys) {
	clock_now = (struct fw89_date_time){.year = 2027, .month = 2, .day = 10, .hour = 12, .minute = 34};
	automatic = true;
	last_error[0] = 0;
	editor_push(&the_app, date);
	for (; *keys && the_app.top; keys++) {
		struct fw89_key k = {.type = FW89_KEY_PRESS};
		if (*keys >= '0' && *keys <= '9')
			k.code = (uint8_t)(FW89_KEY_CODE_0 + *keys - '0');
		else
			k.role = *keys == '^'   ? FW89_KEY_ROLE_UP
			         : *keys == '>' ? FW89_KEY_ROLE_RIGHT
			         : *keys == '<' ? FW89_KEY_ROLE_SOFT_RIGHT
			                        : FW89_KEY_ROLE_CENTER;
		editor_key(the_app.top, &k);
	}
}
static bool sets(const char *keys, int day, int mon, int year) {
	types(true, keys);
	return !the_app.top && !last_error[0] && !automatic && clock_now.day == day && clock_now.month == mon &&
	       clock_now.year == year;
}
static bool sets_time(const char *keys, int hour, int minute) {
	types(false, keys);
	return !the_app.top && !last_error[0] && !automatic && clock_now.hour == hour && clock_now.minute == minute;
}
/* An error, and the editor stays open with the clock as it was. */
static bool refuses(bool date, const char *keys) {
	types(date, keys);
	bool ok = the_app.top && last_error[0] && automatic && clock_now.day == 10 && clock_now.month == 2 &&
	          clock_now.year == 2027 && clock_now.hour == 12 && clock_now.minute == 34;
	if (the_app.top)
		fw89_screen_pop(the_app.top);
	return ok;
}

int main(void) {
	CHECK(sets("31032027=", 31, 3, 2027));
	CHECK(sets("3103=", 31, 3, 2027));
	CHECK(sets("29022028=", 29, 2, 2028));
	CHECK(sets("31^=", 31, 3, 2027));
	/* Two digits of a year are 20xx. */
	CHECK(sets("040228=", 4, 2, 2028));
	CHECK(sets(">>28>=", 10, 2, 2028));
	CHECK(sets(">>28^=", 10, 2, 2029));
	/* A day that the month doesn't have, and what is unfinished. */
	CHECK(refuses(true, "31="));
	CHECK(refuses(true, "31042027="));
	CHECK(refuses(true, "290227="));
	CHECK(refuses(true, "99"));
	CHECK(refuses(true, "0413"));
	CHECK(refuses(true, ">>1999"));
	CHECK(refuses(true, ">>202="));
	CHECK(refuses(true, ">>2>"));
	CHECK(refuses(true, "3="));
	CHECK(sets(">>202<<<=", 10, 2, 2027));
	CHECK(sets_time("0930=", 9, 30));
	CHECK(sets_time("23=", 23, 34));
	CHECK(refuses(false, "29"));
	CHECK(refuses(false, "0960"));
	CHECK(refuses(false, "9="));
	return failures != 0;
}
