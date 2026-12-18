/* SPDX-License-Identifier: MIT */
#pragma once

/* The SGOLD2's 32 kHz output: GPIO 61 as ALT1 and CGU_CON2.CLK32K_EN. It feeds the BRF6150 and,
 * on the S75, the W2182 (doc/hw/w2182.md fact 26), so its users are counted: the bit is cleared
 * only when no user holds it. IRQ-safe. */
void hal_clk32_request(void);
void hal_clk32_release(void);
