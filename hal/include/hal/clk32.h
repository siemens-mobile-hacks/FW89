/* SPDX-License-Identifier: MIT */
#pragma once

/* The PMB's 32 kHz output: GPIO 61 as ALT1 and CGU_CON2.CLK32K_EN. It feeds the Bluetooth chip, the
 * S75's W2182 (doc/hw/w2182.md fact 26) and the SGOLD display bridge (doc/hw/sgold-s66-card.md
 * fact 38), so its users are counted: the bit is cleared only when no user holds it. IRQ-safe. */
void hal_clk32_request(void);
void hal_clk32_release(void);
