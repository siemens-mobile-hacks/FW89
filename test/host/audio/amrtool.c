/* SPDX-License-Identifier: MIT */
/*
 * amrtool: AMR fixtures and the reference decode, built against the system's opencore-amr and
 * vo-amrwbenc (host tools only; FW89 itself uses the vendored decoder).
 *
 *   amrtool enc-nb MODE DTX IN.raw OUT.amr   8 kHz mono s16 in, MODE 0-7 (4.75-12.2 kbit/s)
 *   amrtool enc-wb MODE DTX IN.raw OUT.awb   16 kHz mono s16 in, MODE 0-8 (6.6-23.85 kbit/s)
 *   amrtool dec IN OUT.raw                   reference decode of an .amr or .awb file
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <opencore-amrnb/interf_dec.h>
#include <opencore-amrnb/interf_enc.h>
#include <opencore-amrwb/dec_if.h>
#include <vo-amrwbenc/enc_if.h>

static const uint8_t nb_size[16] = {13, 14, 16, 18, 20, 21, 27, 32, 6, 1, 1, 1, 1, 1, 1, 1};
static const uint8_t wb_size[16] = {18, 24, 33, 37, 41, 47, 51, 59, 61, 6, 1, 1, 1, 1, 1, 1};

static int encode(int wb, int mode, int dtx, const char *in, const char *outp) {
	FILE *fi = fopen(in, "rb"), *fo = fopen(outp, "wb");
	int16_t pcm[320];
	uint8_t frame[64];
	size_t n = wb ? 320 : 160;

	if (!fi || !fo)
		return 1;
	fputs(wb ? "#!AMR-WB\n" : "#!AMR\n", fo);
	void *st = wb ? E_IF_init() : Encoder_Interface_init(dtx);
	while (fread(pcm, sizeof(int16_t), n, fi) == n) {
		int len = wb ? E_IF_encode(st, mode, pcm, frame, dtx)
		             : Encoder_Interface_Encode(st, (enum Mode)mode, pcm, frame, 0);
		if (len > 0)
			fwrite(frame, 1, (size_t)len, fo);
	}
	if (wb)
		E_IF_exit(st);
	else
		Encoder_Interface_exit(st);
	fclose(fi);
	fclose(fo);
	return 0;
}

static int decode(const char *in, const char *outp) {
	FILE *fi = fopen(in, "rb"), *fo = fopen(outp, "wb");
	char magic[9];
	uint8_t frame[64];
	int16_t pcm[320];

	if (!fi || !fo || fread(magic, 1, 6, fi) != 6)
		return 1;
	int wb = memcmp(magic, "#!AMR-", 6) == 0;
	if (wb && (fread(magic + 6, 1, 3, fi) != 3 || memcmp(magic, "#!AMR-WB\n", 9) != 0))
		return 1;
	if (!wb && memcmp(magic, "#!AMR\n", 6) != 0)
		return 1;
	void *st = wb ? D_IF_init() : Decoder_Interface_init();
	for (;;) {
		memset(frame, 0, sizeof(frame));
		if (fread(frame, 1, 1, fi) != 1)
			break;
		unsigned size = (wb ? wb_size : nb_size)[(frame[0] >> 3) & 0xF];
		if (size > 1 && fread(frame + 1, 1, size - 1, fi) != size - 1)
			break;
		int bfi = !(frame[0] & 0x04);
		if (wb)
			D_IF_decode(st, frame, pcm, bfi);
		else
			Decoder_Interface_Decode(st, frame, pcm, bfi);
		fwrite(pcm, sizeof(int16_t), wb ? 320 : 160, fo);
	}
	if (wb)
		D_IF_exit(st);
	else
		Decoder_Interface_exit(st);
	fclose(fi);
	fclose(fo);
	return 0;
}

int main(int argc, char **argv) {
	if (argc == 6 && strcmp(argv[1], "enc-nb") == 0)
		return encode(0, atoi(argv[2]), atoi(argv[3]), argv[4], argv[5]);
	if (argc == 6 && strcmp(argv[1], "enc-wb") == 0)
		return encode(1, atoi(argv[2]), atoi(argv[3]), argv[4], argv[5]);
	if (argc == 4 && strcmp(argv[1], "dec") == 0)
		return decode(argv[2], argv[3]);
	fprintf(stderr, "usage: amrtool enc-nb|enc-wb MODE DTX IN.raw OUT | dec IN OUT.raw\n");
	return 2;
}
