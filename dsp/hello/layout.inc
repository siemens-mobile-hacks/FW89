// SPDX-License-Identifier: MIT
// Layout of the S0.3 hello routines (doc/spikes/S0.3-dsp-toolchain.md). The same addresses work on
// the EL71 and the S75: FW89 code starts at P:1A5E (doc/decisions.md D22).

.equ FW89_CODE 1A5E			// resident code, loaded with WRITE_PROG after the BRANCH
.equ FW89_OVERLAY 1B00			// overlay slot shared by the command 54 variants
.equ ROUTE_HELLO_SUM 1FE4		// trampoline of ID 53: P:1FC0 + 2 * (53 - 35)
.equ ROUTE_HELLO_OVERLAY 1FE6		// trampoline of ID 54
.equ HELLO_MAX_WORDS 001A		// 26 values after the count fill a 28-word pipe
