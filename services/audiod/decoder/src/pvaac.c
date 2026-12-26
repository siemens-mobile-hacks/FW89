/* SPDX-License-Identifier: MIT */
#include "arm_codecs.h"

const struct dec_pvaac dec_pvaac = {PVMP4AudioDecoderGetMemRequirements,
        PVMP4AudioDecoderInitLibrary, PVMP4AudioDecoderConfig, PVMP4AudioDecodeFrame};
