// SPDX-License-Identifier: MIT
/* adb servers on one USB interface, in the packets of 64 bytes that the phone reads: one is killed
 * in the middle of a payload and the next one has to get through at once. */
#include "adb.h"
#include <platform/board.h>
#include <storaged/storaged.h>
#include <usb/device.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define REQUIRE(c)                                                        \
	do {                                                                  \
		if (!(c)) {                                                       \
			fprintf(stderr, "%s:%d: %s failed\n", __FILE__, __LINE__, #c); \
			exit(1);                                                      \
		}                                                                 \
	} while (0)

static struct {
	uint8_t data[64];
	unsigned len;
} fifo[256];
static unsigned head, tail, budget;
static unsigned connects, okays;
static uint32_t stream; /* the phone's number of it, from its last OKAY */
static int service; /* the last service's input */
static bool (*client)(bool);

int usb_adb_read(void *p, unsigned max) {
	if (head == tail || !budget)
		return 0;
	budget--;
	REQUIRE(max >= 64);
	memcpy(p, fifo[tail].data, fifo[tail].len);
	return (int)fifo[tail++].len;
}
bool usb_adb_send(const void *p, unsigned n) {
	connects += n == 24 && !memcmp(p, "CNXN", 4);
	if (n == 24 && !memcmp(p, "OKAY", 4)) {
		memcpy(&stream, (const uint8_t *)p + 4, 4);
		okays++;
	}
	return true;
}
unsigned usb_session_id(void) {
	return 1;
}
void storaged_usb_debug(bool (*f)(bool)) {
	client = f;
}
void storaged_usb_get(struct storaged_usb_status *s) {
	memset(s, 0, sizeof *s);
}
int storaged_usb_action(enum storaged_usb_action a) {
	(void)a;
	return 0;
}
void platform_board_device(struct platform_board_device *d) {
	*d = (struct platform_board_device){.model = "EL71"};
}

bool adb_spawn(struct adb_job *j, const char *name) {
	(void)name;
	int in[2], out[2];
	REQUIRE(!pipe(in) && !pipe(out));
	fcntl(in[0], F_SETFL, O_NONBLOCK);
	fcntl(out[0], F_SETFL, O_NONBLOCK);
	*j = (struct adb_job){in[1], out[0], -1, out[1]};
	service = in[0];
	return true;
}
int adb_exit_code(struct adb_job *j) {
	(void)j;
	return 0;
}
void adb_stop(struct adb_job *j) {
	if (j->input >= 0)
		close(j->input);
	if (j->output >= 0) {
		close(j->output);
		close(j->pid);
		close(service);
	}
}

static void transfer(const void *p, unsigned n) {
	for (unsigned i = 0; i < n; i += 64, head++) {
		fifo[head].len = n - i < 64 ? n - i : 64;
		memcpy(fifo[head].data, (const uint8_t *)p + i, fifo[head].len);
	}
}
static void header(uint32_t h[6], const char *cmd, uint32_t a, uint32_t b, const uint8_t *p, unsigned n) {
	memcpy(h, cmd, 4);
	h[1] = a;
	h[2] = b;
	h[3] = n;
	h[4] = 0;
	while (n--)
		h[4] += *p++;
	h[5] = ~h[0];
}
static void message(const char *cmd, uint32_t a, uint32_t b, const void *p, unsigned n, unsigned sent) {
	uint32_t h[6];
	header(h, cmd, a, b, p, n);
	transfer(h, sizeof h);
	transfer(p, sent);
}
/* each: packets that are there at every turn of the USB worker */
static void settle(unsigned each) {
	for (unsigned i = 0; i < 300; i++) {
		budget = each;
		client(true);
	}
	REQUIRE(head == tail);
	head = tail = 0;
}
static bool try_server(unsigned each) {
	static const char banner[] = "host::features=shell_v2,cmd,stat_v2,ls_v2,fixed_push_mkdir,apex,abb,"
	        "abb_exec,remount_shell,track_app,sendrecv_v2,sendrecv_v2_brotli,sendrecv_v2_lz4,delayed_ack";
	unsigned before = connects;
	message("CNXN", 0x01000001, 1 << 20, banner, sizeof banner - 1, sizeof banner - 1);
	settle(each);
	return connects == before + 1;
}
static void connect_server(unsigned each) {
	REQUIRE(try_server(each));
}
/* A stream that takes a payload, of which the host sends the first bytes only. */
static void push(const uint8_t *data, unsigned n, unsigned sent, unsigned each) {
	static unsigned id;
	unsigned before = okays;
	message("OPEN", ++id, 0, "sync:", 6, 6);
	settle(each);
	REQUIRE(okays == before + 1);
	message("WRTE", id, stream, data, n, sent);
	settle(each);
	REQUIRE(okays == before + 1 + (sent == n));
}

int main(void) {
	static uint8_t data[4096], got[4096];
	for (unsigned i = 0; i < sizeof data; i++)
		data[i] = i * 7;
	adb_usb_init();
	for (unsigned each = 1; each <= 100; each += 99) {
		for (unsigned cut = 0; cut < sizeof data; cut += 64) {
			connect_server(each);
			push(data, sizeof data, cut, each);
			connect_server(each);
			push(data, sizeof data, sizeof data, each);
			REQUIRE(read(service, got, sizeof got) == sizeof got && !memcmp(got, data, sizeof got));
		}
		/* The rest of this one is shorter than the next server's first packet, which is lost with it:
		 * the server after that connects. */
		connect_server(each);
		push(data, 70, 64, each);
		REQUIRE(!try_server(each));
		connect_server(each);
		/* A payload may hold a server's first packet itself, in the middle and at its end. */
		uint32_t cnxn[6];
		header(cnxn, "CNXN", 0x01000001, 4096, NULL, 0);
		uint8_t capture[64 * 3 + 24];
		memset(capture, 0, sizeof capture);
		memcpy(capture + 64, cnxn, 24);
		memcpy(capture + 64 + 40, cnxn, 24);
		memcpy(capture + 64 * 3, cnxn, 24);
		connect_server(each);
		push(capture, sizeof capture, sizeof capture, each);
		REQUIRE(read(service, got, sizeof got) == sizeof capture && !memcmp(got, capture, sizeof capture));
	}
	puts("PASS");
	return 0;
}
