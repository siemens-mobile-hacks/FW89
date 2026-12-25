/* SPDX-License-Identifier: MIT */
#include "arm_codecs.h"

const struct dec_pvmp3 dec_pvmp3 = {pvmp3_decoderMemRequirements, pvmp3_InitDecoder,
        pvmp3_framedecoder, pvmp3_resetDecoder};
