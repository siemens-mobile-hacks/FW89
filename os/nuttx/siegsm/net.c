/* SPDX-License-Identifier: MIT */
/* SieGSM's network port (siegsm/port/net.h) on NuttX: a PDP context's DNS servers go to the
 * resolver. */
#include <string.h>

#include <platform/net.h>
#include <siegsm/port/net.h>

int siegsm_net_dns_server(const uint8_t addr[4]) {
	uint32_t server;

	memcpy(&server, addr, sizeof(server));
	return platform_dns_operator(server);
}
