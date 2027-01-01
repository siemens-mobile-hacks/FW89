/* SPDX-License-Identifier: MIT */
#pragma once
#include <sys/socket.h>

#define FAR
#define OK 0

typedef int (*dns_callback_t)(void *arg, struct sockaddr *addr, socklen_t addrlen);
int dns_add_nameserver(const struct sockaddr *addr, socklen_t addrlen);
int dns_del_nameserver(const struct sockaddr *addr, socklen_t addrlen);
int dns_foreach_nameserver(dns_callback_t callback, void *arg);
