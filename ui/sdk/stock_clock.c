/* SPDX-License-Identifier: MIT */
#include "stock_clock.h"

#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>

#include <zones/zones.h>

#define DEFAULT_TIME 43200 /* the stock's, with the alarm off: nobody set it */
#define BY_HAND      0x56
#define QUARTERS_MIN (-48)
#define QUARTERS_MAX 56

/* "000025:T:NAME=VALUE" */
static const char *value_of(const char *text, const char *name) {
	size_t len = strlen(name);
	for (const char *p = text; (p = strstr(p, name)); p += len)
		if (p - text >= 3 && !strncmp(p - 3, ":T:", 3) && p[len] == '=')
			return p + len + 1;
	return NULL;
}

static bool number(const char *text, const char *name, long lo, long hi, long *out) {
	const char *v = value_of(text, name);
	char *end;
	if (!v || *v < '0' || *v > '9')
		return false;
	*out = strtol(v, &end, 10);
	return (!*end || *end == '\r' || *end == '\n') && *out >= lo && *out <= hi;
}

bool stock_alarm_parse(const char *text, struct stock_alarm *out) {
	long active, time, snooze, again;
	const char *days = value_of(text, "days_in_use");
	if (!days || !number(text, "alarm_active", 0, 1, &active) ||
	        !number(text, "alarm_time", 0, 86399, &time))
		return false;
	*out = (struct stock_alarm){.alarm = {.minute = (uint16_t)(time / 60), .on = active != 0}};
	for (int i = 0; i < 7; i++) {
		if (days[i] != '0' && days[i] != '1')
			return false;
		out->alarm.days |= (uint8_t)((days[i] - '0') << i);
	}
	if (!active && time == DEFAULT_TIME)
		return false;
	if (number(text, "snooze_time", 60, 3600, &snooze))
		out->snooze = (int)(snooze / 60);
	out->auto_snooze = number(text, "auto_snooze", 0, 1, &again) && again;
	return true;
}

bool stock_alarm_read(const char *path, struct stock_alarm *out) {
	char text[512];
	int fd = open(path, O_RDONLY);
	if (fd < 0)
		return false;
	ssize_t n = read(fd, text, sizeof(text) - 1);
	close(fd);
	if (n <= 0)
		return false;
	text[n] = 0;
	return stock_alarm_parse(text, out);
}

/* Fact 23's regions with summer time whose rule is one place's; the others' rules are nobody's
   today. */
static const struct {
	uint8_t stock;
	const char *id;
} places[] = {{4, "anchorage"}, {6, "los_angeles"}, {8, "denver"}, {11, "chicago"},
        {12, "mexico_city"}, {14, "new_york"}, {15, "new_york"}, {16, "new_york"}, {21, "santiago"},
        {22, "halifax"}, {24, "sao_paulo"}, {25, "nuuk"}, {27, "st_johns"}, {30, "azores"},
        {32, "london"}, {35, "berlin"}, {38, "jerusalem"}, {39, "athens"}, {40, "beirut"},
        {43, "cairo"}, {45, "moscow"}, {67, "adelaide"}, {69, "sydney"}, {70, "sydney"},
        {73, "lord_howe"}, {78, "auckland"}, {81, "chatham"}};

/* The standard offsets of all of them, each with its last region. */
static const struct {
	uint8_t last;
	int16_t min;
} offsets[] = {{0, -660}, {2, -600}, {3, -570}, {5, -540}, {7, -480}, {9, -420}, {13, -360},
        {17, -300}, {23, -240}, {26, -180}, {28, -210}, {29, -120}, {31, -60}, {33, 0}, {36, 60},
        {44, 120}, {47, 180}, {49, 210}, {52, 240}, {53, 270}, {56, 300}, {57, 330}, {58, 345},
        {60, 360}, {61, 390}, {63, 420}, {65, 480}, {66, 540}, {68, 570}, {72, 600}, {74, 630},
        {76, 660}, {77, 690}, {80, 720}, {82, 765}, {84, 780}, {85, 840}};

bool stock_zone(unsigned region, int quarters, struct ui_zone *out) {
	*out = (struct ui_zone){0};
	if (!region)
		return false;
	if (region == BY_HAND) {
		if (quarters < QUARTERS_MIN || quarters > QUARTERS_MAX)
			return false;
		out->min = (int16_t)(quarters * 15);
		return true;
	}
	for (unsigned i = 0; i < sizeof(places) / sizeof(places[0]); i++)
		if (places[i].stock == region)
			for (unsigned r = 1; r <= zones_count(); r++)
				if (!strcmp(zones_id(r), places[i].id)) {
					out->region = (uint8_t)r;
					return true;
				}
	/* Above BY_HAND the stock takes GMT. */
	for (unsigned i = 0; region < BY_HAND && i < sizeof(offsets) / sizeof(offsets[0]); i++)
		if (region <= offsets[i].last) {
			out->min = offsets[i].min;
			break;
		}
	return true;
}
