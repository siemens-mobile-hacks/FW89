/* SPDX-License-Identifier: MIT */
/* The resolver's one name server between the operator and a gateway link (os/nuttx/adapters/net.c). */
#include <errno.h>
#include <netinet/in.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include <platform/net.h>

#include "../lib/check.h"

enum { OLD = 0x01010101, NEW = 0x02020202, LINK = 0x0259a8c0, OTHER = 0x09090909 };

/* NuttX's, which net.c calls (nuttx/net/dns.h). */
typedef int (*dns_callback_t)(void *arg, struct sockaddr *addr, socklen_t addrlen);
int dns_add_nameserver(const struct sockaddr *addr, socklen_t addrlen);
int dns_del_nameserver(const struct sockaddr *addr, socklen_t addrlen);
int dns_foreach_nameserver(dns_callback_t callback, void *arg);

static struct sockaddr_in only;
static bool set;
static int add_rc;

int dns_add_nameserver(const struct sockaddr *addr, socklen_t addrlen) {
	CHECK(addrlen == sizeof(only));
	if (add_rc)
		return add_rc;
	memcpy(&only, addr, sizeof(only));
	set = true;
	return 0;
}

int dns_del_nameserver(const struct sockaddr *addr, socklen_t addrlen) {
	if (!set || memcmp(addr, &only, addrlen))
		return -ENOENT;
	set = false;
	return 0;
}

int dns_foreach_nameserver(dns_callback_t callback, void *arg) {
	return set ? callback(arg, (struct sockaddr *)&only, sizeof(only)) : 0;
}

static int one(void *ctx, uint32_t addr) {
	*(uint32_t *)ctx = addr;
	return 0;
}

static uint32_t server(void) {
	uint32_t addr = 0;
	CHECK_INT(platform_dns_servers(one, &addr), set);
	return addr;
}

int main(void) {
	/* A link without the operator: its server comes and goes. */
	CHECK_INT(platform_dns_link_open(LINK), 0);
	CHECK_INT(server(), LINK);
	platform_dns_link_close();
	CHECK_INT(server(), 0);
	platform_dns_link_close();

	/* The PDP context comes up during the link, and changes during the next one. */
	CHECK_INT(platform_dns_link_open(LINK), 0);
	CHECK_INT(platform_dns_operator(OLD), 0);
	CHECK_INT(server(), LINK);
	platform_dns_link_close();
	CHECK_INT(server(), OLD);
	CHECK_INT(platform_dns_link_open(LINK), 0);
	CHECK_INT(platform_dns_operator(OTHER), 0);
	CHECK_INT(platform_dns_operator(NEW), 0);
	CHECK_INT(server(), LINK);
	platform_dns_link_close();
	CHECK_INT(server(), NEW);

	/* Nothing changes meanwhile, or the context went down: the last one again. */
	CHECK_INT(platform_dns_link_open(LINK), 0);
	platform_dns_link_close();
	CHECK_INT(server(), NEW);
	CHECK_INT(platform_dns_operator(OLD), 0);
	CHECK_INT(server(), OLD);

	/* The operator's has the link's address. */
	CHECK_INT(platform_dns_link_open(LINK), 0);
	CHECK_INT(platform_dns_operator(LINK), 0);
	platform_dns_link_close();
	CHECK_INT(server(), LINK);
	CHECK_INT(platform_dns_operator(OLD), 0);

	/* One link at a time, and its server is the first one's. */
	CHECK_INT(platform_dns_link_open(LINK), 0);
	CHECK_INT(platform_dns_link_open(OTHER), -EBUSY);
	CHECK_INT(server(), LINK);

	/* A server set by hand stays. */
	struct sockaddr_in hand = {.sin_family = AF_INET, .sin_port = htons(53), .sin_addr.s_addr = OTHER};
	CHECK_INT(dns_add_nameserver((struct sockaddr *)&hand, sizeof(hand)), 0);
	platform_dns_link_close();
	CHECK_INT(server(), OTHER);

	/* A link that got no server leaves the operator's alone. */
	add_rc = -EINVAL;
	CHECK_INT(platform_dns_link_open(LINK), -EINVAL);
	add_rc = 0;
	CHECK_INT(platform_dns_operator(NEW), 0);
	CHECK_INT(server(), NEW);
	return check_result("resolver");
}
