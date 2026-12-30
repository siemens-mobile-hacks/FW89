/* SPDX-License-Identifier: MIT */
#pragma once

#include <fw89/system/url.h>

#define MARKET_DEFAULT_URL "https://fw89.siepatch.dev"

int market_endpoint_parse(struct url *base, const char *text);
int market_endpoint_request(struct url *out, const struct url *base, const char *path);
