/* SPDX-License-Identifier: MIT */
/* The SIM cards that Developer → SIM card shows in test/ui/developer.walk: "phone card NAME". The
 * numbers are the test network's (001-01). */
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <fw89/system/sim.h>

void runner_note(const char *text);
bool phone_command(int argc, char *argv[]);
int __wrap_fw89_sim_info(struct fw89_sim_info *out);
int __wrap_fw89_sim_read(bool all);

static struct fw89_sim_info now;
static int refused;

static void line(void) {
	now = (struct fw89_sim_info){.now_s = 7200, .start = FW89_SIM_STARTED, .attempts = 1, .starts = 1,
	        .atr = {0x3B, 0x9F, 0x95, 0x80, 0x1F, 0xC3, 0x80, 0x31, 0xE0, 0x73, 0xFE, 0x21, 0x13, 0x57, 0x4A,
	                0x33, 0x0E, 0x05, 0x33, 0x34, 0x00, 0x6C},
	        .atr_len = 22, .pps = true, .etu = 64, .first_byte_us = 3870, .up = true, .seen = true,
	        .commands = 412, .sent = 2466, .received = 9310, .answered = 412, .answer_us = 412 * 21300ull,
	        .slowest_us = 184000, .slowest_ins = 0xDC, .slowest_file = 0x6F3C, .nulls = 37, .clock_stops = 58,
	        .contacts_valid = -1, .barred_valid = -1, .usim = -1};
}

static void directory(uint8_t pin, uint8_t puk) {
	now.directory = true;
	now.characteristics = 0x0D;
	now.codes[0] = pin, now.codes[1] = puk, now.codes[2] = 0x83, now.codes[3] = 0x8A;
}

static void files(void) {
	static const uint8_t iccid[10] = {0x98, 0x10, 0x10, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0xF2};
	static const uint8_t imsi[9] = {8, 0x09, 0x10, 0x10, 0x00, 0x00, 0x00, 0x00, 0x10};
	static const uint8_t name[17] = "\1Test network";
	static const uint8_t networks[9] = {0x00, 0xF1, 0x10, 0x00, 0xF1, 0x20, 0x99, 0x89, 0x99};

	memset(now.preferred, 0xFF, sizeof(now.preferred));
	memset(now.forbidden, 0xFF, sizeof(now.forbidden));
	memcpy(now.iccid, iccid, 10), now.have[FW89_SIM_ICCID] = 10;
	memcpy(now.imsi, imsi, 9), now.have[FW89_SIM_IMSI] = 9;
	memcpy(now.operator_name, name, 17), now.have[FW89_SIM_OPERATOR] = 13;
	memcpy(now.preferred, networks, 9), now.have[FW89_SIM_PREFERRED] = 96;
	memcpy(now.forbidden, "\x00\xF1\x30", 3), now.have[FW89_SIM_FORBIDDEN] = 12;
	memcpy(now.services, "\xFF\x3F\xFF\xFF\x3F\x00\x3C\x03\x3C\x0C", 10), now.have[FW89_SIM_SERVICES] = 10;
	memcpy(now.languages, "\1\0\xFF\xFF", 4), now.have[FW89_SIM_LANGUAGES] = 4;
	now.phase = 3, now.have[FW89_SIM_PHASE] = 1;
	now.admin[3] = 2, now.have[FW89_SIM_ADMIN] = 4;
	memcpy(now.location, "\x00\xF1\x10\x00\x07\xFF\x00", 7), now.have[FW89_SIM_LOCATION] = 7;
	memcpy(now.routing, "\x00\xF1\x10\x00\x07\x01\x00", 7), now.have[FW89_SIM_ROUTING] = 7;
	now.search = 5, now.have[FW89_SIM_SEARCH] = 1;
	now.usim = 1, now.contacts_valid = 1, now.barred_valid = 0;
	now.lists[FW89_SIM_CONTACTS] = (struct fw89_sim_list_use){.places = 250, .read = 250, .used = 87};
	now.lists[FW89_SIM_SMS] = (struct fw89_sim_list_use){.places = 30, .read = 30, .used = 12, .unread = 2};
	now.lists[FW89_SIM_OWN] = (struct fw89_sim_list_use){.places = 4, .read = 4, .used = 1};
	now.lists[FW89_SIM_SERVICE] = (struct fw89_sim_list_use){.absent = true};
	now.lists[FW89_SIM_FIXED] = (struct fw89_sim_list_use){.places = 10, .read = 10, .used = 0};
	now.pin_open = true, now.registered = true, now.read_s = 5400;
	now.toolkit_commands = 2, now.toolkit_messages = 1;
	now.answers[0] = (struct fw89_sim_answer){.sw = 0x9404, .file = 0x6F60, .count = 2, .ins = 0xA4};
}

