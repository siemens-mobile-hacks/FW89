/* SPDX-License-Identifier: MIT */
/* apps/developer/sim_decode.c: numbers, names, networks, ATRs, services, status words, and the
 * judgement that Developer → SIM card begins with. */
#undef NDEBUG
#include <assert.h>
#include <string.h>

#include "sim_decode.h"

static void numbers(void) {
	static const uint8_t iccid[10] = {0x98, 0x10, 0x32, 0x54, 0x76, 0x98, 0x10, 0x32, 0x54, 0xF6};
	static const uint8_t imsi[9] = {8, 0x09, 0x10, 0x10, 0x32, 0x54, 0x76, 0x98, 0x10};
	char s[24], n[9];

	sim_digits(iccid, 10, 0, s, sizeof(s));
	assert(!strcmp(s, "8901234567890123456"));
	sim_digits(iccid, 10, 0, s, 5);
	assert(!strcmp(s, "8901"));
	sim_digits(imsi + 1, 8, 1, s, sizeof(s));
	assert(!strcmp(s, "001012345678901"));
	assert(sim_home(s, 2, n) && !strcmp(n, "001-01"));
	assert(sim_home(s, 3, n) && !strcmp(n, "001-012"));
	assert(sim_home(s, 0, n) && !strcmp(n, "001-01"));
	assert(!sim_home("00101", 2, n));

	sim_name((const uint8_t *)"Test\xFF\xFF", 6, s, sizeof(s));
	assert(!strcmp(s, "Test"));
	sim_name((const uint8_t *)"\x00\x5B{", 3, s, sizeof(s));
	assert(!strcmp(s, "@Ää"));
	sim_name((const uint8_t *)"\x80\x04\x1C\x04\x22\x00\x31\xFF\xFF", 9, s, sizeof(s));
	assert(!strcmp(s, "МТ1"));
	sim_name((const uint8_t *)"\x80\x04", 2, s, sizeof(s));
	assert(!s[0]);
	sim_name((const uint8_t *)"abcdefgh", 8, s, 6);
	assert(strlen(s) < 6);
}

static void network(void) {
	char n[8];

	assert(sim_network((const uint8_t[]){0x62, 0xF2, 0x10}, n) && !strcmp(n, "262-01"));
	assert(sim_network((const uint8_t[]){0x13, 0x00, 0x14}, n) && !strcmp(n, "310-410"));
	assert(!sim_network((const uint8_t[]){0xFF, 0xFF, 0xFF}, n));
}

static void atr(void) {
	static const uint8_t fast[] = {0x3B, 0x9F, 0x95, 0x80, 0x1F, 0xC3, 0x80, 0x31, 0xE0, 0x73, 0xFE,
	        0x21, 0x13, 0x57, 0x4A, 0x33, 0x0E, 0x05, 0x33, 0x34, 0x00, 0x6C};
	static const uint8_t plain[] = {0x3F, 0x02, 0x14, 0x50}, slow[] = {0x3B, 0x10, 0x94};
	static const uint8_t tck[] = {0x3B, 0x81, 0x01, 0x11, 0x90};
	struct sim_atr_facts a;

	assert(sim_atr_read(fast, sizeof(fast), &a) && a.whole && !a.inverse);
	assert(a.f == 512 && a.d == 16 && a.classes == 3 && (a.protocols & 1));
	assert(sim_atr_read(fast, sizeof(fast) - 1, &a) && !a.whole);
	assert(sim_atr_read(fast, 4, &a) && !a.whole);
	assert(sim_atr_read(plain, sizeof(plain), &a) && a.whole && a.inverse && a.f == 372 && a.d == 1);
	assert(a.protocols == 1 && !a.classes);
	assert(sim_atr_read(slow, sizeof(slow), &a) && a.whole && a.f == 512 && a.d == 8);
	/* T=1 has a check byte behind the historical ones. */
	assert(sim_atr_read(tck, 5, &a) && a.whole && a.protocols == 2);
	assert(sim_atr_read(tck, 4, &a) && !a.whole);
	assert(!sim_atr_read((const uint8_t[]){0x23, 0x01}, 2, &a) && !sim_atr_read(fast, 1, &a));
	/* Every byte any value, at every length: no read beyond. */
	uint8_t any[33];
	for (unsigned v = 0; v < 256; v++) {
		memset(any, (int)v, sizeof(any));
		any[0] = 0x3B;
		for (unsigned n = 0; n <= sizeof(any); n++)
			sim_atr_read(any, n, &a);
	}
}

