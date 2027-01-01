/* SPDX-License-Identifier: MIT */
/* NuttX TAP setup for Bluetooth PAN and wired ADB. */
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
#include <nuttx/mutex.h>
#include <nuttx/mm/iob.h>
#include <nuttx/net/dns.h>
#include <nuttx/net/ioctl.h>
#include <net/route.h>
#include <nuttx/net/tun.h>

#include <platform/bluetooth.h>
#include <platform/pan_net.h>

struct tap_link {
	int tap, ctl;
	char ifname[IFNAMSIZ];
	unsigned routes;
	uint32_t gateway;
	struct sockaddr_in previous, resolver;
	bool up, dns_set, watching;
};

static struct tap_link pan = {.tap = -1}, adb;
/* The /1 routes and the DNS slot have one owner. A local PAN needs neither. */
static mutex_t gateway = NXMUTEX_INITIALIZER;

static void packet_ready(struct pollfd *fds) {
	fds->revents = 0;
	platform_bt_kick();
}

/* Set while the TAP is open: the worker waits for its controller, not for the TAP. */
static struct pollfd ready = {.events = POLLIN, .cb = packet_ready};

static int watch(bool on) {
	struct file *file;
	int rc = file_get(pan.tap, &file);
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

static int configure(struct tap_link *l, int cmd, struct ifreq *req) {
	memcpy(req->ifr_name, l->ifname, sizeof(l->ifname));
	return ioctl(l->ctl, cmd, (unsigned long)(uintptr_t)req) < 0 ? -errno : 0;
}

static void address(void *sa, uint32_t ip) {
	struct sockaddr_in v4 = {.sin_family = AF_INET};
	v4.sin_addr.s_addr = htonl(ip);
	memcpy(sa, &v4, sizeof(v4));
}

static int assign(struct tap_link *l, int cmd, uint32_t ip) {
	struct ifreq req = {0};
	address(&req.ifr_addr, ip);
	return configure(l, cmd, &req);
}

/* NuttX uses longest-prefix matching. A pair of /1 routes takes precedence
 * over the PDP /0 without ever deleting or replacing that route. */
static int route(struct tap_link *l, unsigned half, bool add) {
	struct rtentry rt = {0};
	address(&rt.rt_dst, half ? 0x80000000u : 0);
	address(&rt.rt_genmask, 0x80000000u);
	address(&rt.rt_gateway, l->gateway);
	rt.rt_dev = l->ifname;
	return ioctl(l->ctl, add ? SIOCADDRT : SIOCDELRT, (unsigned long)(uintptr_t)&rt) < 0 ? -errno : 0;
}

/* FW89 configures a single IPv4 resolver slot. */
static int remember(void *arg, struct sockaddr *sa, socklen_t len) {
	if (sa->sa_family == AF_INET && len >= sizeof(struct sockaddr_in))
		memcpy(arg, sa, sizeof(struct sockaddr_in));
	return 0;
}

static void link_close(struct tap_link *l) {
	if (l->dns_set) {
		struct sockaddr_in current = {0};
		dns_foreach_nameserver(remember, &current);
		if (current.sin_addr.s_addr == l->resolver.sin_addr.s_addr && current.sin_port == l->resolver.sin_port) {
			if (l->previous.sin_family == AF_INET)
				dns_add_nameserver((const struct sockaddr *)&l->previous, sizeof(l->previous));
			else
				dns_del_nameserver((const struct sockaddr *)&l->resolver, sizeof(l->resolver));
		}
		l->dns_set = false;
	}
	while (l->routes)
		route(l, --l->routes, false);
	if (l->up) {
		struct ifreq req = {0};
		configure(l, SIOCSIFFLAGS, &req);
		l->up = false;
	}
	if (l->ctl >= 0)
		close(l->ctl);
	if (l->tap >= 0) {
		if (l->watching)
			watch(false);
		close(l->tap);
	}
	l->ctl = l->tap = -1;
	if (l->gateway)
		nxmutex_unlock(&gateway);
}

static int link_open(struct tap_link *l, const uint8_t mac[6], const struct pan_lease *lease) {
	if (lease->router && nxmutex_trylock(&gateway) < 0)
		return -EBUSY;
	*l = (struct tap_link){.ctl = -1, .tap = -1, .gateway = lease->router};
	l->tap = open("/dev/net/tun", O_RDWR | O_NONBLOCK);
	int rc;
	if (l->tap < 0) {
		rc = -errno;
		goto fail;
	}
	struct ifreq req = {0};
	strcpy(req.ifr_name, l == &pan ? "bnep%d" : "adb%d");
	req.ifr_flags = IFF_TAP;
	if (ioctl(l->tap, TUNSETIFF, (unsigned long)(uintptr_t)&req) < 0) {
		rc = -errno;
		goto fail;
	}
	if (l == &pan) {
		if ((rc = watch(true)) < 0)
			goto fail;
		l->watching = true;
	}
	memcpy(l->ifname, req.ifr_name, sizeof(l->ifname));
	l->ctl = socket(AF_INET, SOCK_DGRAM, 0);
	if (l->ctl < 0) {
		rc = -errno;
		goto fail;
	}
	memset(&req, 0, sizeof(req));
	memcpy(req.ifr_hwaddr.sa_data, mac, 6);
	if ((rc = configure(l, SIOCSIFHWADDR, &req)) < 0 ||
	    (rc = assign(l, SIOCSIFADDR, lease->address)) < 0 ||
	    (rc = assign(l, SIOCSIFNETMASK, lease->mask)) < 0 ||
	    (lease->router && (rc = assign(l, SIOCSIFDSTADDR, lease->router)) < 0))
		goto fail;
	req.ifr_flags = IFF_UP;
	if ((rc = configure(l, SIOCSIFFLAGS, &req)) < 0)
		goto fail;
	l->up = true;
	if (!l->gateway)
		return 0;
	for (; l->routes < 2; l->routes++) {
		rc = route(l, l->routes, true);
		if (rc < 0)
			goto fail;
	}
	rc = dns_foreach_nameserver(remember, &l->previous);
	if (rc < 0)
		goto fail;
	l->resolver.sin_family = AF_INET;
	l->resolver.sin_addr.s_addr = htonl(lease->dns);
	l->resolver.sin_port = htons(53);
	rc = dns_add_nameserver((const struct sockaddr *)&l->resolver, sizeof(l->resolver));
	if (rc < 0)
		goto fail;
	l->dns_set = true;
	return 0;
fail:
	link_close(l);
	return rc;
}

int pan_net_open(const uint8_t mac[6], const struct pan_lease *lease) {
	return pan.tap >= 0 ? -EBUSY : link_open(&pan, mac, lease);
}

void pan_net_close(void) {
	if (pan.tap >= 0)
		link_close(&pan);
}

/* The ADB shell worker owns the file descriptors. Only the worker that
 * successfully acquired the gateway may close them. */
int adb_net_open(void) {
	static const uint8_t mac[6] = {0x02, 0x89, 0, 0, 0, 0x0f};
	const struct pan_lease lease = {.address = 0x0a59000f, .mask = 0xffffff00,
	        .router = 0x0a590002, .dns = 0x0a590003};
	int rc = link_open(&adb, mac, &lease);
	return rc < 0 ? rc : adb.tap;
}

void adb_net_close(void) {
	link_close(&adb);
}

int pan_net_read(uint8_t *frame, size_t capacity) {
	ssize_t n = read(pan.tap, frame, capacity);
	return n >= 0 ? (int)n : errno == EAGAIN || errno == EINTR ? 0 : -errno;
}

unsigned pan_net_buffers(void) {
	return (unsigned)iob_navail(true);
}

int pan_net_write(const uint8_t *frame, size_t len) {
	ssize_t n = write(pan.tap, frame, len);
	/* A pending stack reply can occupy the driver's input slot (-EAGAIN: pan_net_read() frees it).
	 * Never block the HCI event loop. */
	if (n < 0)
		return errno == EINTR ? -EAGAIN : -errno;
	return (size_t)n == len ? 0 : -EIO;
}
