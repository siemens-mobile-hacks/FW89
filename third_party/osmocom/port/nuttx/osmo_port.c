/* SPDX-License-Identifier: MIT */
/*
 * FW89's stand-ins for the parts of libosmocore that the NuttX build leaves out (S8.3, listed in
 * doc/spikes/S8.3-osmocom.md, "Linux dependencies"):
 *
 *   socket.c            osmo_sock_*: fail with -ENOTSUP (the address helpers the modem uses
 *                       are kept). FW89's NuttX has no network stack
 *                       (CONFIG_NET); the users are optional: GSMTAP, the MNCC and TCH data
 *                       sockets, SAP (remote SIM), statsd.
 *   POSIX sockets       the same, for the few direct callers; to go when G2 turns CONFIG_NET on.
 *   telnet_interface.c  no telnet VTY. The configuration file is still read through the VTY.
 *   stats_tcp.c         no TCP statistics.
 *   backtrace.c         no backtraces.
 *   tun.c, netdev.c     no TUN device: the modem's IP path becomes an SNDCP network device in
 *                       NuttX in G2.
 *   cpu_sched_vty.c     no CPU affinity on one core.
 *   talloc_ctx_vty.c    no talloc report commands (they need <regex.h>).
 *
 * It also keeps the plain getopt variables of osmo_nuttx.h in step with NuttX's, and gives
 * osmo_daemonize() a getppid() (NuttX has it only with CONFIG_SCHED_HAVE_PARENT).
 */
#include <arpa/inet.h>
#include <errno.h>
#include <getopt.h>
#include <stdbool.h>
#include <stddef.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include <osmocom/core/backtrace.h>
#include <osmocom/core/linuxlist.h>
#include <osmocom/core/netdev.h>
#include <osmocom/core/socket.h>
#include <osmocom/core/stats_tcp.h>
#include <osmocom/core/tun.h>
#include <osmocom/vty/cpu_sched_vty.h>
#include <osmocom/vty/misc.h>
#include <osmocom/vty/telnet_interface.h>
#include <osmocom/vty/vty.h>

#include "api/osmo_exit.h"

/* --- exit (api/osmo_exit.h) ---------------------------------------------------------------- */
static osmo_exit_hook_t *exit_hook;

void osmo_port_set_exit_hook(osmo_exit_hook_t *hook) {
	exit_hook = hook;
}

__attribute__((noreturn)) void __real_exit(int status);
__attribute__((noreturn)) void __real__exit(int status);

__attribute__((noreturn)) void __wrap_exit(int status) {
	if (exit_hook)
		exit_hook(status);
	__real_exit(status);
}

__attribute__((noreturn)) void __wrap__exit(int status) {
	if (exit_hook)
		exit_hook(status);
	__real__exit(status);
}

/* --- getopt --------------------------------------------------------------------------------- */
char *optarg;
int optind = 1, opterr = 1, optopt;

#undef getopt_long
int osmo_port_getopt_long(int argc, char *const argv[], const char *optstring,
	const struct option *longopts, int *longindex)
{
	int c;

	*getoptindp() = optind;
	*getopterrp() = opterr;
	c = getopt_long(argc, argv, optstring, longopts, longindex);
	optarg = *getoptargp();
	optind = *getoptindp();
	optopt = *getoptoptp();
	return c;
}

pid_t getppid(void)
{
	return 0;
}

/* --- socket.c ------------------------------------------------------------------------------- */
int osmo_sock_init(uint16_t family, uint16_t type, uint8_t proto, const char *host,
	uint16_t port, unsigned int flags)
{
	return -ENOTSUP;
}

int osmo_sock_init2(uint16_t family, uint16_t type, uint8_t proto, const char *local_host,
	uint16_t local_port, const char *remote_host, uint16_t remote_port, unsigned int flags)
{
	return -ENOTSUP;
}

int osmo_sock_init_sa(struct sockaddr *ss, uint16_t type, uint8_t proto, unsigned int flags)
{
	return -ENOTSUP;
}

int osmo_sock_unix_init_ofd(struct osmo_fd *ofd, uint16_t type, uint8_t proto,
	const char *socket_path, unsigned int flags)
{
	return -ENOTSUP;
}

int osmo_sockaddr_is_local(struct sockaddr *addr, unsigned int addrlen)
{
	return 0;
}

const char *osmo_sockaddr_ntop(const struct sockaddr *sa, char *dst)
{
	const struct osmo_sockaddr *a = (const struct osmo_sockaddr *)sa;
	const void *bin = a->u.sa.sa_family == AF_INET6 ? (const void *)&a->u.sin6.sin6_addr :
							   (const void *)&a->u.sin.sin_addr;

	return inet_ntop(a->u.sa.sa_family, bin, dst, INET6_ADDRSTRLEN);
}

