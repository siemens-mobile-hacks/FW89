/* SPDX-License-Identifier: MIT */
/*
 * The firmware's SDK table for loadable apps (sdk/fw89_api_table.h). Nothing refers to it in v1,
 * so the image leaves it out; compiling it checks every member against its function.
 */
#include "fw89_api_table.h"

const struct fw89_api fw89_api = FW89_API_TABLE_INIT;
