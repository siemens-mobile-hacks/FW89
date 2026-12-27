/* SPDX-License-Identifier: MIT */
/*
 * The SDK's version (sdk/README.md, "Versions"). An app is built against FW89_API_VERSION; the
 * firmware reports its own with fw89_api_version().
 *
 * Packages and .elf programs (D111, sdk/guide.md) import the SDK by name, so a new firmware runs
 * them as long as every name they import is still there and the shared structures they pass
 * agree. Each public structure carries a version, FW89_STRUCT_V_<NAME> next to its definition:
 * raise it on every change to the structure (layout, meaning of a field; gen_api_table.py refuses
 * a changed text at the same version), and the linker on the
 * phone refuses a module built with another version for a function that takes it, unless the
 * firmware still accepts the old one (FW89_STRUCT_MIN_<NAME>, if defined: the oldest version it
 * handles: only when that one's fields lie where they did and it has none more). A function never changes its prototype; a new one gets a new name.
 *
 * A package may also name a minimum SDK version (FW89_REQUIRES("core", "0.47")): the version as
 * "major.minor", compared as numbers.
 */
#pragma once

#define FW89_API_VERSION_MAJOR 0
#define FW89_API_VERSION_MINOR 101
#define FW89_API_VERSION       ((FW89_API_VERSION_MAJOR << 8) | FW89_API_VERSION_MINOR)

/* FW89_API_VERSION of the firmware this runs on. */
unsigned fw89_api_version(void);
