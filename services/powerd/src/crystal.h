/* SPDX-License-Identifier: MIT */
#pragma once

/* At a board temperature in 0.1 K, or 0 when there is none. Nothing while the GSM radio is on. */
void crystal_tune(int dk);