static void trouble(bool repaired) {
	now.failed = 3, now.repaired = 3, now.timeouts = 3, now.resets_timeout = 3, now.starts = 4;
	now.parity = 5, now.failures = 3;
	for (unsigned i = 0; i < 3; i++)
		now.last[i] = (struct fw89_sim_failure){.at_s = 6900 - 1800 * i, .file = i ? 0x6F3C : 0x6F7E,
		        .fault = FW89_SIM_FAULT_TIMEOUT, .ins = i ? 0xB2 : 0xD6, .repaired = 1};
	if (repaired)
		return;
	now.up = false, now.start = FW89_SIM_NO_ANSWER, now.pin_open = false;
	now.atr_len = 0, now.first_byte_us = 0, now.attempts = 3, now.failed_starts = 3;
	now.failed = 4, now.timeouts = 4, now.resets_timeout = 4, now.failures = 5;
	now.lost = 1, now.lost_s = 6950;
	memmove(now.last + 2, now.last, 3 * sizeof(now.last[0]));
	now.last[0] = (struct fw89_sim_failure){
	        .at_s = 6951, .fault = FW89_SIM_FAULT_START, .state = FW89_SIM_NO_ANSWER};
	now.last[1] = (struct fw89_sim_failure){
	        .at_s = 6950, .fault = FW89_SIM_FAULT_TIMEOUT, .ins = 0xF2, .file = 0x7F20};
}

bool phone_command(int argc, char *argv[]) {
	const char *name = argc == 3 && !strcmp(argv[1], "card") ? argv[2] : "";

	refused = 0;
	line();
	if (!strcmp(name, "ok")) {
		directory(0x83, 0x8A), files();
	} else if (!strcmp(name, "reading")) {
		directory(0x83, 0x8A), files(), now.reading = true;
		now.lists[FW89_SIM_CONTACTS] = (struct fw89_sim_list_use){.places = 250, .read = 41, .used = 30};
	} else if (!strcmp(name, "errors")) {
		directory(0x83, 0x8A), files(), trouble(true);
	} else if (!strcmp(name, "lost")) {
		directory(0x83, 0x8A), files(), trouble(false);
		refused = -ENXIO;
	} else if (!strcmp(name, "pin") || !strcmp(name, "blocked")) {
		directory(*name == 'b' ? 0x80 : 0x82, *name == 'b' ? 0x87 : 0x8A), files();
		memset(now.lists, 0, sizeof(now.lists));
		for (unsigned i = 0; i < FW89_SIM_ITEMS; i++)
			if (i != FW89_SIM_ICCID && i != FW89_SIM_PHASE && i != FW89_SIM_OPERATOR && i != FW89_SIM_ADMIN)
				now.have[i] = 0;
		now.pin_open = now.registered = false, now.pin_asked = true, now.contacts_valid = -1;
		now.commands = now.answered = 19, now.answer_us = 19 * 18100, now.sent = 112, now.received = 301;
	} else if (!strcmp(name, "off")) {
		directory(0x83, 0x8A), files();
		now.up = now.pin_open = now.registered = false, now.gsm_off = true;
		refused = -ENETDOWN;
	} else if (!strcmp(name, "none")) {
		now = (struct fw89_sim_info){.now_s = 7200, .start = FW89_SIM_NO_ANSWER, .attempts = 3, .starts = 9,
		        .failed_starts = 27, .failures = 1, .contacts_valid = -1, .barred_valid = -1, .usim = -1};
		now.last[0] = (struct fw89_sim_failure){
		        .at_s = 2, .fault = FW89_SIM_FAULT_START, .state = FW89_SIM_NO_ANSWER};
		refused = -ENXIO;
	} else if (!strcmp(name, "garbled")) {
		now = (struct fw89_sim_info){.now_s = 7200, .start = FW89_SIM_BAD_ANSWER, .attempts = 3, .starts = 2,
		        .failed_starts = 6, .failures = 1, .atr = {0x23, 0x01, 0xFF}, .atr_len = 3,
		        .first_byte_us = 1240, .parity = 11, .contacts_valid = -1, .barred_valid = -1, .usim = -1};
		now.last[0] = (struct fw89_sim_failure){
		        .at_s = 2, .fault = FW89_SIM_FAULT_START, .state = FW89_SIM_BAD_ANSWER};
		refused = -ENXIO;
	} else {
		return false;
	}
	return true;
}

int __wrap_fw89_sim_info(struct fw89_sim_info *out) {
	*out = now;
	return 0;
}

int __wrap_fw89_sim_read(bool all) {
	runner_note(refused ? "sim read refused" : all ? "sim read" : "sim read rest");
	return refused;
}
