/* SPDX-License-Identifier: MIT */
/*
 * The resolver's name servers (platform/net.h), from NuttX's DNS client: the one place with its
 * headers, as the HAL's os/ calls above are.
 */
#include <errno.h>
#include <netinet/in.h>
#include <stdbool.h>
#include <string.h>
#include <sys/socket.h>

#include <nuttx/mutex.h>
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

/* The modem's thread and the link's both change the slot. */
static mutex_t slot = NXMUTEX_INITIALIZER;
static struct {
	bool open;
	struct sockaddr_in server, operator; /* operator's family is 0: none yet */
} dns;

static struct sockaddr_in server_at(uint32_t addr) {
	return (struct sockaddr_in){.sin_family = AF_INET, .sin_port = htons(53), .sin_addr.s_addr = addr};
}

static int use(const struct sockaddr_in *server) {
	return dns_add_nameserver((const struct sockaddr *)server, sizeof(*server));
}

static int remember(FAR void *arg, FAR struct sockaddr *addr, socklen_t len) {
	if (addr->sa_family == AF_INET && len >= sizeof(struct sockaddr_in))
		memcpy(arg, addr, sizeof(struct sockaddr_in));
	return 0;
}

int platform_dns_operator(uint32_t addr) {
	const struct sockaddr_in server = server_at(addr);
	int rc = 0;

	nxmutex_lock(&slot);
	if (dns.open)
		dns.operator = server;
	else
		rc = use(&server);
	nxmutex_unlock(&slot);
	return rc;
}

int platform_dns_link_open(uint32_t addr) {
	int rc = -EBUSY;

	nxmutex_lock(&slot);
	if (!dns.open) {
		memset(&dns, 0, sizeof(dns));
		dns.server = server_at(addr);
		rc = dns_foreach_nameserver(remember, &dns.operator);
		if (rc >= 0)
			rc = use(&dns.server);
		dns.open = rc >= 0;
	}
	nxmutex_unlock(&slot);
	return rc;
}

void platform_dns_link_close(void) {
	struct sockaddr_in now = {0};

	nxmutex_lock(&slot);
	if (dns.open) {
		dns_foreach_nameserver(remember, &now);
		/* Another server was set by hand: it stays. */
		if (now.sin_addr.s_addr == dns.server.sin_addr.s_addr && now.sin_port == dns.server.sin_port) {
			if (dns.operator.sin_family == AF_INET)
				use(&dns.operator);
			else
				dns_del_nameserver((const struct sockaddr *)&dns.server, sizeof(dns.server));
		}
		dns.open = false;
	}
	nxmutex_unlock(&slot);
}