static void words(void) {
	struct fw89_sim_info i = {.have = {[FW89_SIM_SERVICES] = 2}, .services = {0x1C, 0x03}};

	assert(sim_service(&i, 1) == 0 && sim_service(&i, 2) == 3 && sim_service(&i, 3) == 1);
	assert(sim_service(&i, 5) == 3 && sim_service(&i, 9) == 0);
	assert(!strcmp(sim_command(0xB2), "READ RECORD") && !sim_command(0x99));
	assert(!strcmp(sim_file(0x6F07), "IMSI") && !sim_file(0x1234));
	assert(!strcmp(sim_word(0x9404), "developer.sim_sw_no_file") && sim_word(0x6F42) && !sim_word(0x9000));
	assert(!strcmp(sim_word(0x9804), "developer.sim_sw_access"));
}

static void judgement(void) {
	struct fw89_sim_info i = {0};

	assert(sim_state(&i) == SIM_NOT_STARTED && sim_line(&i) == SIM_LINE_UNUSED);
	i.start = FW89_SIM_NO_ANSWER;
	assert(sim_state(&i) == SIM_NO_CARD);
	i.line_low = true;
	assert(sim_state(&i) == SIM_LINE_LOW);
	i.supply_failed = true;
	assert(sim_state(&i) == SIM_NO_SUPPLY);
	i = (struct fw89_sim_info){.start = FW89_SIM_BAD_ANSWER};
	assert(sim_state(&i) == SIM_GARBLED);
	i.start = FW89_SIM_SPEED_REFUSED;
	assert(sim_state(&i) == SIM_REFUSED_SPEED);

	i = (struct fw89_sim_info){.start = FW89_SIM_STARTED, .up = true, .commands = 9};
	/* The directory not read: nothing is known of a PIN, nor that no tries are left. */
	assert(sim_state(&i) == SIM_WORKS && sim_line(&i) == SIM_LINE_CLEAN);
	i.directory = true;
	memcpy(i.codes, "\x83\x8A\x83\x8A", 4);
	assert(sim_state(&i) == SIM_ASKS_PIN);
	i.pin_open = true;
	assert(sim_state(&i) == SIM_WORKS);
	i.codes[0] = 0x80;
	assert(sim_state(&i) == SIM_BLOCKED);
	i.codes[1] = 0x80;
	assert(sim_state(&i) == SIM_DEAD);
	i.codes[0] = 0x83;
	assert(sim_state(&i) == SIM_WORKS);

	i.parity = 1;
	assert(sim_line(&i) == SIM_LINE_RESENT);
	i.troubles = 1;
	assert(sim_line(&i) == SIM_LINE_FAULTS);
	i.failed = i.repaired = 3;
	assert(sim_line(&i) == SIM_LINE_REPAIRED);
	i.failed = 4;
	assert(sim_line(&i) == SIM_LINE_FAILED);
	/* Lost, then back; a failure since that nothing repaired is told first. */
	i.lost = 1, i.lost_s = 50, i.up = false, i.start = FW89_SIM_NO_ANSWER;
	assert(sim_state(&i) == SIM_LOST);
	i.back_s = 60, i.up = true, i.start = FW89_SIM_STARTED;
	assert(sim_state(&i) == SIM_WORKS && sim_line(&i) == SIM_LINE_BACK);
	i.failed = 5;
	i.last[0] = (struct fw89_sim_failure){.fault = FW89_SIM_FAULT_TIMEOUT, .at_s = 55};
	assert(sim_line(&i) == SIM_LINE_BACK);
	i.last[0].at_s = 70;
	assert(sim_line(&i) == SIM_LINE_FAILED);
	/* Switched off with GSM: not lost. */
	i.up = false;
	assert(sim_state(&i) == SIM_NOT_STARTED);
}

int main(void) {
	numbers();
	network();
	atr();
	words();
	judgement();
	return 0;
}
