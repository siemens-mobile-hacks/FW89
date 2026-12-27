/* SPDX-License-Identifier: MIT */
/*
 * What the SIM card on the CX70 holds, for the log: the card's answer, its operator name, whether
 * it asks for a PIN and how many messages it keeps (3GPP TS 51.011). Reads only: no PIN is sent
 * and nothing is written. The serial number is logged masked.
 */
#include <errno.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <board.h>
#include <platform/sgold_sim.h>
#include <siegsm/sim.h>
#include <siegsm/sim_info.h>

#define MF       0x3F00u
#define DF_GSM   0x7F20u
#define DF_TELE  0x7F10u
#define EF_ICCID 0x2FE2u
#define EF_SPN   0x6F46u
#define EF_SMS   0x6F3Cu
#define EF_ADN   0x6F3Au

struct sim_file {
	unsigned size, record; /* bytes; record 0 for a transparent file */
	uint8_t chv1;          /* a DF's CHV1 status: bit 7 initialised, bits 3-0 tries left */
	bool chv1_off;
};

/* Written by the reading thread before state, read by the UI after it. */
static char shown[24];
static volatile int state = -1;
static pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER; /* of the two */
static bool busy;
static volatile bool looking;
static bool look_all;

int sgold_sim_name(char *buf, size_t len) {
	int now = state;
	snprintf(buf, len, "%s", now == 1 ? shown : "");
	return now;
}

static int sw(const uint8_t *resp, int n) {
	return n < 2 ? -1 : resp[n - 2] << 8 | resp[n - 1];
}

static bool select_file(unsigned id, struct sim_file *f) {
	const uint8_t cmd[] = {0xA0, 0xA4, 0, 0, 2, (uint8_t)(id >> 8), (uint8_t)id};
	uint8_t r[64];
	int n = sim_apdu(cmd, sizeof(cmd), r, sizeof(r)), s = sw(r, n);

	memset(f, 0, sizeof(*f));
	if (s < 0 || s >> 8 != 0x9F)
		return false;
	unsigned len = s & 0xFF;
	if (len > sizeof(r) - 2)
		len = sizeof(r) - 2;
	const uint8_t get[] = {0xA0, 0xC0, 0, 0, (uint8_t)len};
	n = sim_apdu(get, sizeof(get), r, sizeof(r));
	if (sw(r, n) != 0x9000)
		return false;
	n -= 2;
	if (n > 6 && r[6] == 4) {
		f->size = (unsigned)(r[2] << 8 | r[3]);
		f->record = n > 14 && r[13] != 0 ? r[14] : 0;
	} else if (n > 18) {
		f->chv1_off = (r[13] & 0x80) != 0;
		f->chv1 = r[18];
	}
	return true;
}

/* out takes len + 2 bytes: the status word follows the data. */
static int read_binary(uint8_t *out, unsigned len) {
	const uint8_t cmd[] = {0xA0, 0xB0, 0, 0, (uint8_t)len};
	int n = sim_apdu(cmd, sizeof(cmd), out, len + 2);
	return sw(out, n) == 0x9000 ? n - 2 : -1;
}

/* The records of the selected file whose first byte (status, or a name) is in use. */
static int used_records(const struct sim_file *f, bool status) {
	static uint8_t r[258];
	int used = 0;

	if (!f->record)
		return -1;
	for (unsigned i = 1; i <= f->size / f->record && i < 255; i++) {
		const uint8_t cmd[] = {0xA0, 0xB2, (uint8_t)i, 4, (uint8_t)f->record};
		int n = sim_apdu(cmd, sizeof(cmd), r, sizeof(r));
		if (sw(r, n) != 0x9000)
			return -1;
		used += status ? (r[0] & 1) != 0 : r[0] != 0xFF;
	}
	return used;
}

static void report(void) {
	struct sim_atr atr;
	struct sim_file f;
	uint8_t data[17 + 2]; /* and the status word */
	char id[21] = "?", name[17] = "?";

	if (sim_start(&atr) < 0) { /* card.c has logged why */
		state = 0;
		return;
	}
	if (select_file(MF, &f) && select_file(EF_ICCID, &f) && read_binary(data, 10) == 10) {
		for (unsigned i = 0; i < 10; i++) {
			id[2 * i] = (char)('0' + (data[i] & 15) % 10);
			id[2 * i + 1] = (char)('0' + (data[i] >> 4) % 10);
		}
		memset(id + 7, '*', 9);
	}
	bool gsm = select_file(MF, &f) && select_file(DF_GSM, &f);
	const char *pin = !gsm ? "?" : f.chv1_off ? "off" : (f.chv1 & 15) == 0 ? "blocked" : "asked";
	unsigned tries = f.chv1 & 15;
	if (gsm && select_file(EF_SPN, &f) && read_binary(data, 17) == 17) {
		unsigned n = 0;
		while (n < 16 && data[n + 1] >= 0x20 && data[n + 1] < 0x7F) {
			name[n] = (char)data[n + 1];
			n++;
		}
		name[n] = 0;
	}
	snprintf(shown, sizeof(shown), "%s", name[0] && name[0] != '?' ? name : id);
	state = 1;
	printf("sim: card %s, operator \"%s\", PIN %s (%u tries)\n", id, name, pin, tries);
	if (gsm && !strcmp(pin, "off") && select_file(MF, &f) && select_file(DF_TELE, &f)) {
		int sms = select_file(EF_SMS, &f) ? used_records(&f, true) : -1;
		unsigned sms_max = f.record ? f.size / f.record : 0;
		int adn = select_file(EF_ADN, &f) ? used_records(&f, false) : -1;
		printf("sim: %d of %u messages, %d of %u contacts\n", sms, sms_max, adn,
		        f.record ? f.size / f.record : 0);
	}
	fflush(stdout);
}

