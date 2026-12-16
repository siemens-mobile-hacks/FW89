/* ------------------------------------------------------------------
 * Copyright (C) 1998-2009 PacketVideo
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either
 * express or implied.
 * See the License for the specific language governing permissions
 * and limitations under the License.
 * -------------------------------------------------------------------
 */
/*
------------------------------------------------------------------------------

   PacketVideo Corp.
   MP3 Decoder Library

   Filename: pvmp3_poly_phase_synthesis.cpp


     Date: 09/21/2007

------------------------------------------------------------------------------
 REVISION HISTORY


 Description:

------------------------------------------------------------------------------
 INPUT AND OUTPUT DEFINITIONS

  Input
    tmp3dec_chan   *pChVars,          decoder state structure per channel
    int32          numChannels,       number of channels
    e_equalization equalizerType,     equalization mode
    int16          *outPcm            pointer to the PCM output data

  Output
    int16          *outPcm            pointer to the PCM output data

------------------------------------------------------------------------------
 FUNCTION DESCRIPTION

    polyphase synthesis
    Each time the subband samples for all 32 polyphase subbands of one
    channel have been calculated, they can be applied to the synthesis
    subband filter and 32 consecutive audio samples can be calculated

------------------------------------------------------------------------------
 REQUIREMENTS


------------------------------------------------------------------------------
 REFERENCES

 [1] ISO MPEG Audio Subgroup Software Simulation Group (1996)
     ISO 13818-3 MPEG-2 Audio Decoder - Lower Sampling Frequency Extension

------------------------------------------------------------------------------
 PSEUDO-CODE

------------------------------------------------------------------------------
*/


/*----------------------------------------------------------------------------
; INCLUDES
----------------------------------------------------------------------------*/

#include "pvmp3_poly_phase_synthesis.h"
#include "pvmp3_tables.h"
#include "pvmp3_polyphase_filter_window.h"
#include "pv_mp3dec_fxd_op.h"
#include "pvmp3_dec_defs.h"
#include "pvmp3_dct_16.h"
#include "pvmp3_equalizer.h"
#include "mp3_mem_funcs.h"


/*----------------------------------------------------------------------------
; MACROS
; Define module specific macros here
----------------------------------------------------------------------------*/


/*----------------------------------------------------------------------------
; DEFINES
; Include all pre-processor statements here. Include conditional
; compile variables also.
----------------------------------------------------------------------------*/

/*----------------------------------------------------------------------------
; LOCAL FUNCTION DEFINITIONS
; Function Prototype declaration
----------------------------------------------------------------------------*/

/*----------------------------------------------------------------------------
; LOCAL STORE/BUFFER/POINTER DEFINITIONS
; Variable declaration - defined here and used outside this module
----------------------------------------------------------------------------*/

/*----------------------------------------------------------------------------
; EXTERNAL FUNCTION REFERENCES
; Declare functions defined elsewhere and referenced in this module
----------------------------------------------------------------------------*/

/*----------------------------------------------------------------------------
; EXTERNAL GLOBAL STORE/BUFFER/POINTER REFERENCES
; Declare variables used in this module but defined elsewhere
----------------------------------------------------------------------------*/


/*----------------------------------------------------------------------------
; FUNCTION CODE
----------------------------------------------------------------------------*/

/* FW89: process two adjacent time slots per column load. */
#ifdef PV_ARM_GCC_V5
extern "C" void pvmp3_split_flat(const int32 *work, int32 *out);
#endif

void pvmp3_poly_phase_synthesis(tmp3dec_chan   *pChVars,
                                int32          numChannels,
                                e_equalization equalizerType,
                                int16          *outPcm,
                                int (*window)(const int32 *, const int32 *, int16 *, int, unsigned *))
{
    /* FW89: the flat equalizer just transposes the subband samples.
     * Gather each pair of slots while doing the first DCT butterfly. */
#ifdef PV_ARM_GCC_V5
    if (!window && equalizerType == flat)
    {
        for (int32 band = 0; band < FILTERBANK_BANDS; band += 2)
            pvmp3_split_flat(&pChVars->work_buf_int32[band],
                             &pChVars->circ_buffer[544 - (band << 5)]);
    }
    else
#endif
        pvmp3_equalizer(pChVars->circ_buffer,
                        equalizerType,
                        pChVars->work_buf_int32);


    /* FW89: keep the most recent 15 raw rows on ARM while the DSP owns
     * their DCTs. A stolen bank, a partial command or a low-water switch
     * to ARM must rebuild those rows as well as the current granule. */
    if (!window || window(pChVars->circ_buffer, pqmfSynthWin, outPcm, numChannels,
                          &pChVars->fw89_history))
    {
        int32 rows = FILTERBANK_BANDS + (pChVars->fw89_history ? 15 : 0);
        pChVars->fw89_history = 0;
        for (int32 i = 0; i < rows; ++i)
        {
            int32 *inData = &pChVars->circ_buffer[i << 5];
#ifdef PV_ARM_GCC_V5
            if (window || equalizerType != flat || i >= FILTERBANK_BANDS)
#endif
                pvmp3_split(&inData[16]);
            pvmp3_dct_16(&inData[16], 0);
            pvmp3_dct_16(inData, 1);
            pvmp3_merge_in_place_N32(inData);
        }
        for (int32 band = 0; band < FILTERBANK_BANDS; ++band)
            pvmp3_polyphase_filter_window(&pChVars->circ_buffer[544 - (band << 5)],
                                          outPcm + (band << 5) * numChannels, numChannels);
    }

    pv_memmove(&pChVars->circ_buffer[576],
               pChVars->circ_buffer,
               480*sizeof(*pChVars->circ_buffer));

}



