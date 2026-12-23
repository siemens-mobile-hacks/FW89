/* SPDX-License-Identifier: MIT */
/* The NuttX TAP belongs to the Bluetooth worker from DHCP ACK to teardown. */
#include <errno.h>
#include <fcntl.h>
#include <net/if.h>
#include <poll.h>
#include <netinet/in.h>
#include <stdbool.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include <nuttx/fs/fs.h>
#include <nuttx/net/dns.h>
#include <nuttx/net/ioctl.h>
#include <net/route.h>
#include <nuttx/net/tun.h>

#include <platform/bluetooth.h>
#include <platform/pan_net.h>

static int tap = -1, ctl = -1;
static char ifname[IFNAMSIZ];
static unsigned routes;
static uint32_t gateway;
static struct sockaddr_in previous, resolver;
static bool up, dns_set;

static void packet_ready(struct pollfd *fds) {
	fds->revents = 0;
	platform_bt_kick();
}

/* Set while the TAP is open: the worker waits for its controller, not for the TAP. */
static struct pollfd ready = {.events = POLLIN, .cb = packet_ready};

static int watch(bool on) {
	struct file *file;
	int rc = file_get(tap, &file);
	if (rc < 0)
		return rc;
	rc = file_poll(file, &ready, on);
	file_put(file);
	return rc;
}

uint64_t pan_net_time_ms(void) {
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (uint64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static int configure(int cmd, struct ifreq *req) {
	memcpy(req->ifr_name, ifname, sizeof(ifname));
	return ioctl(ctl, cmd, (unsigned long)(uintptr_t)req) < 0 ? -errno : 0;
}

static void address(void *sa, uint32_t ip) {
	struct sockaddr_in v4 = {.sin_family = AF_INET};
	v4.sin_addr.s_addr = htonl(ip);
	memcpy(sa, &v4, sizeof(v4));
}

static int assign(int cmd, uint32_t ip) {
	struct ifreq req = {0};
	address(&req.ifr_addr, ip);
	return configure(cmd, &req);
}

/* NuttX uses longest-prefix matching. A pair of /1 routes takes precedence
 * over the PDP /0 without ever deleting or replacing that route. */
static int route(unsigned half, bool add) {
	struct rtentry rt = {0};
	address(&rt.rt_dst, half ? 0x80000000u : 0);
	address(&rt.rt_genmask, 0x80000000u);
	address(&rt.rt_gateway, gateway);
	rt.rt_dev = ifname;
	return ioctl(ctl, add ? SIOCADDRT : SIOCDELRT, (unsigned long)(uintptr_t)&rt) < 0 ? -errno : 0;
}

/* FW89 configures a single IPv4 resolver slot. */
static int remember(void *arg, struct sockaddr *sa, socklen_t len) {
	if (sa->sa_family == AF_INET && len >= sizeof(struct sockaddr_in))
		memcpy(arg, sa, sizeof(struct sockaddr_in));
	return 0;
}

void pan_net_close(void) {
	if (dns_set) {
		struct sockaddr_in current = {0};
		dns_foreach_nameserver(remember, &current);
		if (current.sin_addr.s_addr == resolver.sin_addr.s_addr && current.sin_port == resolver.sin_port) {
			if (previous.sin_family == AF_INET)
				dns_add_nameserver((const struct sockaddr *)&previous, sizeof(previous));
			else
				dns_del_nameserver((const struct sockaddr *)&resolver, sizeof(resolver));
		}
		dns_set = false;
	}
	while (routes)
		route(--routes, false);
	if (up) {
		struct ifreq req = {0};
		configure(SIOCSIFFLAGS, &req);
		up = false;
	}
	if (ctl >= 0)
		close(ctl);
	if (tap >= 0) {
		watch(false);
		close(tap);
	}
	ctl = tap = -1;
}

int pan_net_open(const uint8_t mac[6], const struct pan_lease *lease) {
	if (tap >= 0)
		return -EBUSY;
	tap = open("/dev/net/tun", O_RDWR | O_NONBLOCK);
	if (tap < 0)
		return -errno;
	struct ifreq req = {0};
	memcpy(req.ifr_name, "bnep%d", 7);
	req.ifr_flags = IFF_TAP;
	int rc = 0;
	if (ioctl(tap, TUNSETIFF, (unsigned long)(uintptr_t)&req) < 0) {
		rc = -errno;
		goto fail;
	}
	if ((rc = watch(true)) < 0)
		goto fail;
	memcpy(ifname, req.ifr_name, sizeof(ifname));
	ctl = socket(AF_INET, SOCK_DGRAM, 0);
	if (ctl < 0) {
		rc = -errno;
		goto fail;
	}
	memset(&req, 0, sizeof(req));
	memcpy(req.ifr_hwaddr.sa_data, mac, 6);
	if ((rc = configure(SIOCSIFHWADDR, &req)) < 0 ||
	    (rc = assign(SIOCSIFADDR, lease->address)) < 0 ||
	    (rc = assign(SIOCSIFNETMASK, lease->mask)) < 0 ||
	    (lease->router && (rc = assign(SIOCSIFDSTADDR, lease->router)) < 0))
		goto fail;
	req.ifr_flags = IFF_UP;
	if ((rc = configure(SIOCSIFFLAGS, &req)) < 0)
		goto fail;
	up = true;
	gateway = lease->router;
	if (!gateway)
		return 0;
	for (; routes < 2; routes++) {
		rc = route(routes, true);
		if (rc < 0)
			goto fail;
	}
	memset(&previous, 0, sizeof(previous));
	rc = dns_foreach_nameserver(remember, &previous);
	if (rc < 0)
		goto fail;
	resolver.sin_family = AF_INET;
	resolver.sin_addr.s_addr = htonl(lease->dns);
	resolver.sin_port = htons(53);
	rc = dns_add_nameserver((const struct sockaddr *)&resolver, sizeof(resolver));
	if (rc < 0)
		goto fail;
	dns_set = true;
	return 0;
fail:
	pan_net_close();
	return rc;
}

int pan_net_read(uint8_t *frame, size_t capacity) {
	ssize_t n = read(tap, frame, capacity);
	return n >= 0 ? (int)n : errno == EAGAIN || errno == EINTR ? 0 : -errno;
}

int pan_net_write(const uint8_t *frame, size_t len) {
	ssize_t n = write(tap, frame, len);
	/* A pending stack reply can briefly occupy the driver's input slot.
	 * Drop a datagram in that case, never block the HCI event loop. */
	if (n < 0)
		return errno == EAGAIN || errno == EINTR || errno == ENOBUFS ? 0 : -errno;
	return (size_t)n == len ? 0 : -EIO;
}
