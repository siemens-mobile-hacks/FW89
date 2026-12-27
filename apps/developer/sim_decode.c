/* SPDX-License-Identifier: MIT */
#include "sim_decode.h"

#include <stdio.h>
#include <string.h>

void sim_digits(const uint8_t *bcd, unsigned bytes, unsigned skip, char *out, size_t size) {
	size_t n = 0;

	for (unsigned k = skip; k < 2 * bytes && n + 1 < size; k++) {
		unsigned digit = bcd[k / 2] >> (k % 2 ? 4 : 0) & 15;

		if (digit > 9)
			break;
		out[n++] = (char)('0' + digit);
	}
	out[n] = '\0';
}

static size_t utf8(unsigned c, char *out) {
	if (c < 0x80) {
		out[0] = (char)c;
		return 1;
	}
	if (c < 0x800) {
		out[0] = (char)(0xC0 | c >> 6);
		out[1] = (char)(0x80 | (c & 0x3F));
		return 2;
	}
	out[0] = (char)(0xE0 | c >> 12);
	out[1] = (char)(0x80 | (c >> 6 & 0x3F));
	out[2] = (char)(0x80 | (c & 0x3F));
	return 3;
}

/* GSM 03.38's default alphabet where it isn't ASCII. */
static unsigned letter(uint8_t c) {
	static const uint16_t low[32] = {'@', 0xA3, '$', 0xA5, 0xE8, 0xE9, 0xF9, 0xEC, 0xF2, 0xC7, ' ',
	        0xD8, 0xF8, ' ', 0xC5, 0xE5, 0x394, '_', 0x3A6, 0x393, 0x39B, 0x3A9, 0x3A0, 0x3A8,
	        0x3A3, 0x398, 0x39E, ' ', 0xC6, 0xE6, 0xDF, 0xC9};
	static const uint8_t brackets[] = {0xC4, 0xD6, 0xD1, 0xDC, 0xA7, 0xBF};
	static const uint8_t braces[] = {0xE4, 0xF6, 0xF1, 0xFC, 0xE0};

	if (c < 32)
		return low[c];
	if (c == 0x24)
		return 0xA4;
	if (c == 0x40)
		return 0xA1;
	if (c >= 0x5B && c <= 0x60)
		return brackets[c - 0x5B];
	if (c >= 0x7B && c <= 0x7F)
		return braces[c - 0x7B];
	return c;
}

void sim_name(const uint8_t *field, unsigned bytes, char *out, size_t size) {
	size_t n = 0;
	bool ucs2 = bytes && field[0] == 0x80;

	for (unsigned k = ucs2; k + ucs2 < bytes && n + 4 <= size; k += 1 + ucs2) {
		unsigned c = ucs2 ? (unsigned)(field[k] << 8 | field[k + 1]) : field[k];

		if (ucs2 ? c == 0xFFFF : c >= 0x80)
			break;
		n += utf8(ucs2 ? c : letter((uint8_t)c), out + n);
	}
	if (size)
		out[n] = '\0';
}

bool sim_network(const uint8_t plmn[3], char out[8]) {
	unsigned d[6] = {
	        plmn[0] & 15, plmn[0] >> 4, plmn[1] & 15, plmn[2] & 15, plmn[2] >> 4, plmn[1] >> 4};

	for (unsigned k = 0; k < 5; k++)
		if (d[k] > 9)
			return false;
	for (unsigned k = 0; k < 5; k++)
		out[k + (k > 2)] = (char)('0' + d[k]);
	out[3] = '-';
	out[6] = (char)(d[5] <= 9 ? '0' + d[5] : 0);
	out[7] = 0;
	return true;
}

bool sim_home(const char *imsi, unsigned mnc_digits, char out[8]) {
	if (strlen(imsi) < 6)
		return false;
	snprintf(out, 8, "%.3s-%.*s", imsi, mnc_digits == 3 ? 3 : 2, imsi + 3);
	return true;
}

