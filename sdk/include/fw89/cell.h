/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum fw89_cell_band {
	FW89_CELL_BAND_GSM900,
	FW89_CELL_BAND_DCS1800,
	FW89_CELL_BAND_PCS1900,
	FW89_CELL_BAND_GSM850,
	FW89_CELL_BAND_NONE = 0xFF
};
#define FW89_CELL_MAX_NEIGHBORS     8
#define FW89_STRUCT_V_CELL_NEIGHBOR 1
struct fw89_cell_neighbor {
	uint16_t arfcn;   /* the channel's number */
	uint8_t band;     /* enum fw89_cell_band */
	uint8_t bsic;     /* 0xFF: unknown */
	int8_t level_dbm; /* -128: unknown */
};

#define FW89_STRUCT_V_CELL 1
struct fw89_cell {
	bool found; /* false: no cell, the rest is empty */
	bool mnc_has_3_digits;
	uint16_t mcc, mnc, lac, cell_id;
	uint16_t arfcn;
	uint8_t band;     /* enum fw89_cell_band */
	uint8_t bsic;     /* 0xFF: unknown */
	int8_t level_dbm; /* -128: unknown */
	uint8_t timing_advance;
	uint8_t neighbor_count;
	struct fw89_cell_neighbor neighbors[FW89_CELL_MAX_NEIGHBORS];
};

/* Returns the serving cell and neighbors. -ENOTCONN sets found to false. -ENOSYS indicates a build
 * without telephony. */
int fw89_cell_get(struct fw89_cell *out);

#ifdef __cplusplus
}
#endif
