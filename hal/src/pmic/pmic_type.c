/* SPDX-License-Identifier: MIT */
/*
 * The stock firmware's PMIC types and the values it writes per type (doc/hw/pmic.md facts 16,
 * 24-36), from the board's descriptor (boards/<board>.toml [[pmic.stock]], D84). No I/O: the
 * RAM-boot allow-list (pmic_allow.c) and the host tests use it as it is.
 */
#include <stdbool.h>
#include <stdint.h>

#include <board.h>
#include <hal/pmic.h>

/* Fact 16: the stock's decode of the identification's model and vendor bits. */
static uint8_t decode(uint8_t id) {
	switch (id & 0x87u) {
		case 0x84:
			return 0;
		case 0x04:
			return 1;
		case 0x85:
			return 2;
		case 0x05:
			return 3;
		case 0x86:
			return 4;
		case 0x06:
			return 5;
		default:
			return HAL_PMIC_TYPE_UNKNOWN;
	}
}

/* The board's entry for a type its stock knows, else NULL. */
static const struct fw89_board_pmic_stock *entry(uint8_t type) {
	const struct fw89_board *b = fw89_board();

	if (type >= 8)
		return NULL;
	for (unsigned int i = 0; i < b->pmic_stock_count; i++)
		if (b->pmic_stock[i].types & (1u << type))
			return &b->pmic_stock[i];
	return NULL;
}

uint8_t hal_pmic_type_of(uint8_t id) {
	uint8_t type = decode(id);

	return entry(type) ? type : HAL_PMIC_TYPE_UNKNOWN;
}

const struct fw89_board_pmic_stock *hal_pmic_stock_for(uint8_t type) {
	const struct fw89_board_pmic_stock *e = entry(type);
	const struct fw89_board *b = fw89_board();

	/* boardgen puts the entry for an identification the stock doesn't know last (fact 35). */
	return e ? e : &b->pmic_stock[b->pmic_stock_count - 1];
}