bool sim_atr_read(const uint8_t *atr, unsigned len, struct sim_atr_facts *out) {
	static const uint16_t F[16] = {
	        372, 372, 558, 744, 1116, 1488, 1860, 0, 0, 512, 768, 1024, 1536, 2048};
	static const uint8_t D[16] = {0, 1, 2, 4, 8, 16, 32, 64, 12, 20};
	unsigned at = 2, y, last = 0;
	bool checked = false;

	*out = (struct sim_atr_facts){.f = 372, .d = 1};
	if (len < 2 || (atr[0] != 0x3B && atr[0] != 0x3F))
		return false;
	out->inverse = atr[0] == 0x3F;
	y = atr[1] >> 4;
	for (unsigned group = 1; y; group++) {
		if (y & 1) {
			if (at >= len)
				return true;
			if (group == 1 && F[atr[at] >> 4] && D[atr[at] & 15]) {
				out->f = F[atr[at] >> 4];
				out->d = D[atr[at] & 15];
			} else if (group > 2 && last == 15) {
				out->classes = atr[at] & 7;
			}
			at++;
		}
		at += (y >> 1 & 1) + (y >> 2 & 1);
		if (!(y & 8))
			break;
		if (at >= len)
			return true;
		last = atr[at] & 15;
		out->protocols |= (uint16_t)(1u << last);
		checked = checked || last != 0;
		y = atr[at++] >> 4;
	}
	if (!(out->protocols & 0x7FFF))
		out->protocols |= 1;
	out->whole = at + (atr[1] & 15) + checked <= len;
	return true;
}

unsigned sim_service(const struct fw89_sim_info *i, unsigned n) {
	return (n - 1) / 4 < i->have[FW89_SIM_SERVICES]
	               ? i->services[(n - 1) / 4] >> (n - 1) % 4 * 2 & 3
	               : 0;
}

const char *sim_command(uint8_t ins) {
	static const struct {
		uint8_t ins;
		char name[18];
	} names[] = {{0xA4, "SELECT"}, {0xF2, "STATUS"}, {0xC0, "GET RESPONSE"}, {0xB0, "READ BINARY"},
	        {0xB2, "READ RECORD"}, {0xD6, "UPDATE BINARY"}, {0xDC, "UPDATE RECORD"}, {0xA2, "SEEK"},
	        {0x32, "INCREASE"}, {0x20, "VERIFY CHV"}, {0x24, "CHANGE CHV"}, {0x26, "DISABLE CHV"},
	        {0x28, "ENABLE CHV"}, {0x2C, "UNBLOCK CHV"}, {0x04, "INVALIDATE"},
	        {0x44, "REHABILITATE"}, {0x88, "RUN GSM"}, {0xFA, "SLEEP"}, {0x10, "TERMINAL PROFILE"},
	        {0x12, "FETCH"}, {0x14, "TERMINAL RESPONSE"}, {0xC2, "ENVELOPE"}};

	for (unsigned k = 0; k < sizeof(names) / sizeof(names[0]); k++)
		if (names[k].ins == ins)
			return names[k].name;
	return NULL;
}

const char *sim_file(uint16_t file) {
	static const struct {
		uint16_t file;
		char name[10];
	} names[] = {{0x3F00, "MF"}, {0x7F20, "DF GSM"}, {0x7F21, "DF 1800"}, {0x7F10, "TELECOM"},
	        {0x2FE2, "ICCID"}, {0x2F00, "DIR"}, {0x2F05, "ELP"}, {0x6F05, "LP"}, {0x6F07, "IMSI"},
	        {0x6F20, "Kc"}, {0x6F30, "PLMNsel"}, {0x6F31, "HPLMN"}, {0x6F37, "ACMmax"},
	        {0x6F38, "SST"}, {0x6F39, "ACM"}, {0x6F3A, "ADN"}, {0x6F3B, "FDN"}, {0x6F3C, "SMS"},
	        {0x6F3E, "GID1"}, {0x6F3F, "GID2"}, {0x6F40, "MSISDN"}, {0x6F42, "SMSP"},
	        {0x6F43, "SMSS"}, {0x6F45, "CBMI"}, {0x6F46, "SPN"}, {0x6F4A, "EXT1"}, {0x6F4B, "EXT2"},
	        {0x6F4D, "BDN"}, {0x6F50, "CBMIR"}, {0x6F52, "KcGPRS"}, {0x6F53, "LOCIGPRS"},
	        {0x6F60, "PLMNwAcT"}, {0x6F61, "OPLMNwAcT"}, {0x6F62, "HPLMNwAcT"}, {0x6F74, "BCCH"},
	        {0x6F78, "ACC"}, {0x6F7B, "FPLMN"}, {0x6F7E, "LOCI"}, {0x6FAD, "AD"}, {0x6FAE, "Phase"},
	        {0x6FB7, "ECC"}, {0x6FC5, "PNN"}, {0x6FC6, "OPL"}, {0x6FC7, "MBDN"}, {0x6FC9, "MBI"},
	        {0x6FCA, "MWIS"}, {0x6FCB, "CFIS"}, {0x6FCD, "SPDI"}};

	for (unsigned k = 0; k < sizeof(names) / sizeof(names[0]); k++)
		if (names[k].file == file)
			return names[k].name;
	return NULL;
}

