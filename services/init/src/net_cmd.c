/* SPDX-License-Identifier: MIT */
/*
 * fw89 net status: the network interfaces with their addresses and state, and the IPv4 routing
 * table, as lines for the console (doc/browser.md): /proc/net/<name> per device (NuttX's procfs
 * has no dev file) and /proc/net/route/ipv4.
 *   net: if NAME ADDRESS/BITS STATE mtu N     every registered device (lo, the modem's TUN), its
 *                                            address and prefix, RUNNING, UP or DOWN, its MTU
 *   net: route TARGET/BITS via ROUTER         the routing table (/proc/net/route/ipv4: one line
 *                                            per route, "SEQ. TARGET NETMASK ROUTER"), "-" for none
 *   net: routes N
 *   net: dns ADDRESS                         the resolver's name servers (NuttX's DNS client),
 *                                            "-" for none
 *   net: OK
 */
#include <arpa/inet.h>
#include <dirent.h>
#include <platform/net.h>
#include <net/if.h>
#include <stdio.h>
#include <string.h>

#include "debug_cmd.h"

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

/* /proc/net/route/ipv4: a header, then one line per route: "SEQ. TARGET NETMASK ROUTER". */
static void routes(FILE *f) {
	char line[128];
	unsigned n = 0;

	while (fgets(line, sizeof(line), f)) {
		unsigned seq;
		char target[16], mask[16], router[16];

		if (sscanf(line, "%u. %15s %15s %15s", &seq, target, mask, router) == 4) {
			printf("net: route %s/%u via %s\n", target, prefix_bits(mask), router);
			n++;
		}
	}
	printf("net: routes %u\n", n);
}

static int dns_one(void *ctx, uint32_t addr) {
	(*(unsigned int *)ctx)++;
	printf("net: dns %s\n", inet_ntoa(*(struct in_addr *)&addr));
	return 0;
}

static void nameservers(void) {
	unsigned int n = 0;

	(void)platform_dns_servers(dns_one, &n);
	if (!n)
		printf("net: dns -\n");
}

int net_cmd(int argc, char *argv[]) {
	FILE *f;

	if (argc != 2 || strcmp(argv[1], "status")) {
		printf("net: usage: net status\n");
		return -1;
	}
	interfaces();
	f = fopen("/proc/net/route/ipv4", "r");
	if (!f) {
		printf("net: FAIL no /proc/net/route/ipv4\n");
		return -1;
	}
	routes(f);
	fclose(f);
	nameservers();
	printf("net: OK\n");
	return 0;
}
