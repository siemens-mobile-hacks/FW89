/* SPDX-License-Identifier: MIT */
/*
 * fw89 net status: the network interfaces with their addresses and state, and the IPv4 routing
 * table, as lines for the console (doc/browser.md): /proc/net/<name> per device (NuttX's procfs
 * has no dev file) and /proc/net/route.
 *   net: if NAME ADDRESS/BITS STATE mtu N     every registered device (lo, the modem's TUN), its
 *                                            address and prefix, RUNNING, UP or DOWN, its MTU
 *   net: route TARGET/BITS via ROUTER         the routing table, "-" for none
 *   net: routes N
 *   net: OK
 */
#include <dirent.h>
#include <net/if.h>
#include <stdio.h>
#include <string.h>

#include "debug_cmd.h"

/* The word after a route line's label, without the line's end. */
static void word(char *dst, size_t cap, const char *src) {
	size_t n;

	snprintf(dst, cap, "%.15s", src);
	n = strlen(dst);
	while (n && (dst[n - 1] == '\n' || dst[n - 1] == '\r' || dst[n - 1] == ' '))
		dst[--n] = '\0';
}

static unsigned prefix_bits(const char *mask) {
	unsigned a, b, c, d, bits = 0;

	if (sscanf(mask, "%u.%u.%u.%u", &a, &b, &c, &d) != 4)
		return 0;
	for (unsigned m = (a << 24) | (b << 16) | (c << 8) | d; m; m >>= 1)
		bits += m & 1;
	return bits;
}

/* Every registered device has its own file, /proc/net/<name>, with its link line (name, state,
   MTU) and its address line. */
static void interfaces(void) {
	char line[192], path[48], status[16] = "";
	char addr[16], dr[16], mask[16];
	int mtu = 0;
	DIR *dir = opendir("/proc/net");
	struct dirent *e;

	if (!dir) {
		printf("net: FAIL no /proc/net\n");
		return;
	}
	while ((e = readdir(dir))) {
		FILE *f;
		char *at, *mt;
		bool link = false;

		if (!strcmp(e->d_name, "route") || e->d_name[0] == '.')
			continue;
		/* Interface names are at most IFNAMSIZ; a longer entry is not one. */
		snprintf(path, sizeof(path), "/proc/net/%.16s", e->d_name);
		if (strcmp(strrchr(path, '/') + 1, e->d_name))
			continue;
		f = fopen(path, "r");
		if (!f)
			continue;
		while (fgets(line, sizeof(line), f)) {
			if (!link && strstr(line, "Link encap:")) {
				at = strstr(line, " at ");
				if (at)
					sscanf(at + 4, "%15s", status);
				mt = strstr(line, " mtu ");
				if (mt)
					sscanf(mt + 5, "%d", &mtu);
				link = status[0] != '\0';
			} else if (link && !strncmp(line, "\tinet addr:", 11) &&
			        sscanf(line + 11, "%15s DRaddr:%15s Mask:%15s", addr, dr, mask) == 3) {
				printf("net: if %s %s/%u %s mtu %d\n", e->d_name, addr, prefix_bits(mask),
				        status, mtu);
				break;
			}
		}
		fclose(f);
	}
	closedir(dir);
}

/* /proc/net/route has three lines per route: "   1. TARGET  a.b.c.d", "      NETMASK
   a.b.c.d" and "      ROUTER  a.b.c.d". */
static void routes(FILE *f) {
	char line[128], target[16] = "", mask[16] = "", router[16] = "";
	unsigned n = 0;

	while (fgets(line, sizeof(line), f)) {
		const char *at;

		if (!strncmp(line, "      NETMASK ", 14)) {
			word(mask, sizeof(mask), line + 14);
		} else if (!strncmp(line, "      ROUTER  ", 14)) {
			word(router, sizeof(router), line + 14);
		} else if ((at = strstr(line, ". TARGET  "))) {
			if (target[0] && mask[0]) {
				printf("net: route %s/%u via %s\n", target, prefix_bits(mask),
				       router[0] ? router : "-");
				n++;
			}
			word(target, sizeof(target), at + 10);
			mask[0] = router[0] = '\0';
		}
	}
	if (target[0] && mask[0]) {
		printf("net: route %s/%u via %s\n", target, prefix_bits(mask),
		       router[0] ? router : "-");
		n++;
	}
	printf("net: routes %u\n", n);
}

int net_cmd(int argc, char *argv[]) {
	FILE *f;

	if (argc != 2 || strcmp(argv[1], "status")) {
		printf("net: usage: net status\n");
		return -1;
	}
	interfaces();
	f = fopen("/proc/net/route", "r");
	if (!f) {
		printf("net: FAIL no /proc/net/route\n");
		return -1;
	}
	routes(f);
	fclose(f);
	printf("net: OK\n");
	return 0;
}