const char *sim_word(uint16_t sw) {
	switch (sw) {
		case 0x9240:
			return "developer.sim_sw_memory";
		case 0x9400:
			return "developer.sim_sw_no_ef";
		case 0x9402:
			return "developer.sim_sw_range";
		case 0x9404:
			return "developer.sim_sw_no_file";
		case 0x9408:
			return "developer.sim_sw_kind";
		case 0x9802:
			return "developer.sim_sw_no_code";
		case 0x9804:
			return "developer.sim_sw_access";
		case 0x9808:
			return "developer.sim_sw_code_state";
		case 0x9810:
			return "developer.sim_sw_invalid";
		case 0x9840:
			return "developer.sim_sw_blocked";
		case 0x9850:
			return "developer.sim_sw_limit";
	}
	switch (sw >> 8) {
		case 0x67:
			return "developer.sim_sw_length";
		case 0x6B:
			return "developer.sim_sw_parameter";
		case 0x6D:
			return "developer.sim_sw_command";
		case 0x6E:
			return "developer.sim_sw_class";
		case 0x6F:
			return "developer.sim_sw_technical";
		case 0x93:
			return "developer.sim_sw_busy";
	}
	return NULL;
}

static bool no_tries(uint8_t code) {
	return (code & 0x80) != 0 && (code & 15) == 0;
}

enum sim_state sim_state(const struct fw89_sim_info *i) {
	if (i->up) {
		if (i->directory && no_tries(i->codes[0]))
			return no_tries(i->codes[1]) ? SIM_DEAD : SIM_BLOCKED;
		return i->pin_open || !i->directory ? SIM_WORKS : SIM_ASKS_PIN;
	}
	if (i->lost_s > i->back_s)
		return SIM_LOST;
	switch (i->start) {
		case FW89_SIM_NOT_STARTED:
		case FW89_SIM_STARTED:
			return SIM_NOT_STARTED;
		case FW89_SIM_NO_ANSWER:
			return i->supply_failed ? SIM_NO_SUPPLY : i->line_low ? SIM_LINE_LOW : SIM_NO_CARD;
		case FW89_SIM_SPEED_REFUSED:
			return SIM_REFUSED_SPEED;
		default:
			return SIM_GARBLED;
	}
}

/* A command not repaired after at_s. */
static bool failed_since(const struct fw89_sim_info *i, uint32_t at_s) {
	for (unsigned k = 0; k < FW89_SIM_FAILURES; k++) {
		const struct fw89_sim_failure *f = &i->last[k];
		if ((f->fault == FW89_SIM_FAULT_TIMEOUT || f->fault == FW89_SIM_FAULT_LINE) && !f->repaired &&
		        f->at_s > at_s)
			return true;
	}
	return false;
}

enum sim_line sim_line(const struct fw89_sim_info *i) {
	if (!i->commands)
		return SIM_LINE_UNUSED;
	if (i->lost && i->back_s >= i->lost_s && !failed_since(i, i->back_s))
		return SIM_LINE_BACK;
	if (i->failed > i->repaired)
		return SIM_LINE_FAILED;
	if (i->failed)
		return SIM_LINE_REPAIRED;
	if (i->troubles)
		return SIM_LINE_FAULTS;
	return i->parity || i->overruns || i->memory_retries ? SIM_LINE_RESENT : SIM_LINE_CLEAN;
}
