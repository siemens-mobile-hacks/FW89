/* SPDX-License-Identifier: MIT */
/*
 * What changes with every build (tools/buildinfo.py), once in the image and in its first erase
 * block, whose header changes with every build too: an update leaves the other blocks alone.
 */
#pragma once

extern const char ui_build_commit[]; /* "1a2b3c4", "1a2b3c4+" with changes, or "unknown" */
extern const char ui_build_date[];   /* "2026-12-25" */
