/* SPDX-License-Identifier: MIT */
/*
 * The phone's Internet protocol stack, as the services see it (NuttX's, behind the rule that
 * only os/ includes its headers): the resolver's name servers. Implemented in
 * os/nuttx/adapters/net.c.
 */
#pragma once

#include <stdint.h>

/*
 * The resolver's name servers (IPv4 addresses, network byte order): cb is called for each and
 * returns nonzero to stop. How many were passed.
 */
typedef int (*platform_dns_server_t)(void *ctx, uint32_t addr);
unsigned int platform_dns_servers(platform_dns_server_t cb, void *ctx);

/*
 * The resolver has one name server: the operator's, or that of the gateway link (Bluetooth, USB)
 * that carries the traffic. Any thread; none of these waits for the network. 0 or a negative errno.
 */
/* A PDP context's server. During a gateway link it is kept for the link's end. */
int platform_dns_operator(uint32_t addr);
/* The gateway link's server. -EBUSY while another link has the resolver. */
int platform_dns_link_open(uint32_t addr);
/* Back to the operator's last server, or to none. */
void platform_dns_link_close(void);
