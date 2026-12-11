/* SPDX-License-Identifier: MIT */
/*
 * The SDK's version (sdk/README.md, "Versions"). An app is built against FW89_API_VERSION; the
 * firmware reports its own with fw89_api_version().
 *
 * While the major version is 0 the API may change with every minor version, so an app built
 * against 0.x runs only on firmware with the same 0.x. From 1.0 on, a minor version only adds:
 * an app built against 1.m runs on any 1.n with n >= m.
 */
#pragma once

#define FW89_API_VERSION_MAJOR 0
#define FW89_API_VERSION_MINOR 14
#define FW89_API_VERSION       ((FW89_API_VERSION_MAJOR << 8) | FW89_API_VERSION_MINOR)

/* FW89_API_VERSION of the firmware this runs on. */
unsigned fw89_api_version(void);
