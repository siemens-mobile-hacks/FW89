/* SPDX-License-Identifier: MIT */
/*
 * The resolver's name servers (platform/net.h), from NuttX's DNS client: the one place with its
 * headers, as the HAL's os/ calls above are.
 */
#include <nuttx/net/dns.h>

#include <platform/net.h>

struct dns_ctx {
	platform_dns_server_t cb;
	void *arg;
	unsigned int n;
	int stop;
};

static int dns_one(FAR void *arg, FAR struct sockaddr *addr, socklen_t addrlen) {
	FAR struct dns_ctx *c = arg;

	(void)addrlen;
	c->stop = c->cb(c->arg, addr->sa_family == AF_INET ?
	                ((FAR struct sockaddr_in *)addr)->sin_addr.s_addr : 0u);
	c->n++;
	return c->stop ? 1 : OK;
}

unsigned int platform_dns_servers(platform_dns_server_t cb, void *ctx) {
	struct dns_ctx c = {.cb = cb, .arg = ctx};

	(void)dns_foreach_nameserver(dns_one, &c);
	return c.n;
}
