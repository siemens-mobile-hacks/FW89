/* SPDX-License-Identifier: MIT */
/* Appended to a copy of services/encode/src/m4v.c: search range and half-pel overrides. */
void enc_m4v_tune(void *work, int range, int halfpel);
void enc_m4v_tune(void *work, int range, int halfpel) {
	VideoEncData *v = (VideoEncData *)get(work)->ctrl.videoEncoderData;
	v->encParams->SearchRange = range;
	v->encParams->HalfPel_Enabled = halfpel;
}
