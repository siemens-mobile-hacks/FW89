/* SPDX-License-Identifier: MIT */
/*
 * fw89 bt [status|sender|on|off|dump|ssh|bench BAUD]: the Bluetooth service from the console, the
 * same calls as Settings → Bluetooth. "on", "off" and "bench" wait up to 8 s for their state or Error.
 * "dump" logs the transport counters and the USART1, pin and PMIC OUTPORT registers. "sender"
 * prints the player of the phone that uses this one as its speaker.
 *   bt: address XX:XX:XX:XX:XX:XX
 *   bt: state NAME error N link NAME link_error N devices N
 *   bt: OK | bt: FAIL <reason>
 */
#include <bluetooth/audio.h>
#include <bluetooth/service.h>
#include <platform/bluetooth.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "debug_cmd.h"

static const char *const states[] = {"off", "starting", "ready", "scanning", "stopping", "error"};
static const char *const links[] = {"disconnected", "connecting",    "pairing", "configuring",
                                    "connected",    "disconnecting", "error", "listening"};

static enum bt_state show(void) {
	struct bluetooth_status s;
	bluetooth_status(&s);
	printf("bt: baud=%d\n", bluetooth_speed(0));
	if (s.address[0])
		printf("bt: address %s\n", s.address);
	printf("bt: bonds=%u\n", bluetooth_bonds(NULL, 0));
	if (s.link == BT_CONNECTED) {
		struct bluetooth_details d;
		bluetooth_details(&d);
		if (s.ip[0])
			printf("bt: local=%s peer=%s gateway=%s\n", s.ip, d.peer_ip[0] ? d.peer_ip : "-",
			       d.gateway[0] ? d.gateway : "-");
		if ((d.mode == BT_BROWSE || d.mode == BT_WRITE) && d.get_percent)
			printf("bt: download=%u%%\n", d.get_percent);
		if (d.rate)
			printf("bt: codec=%s rate=%u\n", d.aac ? "AAC" : "SBC", d.rate);
	}
	printf("bt: state %s error %d link %s link_error %d devices %u\n", states[s.state], s.error,
	       links[s.link], s.link_error, bluetooth_devices(NULL, BT_DEVICES));
	return s.state;
}

int bt_cmd(int argc, char *argv[]) {
	const char *sub = argc > 1 ? argv[1] : "status";
	if (!bluetooth_supported()) {
		printf("bt: FAIL not on this board\n");
		return 1;
	}
	if (!strcmp(sub, "status")) {
		show();
	} else if (!strcmp(sub, "sender")) {
		static struct bt_sender p;
		bt_sender_get(&p);
		printf("bt: sender state=%d connected=%d keys=%d seeks=%d song=%lu/%lu at=%lu of=%lu "
		       "timed=%d\n"
		       "bt: title=[%s] artist=[%s] album=[%s] genre=[%s]\n",
		        bt_sender_state(), p.connected, p.reachable, p.seeks, (unsigned long)p.number,
		        (unsigned long)p.count, (unsigned long)p.position, (unsigned long)p.duration,
		        p.timed, p.title, p.artist, p.album, p.genre);
	} else if (!strcmp(sub, "dump")) {
		platform_bt_dump("console");
	} else if (!strcmp(sub, "ssh")) {
		char password[20];
		int rc = bluetooth_ssh_control(BT_SSH_SHOW, password);
		if (rc) {
			printf("bt: FAIL no password %d\n", rc);
			return 1;
		}
		printf("bt: ssh password %s\n", password);
	} else if (!strcmp(sub, "on") || !strcmp(sub, "off") || (!strcmp(sub, "bench") && argc == 3)) {
		bool on = strcmp(sub, "off") != 0;
		int rc = !strcmp(sub, "bench") ? bluetooth_benchmark(strtoul(argv[2], NULL, 10))
		                               : bluetooth_enable(on);
		if (rc) {
			printf("bt: FAIL enable %d\n", rc);
			return 1;
		}
		struct timespec step = {.tv_nsec = 100000000L};
		for (int i = 0; ; i++) {
			enum bt_state s = show();
			if (s == BT_ERROR || i == 80) {
				printf("bt: FAIL state %s\n", states[s]);
				return 1;
			}
			if (on ? s == BT_READY : s == BT_OFF)
				break;
			nanosleep(&step, NULL);
		}
	} else {
		printf("bt: FAIL usage: bt [status|sender|on|off|dump|ssh|bench BAUD]\n");
		return 1;
	}
	printf("bt: OK\n");
	return 0;
}