/* Those of DF_GSM from the PIN on need it. */
static void look(void) {
	static const struct {
		uint16_t dir, file;
		uint8_t len;
		bool pin;
		uint8_t item;
	} files[] = {{MF, EF_ICCID, 10, false, SIM_ITEM_ICCID}, {DF_GSM, 0x6F05, 8, false, SIM_ITEM_LANGUAGES}, {DF_GSM, 0x6FAE, 1, false, SIM_ITEM_PHASE},
	        {DF_GSM, 0x6FAD, 4, false, SIM_ITEM_ADMIN}, {DF_GSM, EF_SPN, 17, false, SIM_ITEM_OPERATOR}, {DF_GSM, 0x6F38, 16, true, SIM_ITEM_SERVICES},
	        {DF_GSM, 0x6F07, 9, true, SIM_ITEM_IMSI}, {DF_GSM, 0x6F7E, 11, true, SIM_ITEM_LOCATION}, {DF_GSM, 0x6F30, 96, true, SIM_ITEM_PREFERRED},
	        {DF_GSM, 0x6F7B, 12, true, SIM_ITEM_FORBIDDEN}, {DF_GSM, 0x6F31, 1, true, SIM_ITEM_SEARCH}};
	static const uint16_t lists[SIM_LISTS] = {[SIM_LIST_CONTACTS] = EF_ADN, [SIM_LIST_SMS] = EF_SMS,
	        [SIM_LIST_FIXED] = 0x6F3B, [SIM_LIST_OWN] = 0x6F40, [SIM_LIST_SERVICE] = 0x6F49,
	        [SIM_LIST_DIALLED] = 0x6F44};
	struct sim_atr atr;
	struct sim_file f, dir;
	struct sim_info *known = calloc(1, sizeof(*known));
	uint8_t data[96 + 2];

	if (known && !look_all)
		sim_info(known);
	if (known && sim_start(&atr) == 0 && select_file(MF, &f) && select_file(DF_GSM, &dir)) {
		for (unsigned i = 0; i < sizeof(files) / sizeof(files[0]); i++)
			if (!known->have[files[i].item] && (dir.chv1_off || !files[i].pin) && select_file(MF, &f) &&
			        (files[i].dir == MF || select_file(files[i].dir, &f)) &&
			        select_file(files[i].file, &f))
				read_binary(data, f.size < files[i].len ? f.size : files[i].len);
		if (dir.chv1_off && select_file(MF, &f) && select_file(DF_TELE, &f))
			for (unsigned i = 0; i < SIM_LISTS; i++)
				if ((!known->lists[i].places || known->lists[i].read < known->lists[i].places) &&
				        select_file(lists[i], &f))
					used_records(&f, i == SIM_LIST_SMS);
	}
	free(known);
}

static void done(void) {
	pthread_mutex_lock(&mutex);
	looking = busy = false;
	pthread_mutex_unlock(&mutex);
}

static void *reader(void *arg) {
	(void)arg;
	if (looking)
		look();
	else
		report();
	done();
	return NULL;
}

static int run(bool again) {
	pthread_attr_t attr;
	struct sched_param prio = {.sched_priority = 80}; /* below the UI */
	pthread_t thread;

	pthread_mutex_lock(&mutex);
	const bool idle = !busy;
	if (idle) {
		busy = true;
		looking = again;
	}
	pthread_mutex_unlock(&mutex);
	if (!idle)
		return -EBUSY;
	pthread_attr_init(&attr);
	pthread_attr_setstacksize(&attr, 4096);
	pthread_attr_setschedparam(&attr, &prio);
	int ret = pthread_create(&thread, &attr, reader, NULL);
	if (ret == 0)
		pthread_detach(thread);
	else
		done();
	pthread_attr_destroy(&attr);
	return -ret;
}

bool sgold_sim_used(void) {
	return fw89_board_is(FW89_PHONE_CX70);
}

void sgold_sim_start(void) {
	if (sgold_sim_used())
		run(false);
}

int sgold_sim_look(bool all) {
	if (!sgold_sim_used())
		return -ENODEV;
	look_all = all;
	return run(true);
}

bool sgold_sim_reading(void) {
	return looking;
}
