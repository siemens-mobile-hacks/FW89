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
 * returns nonzero to stop. How many were passed. The modem's PDP context fills the table
 * (third_party/osmocom/port/nuttx/l23_dns.c).
 */
typedef int (*platform_dns_server_t)(void *ctx, uint32_t addr);
unsigned int platform_dns_servers(platform_dns_server_t cb, void *ctx);