int osmo_sockaddr_is_any(const struct osmo_sockaddr *addr)
{
	static const uint8_t zero[16];

	switch (addr->u.sa.sa_family) {
	case AF_INET:
		return addr->u.sin.sin_addr.s_addr == 0;
	case AF_INET6:
		return memcmp(&addr->u.sin6.sin6_addr, zero, sizeof(zero)) == 0;
	default:
		return 0;
	}
}

int osmo_sock_get_nonblock(int fd)
{
	return -ENOTSUP;
}

int osmo_sock_set_nonblock(int fd, int on)
{
	return -ENOTSUP;
}

/* --- POSIX sockets (no CONFIG_NET) ----------------------------------------------------------- */
#define NO_NET(decl) \
	decl \
	{ \
		errno = ENOSYS; \
		return -1; \
	}
NO_NET(int socket(int domain, int type, int protocol))
NO_NET(int bind(int fd, const struct sockaddr *addr, socklen_t len))
NO_NET(int accept(int fd, struct sockaddr *addr, socklen_t *len))
NO_NET(int setsockopt(int fd, int level, int opt, const void *val, socklen_t len))
NO_NET(int getpeername(int fd, struct sockaddr *addr, socklen_t *len))
NO_NET(ssize_t recv(int fd, void *buf, size_t len, int flags))
NO_NET(ssize_t sendto(int fd, const void *buf, size_t len, int flags,
	const struct sockaddr *to, socklen_t tolen))
NO_NET(ssize_t sendmsg(int fd, const struct msghdr *msg, int flags))
NO_NET(ssize_t recvmsg(int fd, struct msghdr *msg, int flags))

/* --- telnet_interface.c ---------------------------------------------------------------------- */
LLIST_HEAD(active_connections);

int telnet_init_default(void *tall_ctx, void *priv, int default_port)
{
	return 0;
}

void telnet_exit(void)
{
}

void vty_event(enum event event, int sock, struct vty *vty)
{
}

/* --- stats_tcp.c ---------------------------------------------------------------------------- */
static struct osmo_tcp_stats_config tcp_stats_config = {
	.interval = TCP_STATS_DEFAULT_INTERVAL,
	.batch_size = TCP_STATS_DEFAULT_BATCH_SIZE,
};
struct osmo_tcp_stats_config *osmo_tcp_stats_config = &tcp_stats_config;

int osmo_stats_tcp_osmo_fd_unregister(const struct osmo_fd *fd)
{
	return 0;
}

int osmo_stats_tcp_set_interval(int interval)
{
	tcp_stats_config.interval = interval;
	return 0;
}

/* --- backtrace.c ----------------------------------------------------------------------------- */
void osmo_generate_backtrace(void)
{
}

void osmo_log_backtrace(int subsys, int level)
{
}

/* --- cpu_sched_vty.c ------------------------------------------------------------------------- */
int osmo_cpu_sched_vty_init(void *tall_ctx)
{
	return 0;
}

/* --- talloc_ctx_vty.c ----------------------------------------------------------------------- */
void osmo_talloc_vty_add_cmds(void)
{
}

/* --- tun.c, netdev.c ------------------------------------------------------------------------- */
struct osmo_tundev {
	void *priv;
};
static struct osmo_tundev no_tundev;

struct osmo_tundev *osmo_tundev_alloc(void *ctx, const char *name)
{
	return &no_tundev;
}

void osmo_tundev_free(struct osmo_tundev *tundev)
{
}

int osmo_tundev_open(struct osmo_tundev *tundev)
{
	return -ENOTSUP;
}

int osmo_tundev_close(struct osmo_tundev *tundev)
{
	return 0;
}

void osmo_tundev_set_priv_data(struct osmo_tundev *tundev, void *priv)
{
	tundev->priv = priv;
}

void *osmo_tundev_get_priv_data(struct osmo_tundev *tundev)
{
	return tundev->priv;
}

void osmo_tundev_set_data_ind_cb(struct osmo_tundev *tundev, osmo_tundev_data_ind_cb_t cb)
{
}

const char *osmo_tundev_get_name(const struct osmo_tundev *tundev)
{
	return "none";
}

int osmo_tundev_set_dev_name(struct osmo_tundev *tundev, const char *dev_name)
{
	return 0;
}

const char *osmo_tundev_get_dev_name(const struct osmo_tundev *tundev)
{
	return "none";
}

int osmo_tundev_set_netns_name(struct osmo_tundev *tundev, const char *netns)
{
	return 0;
}

struct osmo_netdev *osmo_tundev_get_netdev(struct osmo_tundev *tundev)
{
	return NULL;
}

int osmo_tundev_send(struct osmo_tundev *tundev, struct msgb *msg)
{
	msgb_free(msg);
	return -ENOTSUP;
}

int osmo_netdev_ifupdown(struct osmo_netdev *netdev, bool ifupdown)
{
	return -ENOTSUP;
}

int osmo_netdev_add_addr(struct osmo_netdev *netdev, const struct osmo_sockaddr *addr,
	uint8_t prefixlen)
{
	return -ENOTSUP;
}
