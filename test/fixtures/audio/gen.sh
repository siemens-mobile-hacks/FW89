#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
#
# Generates the audio decoder fixtures (T5.1) into OUTDIR from synthetic signals: a chirp
# sweep, tones, short noise bursts (transients), background noise and a silent gap, mono and
# stereo, 8-48 kHz. Nothing is downloaded and nothing generated is committed.
#
#   gen.sh OUTDIR
#
# Tools (host only, never linked or shipped; see doc/development.md): ffmpeg, lame, flac,
# oggenc, python3, and optionally $AMRTOOL (AMR fixtures, built by test/host/audio from the
# system's opencore-amr and vo-amrwbenc) and $AACENC_HE (HE-AAC fixtures, see below). Missing
# optional tools only leave their fixtures out; the tests skip them.
set -euo pipefail

out=${1:?usage: gen.sh OUTDIR}
here=$(cd "$(dirname "$0")" && pwd)
for tool in AMRTOOL AACENC_HE; do
	if [ -n "${!tool:-}" ]; then
		printf -v "$tool" %s "$(realpath "${!tool}")"
	fi
done
mkdir -p "$out"
cd "$out"

ff() { ffmpeg -nostdin -v error -y "$@"; }

# src RATE CHANNELS SECONDS NAME: the synthetic signal as 16-bit WAV.
src() {
	local r=$1 ch=$2 d=$3 name=$4 left right
	left="(0.35*sin(2*PI*(40*t+($r*0.45-40)*t*t/(2*$d)))+0.25*lt(mod(t,0.37),0.012)*(2*random(0)-1)+0.05*(2*random(1)-1))*not(between(t,1.2,1.5))"
	right="(0.3*sin(2*PI*440*t)+0.2*sin(2*PI*1234.5*t)*sin(2*PI*0.7*t)+0.25*lt(mod(t+0.1,0.29),0.012)*(2*random(2)-1)+0.05*(2*random(3)-1))*not(between(t,1.2,1.5))"
	if [ "$ch" = 1 ]; then
		ff -f lavfi -i "aevalsrc=exprs='$left':s=$r:d=$d" -c:a pcm_s16le "$name"
	else
		ff -f lavfi -i "aevalsrc=exprs='$left|$right':s=$r:d=$d" -c:a pcm_s16le "$name"
	fi
}

mkdir -p src
src 44100 2 5 src/44k_st.wav
src 48000 2 5 src/48k_st.wav
src 32000 2 4 src/32k_st.wav
src 24000 2 4 src/24k_st.wav
src 22050 1 4 src/22k_mo.wav
src 16000 1 4 src/16k_mo.wav
src 12000 1 4 src/12k_mo.wav
src 11025 2 4 src/11k_st.wav
src 8000 1 4 src/8k_mo.wav
src 44100 2 120 src/44k_st_long.wav

# --- WAV: bit-exact against FFmpeg ----------------------------------------------------------
cp src/44k_st.wav wav_pcm16_44k_st.wav
cp src/8k_mo.wav wav_pcm16_8k_mo.wav
ff -i src/22k_mo.wav -c:a pcm_u8 wav_pcm8_22k_mo.wav
ff -i src/48k_st.wav -c:a pcm_s24le wav_pcm24_48k_st.wav   # WAVE_FORMAT_EXTENSIBLE
ff -i src/32k_st.wav -c:a pcm_s32le wav_pcm32_32k_st.wav
ff -i src/8k_mo.wav -c:a pcm_alaw wav_alaw_8k_mo.wav
ff -i src/8k_mo.wav -c:a pcm_mulaw wav_mulaw_8k_mo.wav
ff -i src/22k_mo.wav -c:a adpcm_ima_wav wav_ima_22k_mo.wav
ff -i src/44k_st.wav -c:a adpcm_ima_wav wav_ima_44k_st.wav
ff -i src/16k_mo.wav -c:a pcm_s16le -metadata title="LIST chunk first" -metadata artist=FW89 \
	wav_list_16k_mo.wav

# --- FLAC: bit-exact --------------------------------------------------------------------------
flac -s -f -8 src/44k_st.wav -o flac_16_44k_st.flac
flac -s -f --no-seektable src/22k_mo.wav -o flac_noseek_22k_mo.flac
ff -i src/48k_st.wav -c:a flac -sample_fmt s32 -bits_per_raw_sample 24 flac_24_48k_st.flac
ff -i src/8k_mo.wav -c:a flac flac_16_8k_mo.flac
python3 "$here/variants.py" id3 flac_16_8k_mo.flac flac_id3_8k_mo.flac
# Every channel assignment, LPC up to order 32 (outside the subset), fixed predictors only,
# 8-bit samples, and flacgen.py's streams of rarely used coding choices (the DSP decoder, T5.1d).
ff -i src/44k_st.wav -c:a flac -ch_mode left_side flac_ls_44k_st.flac
ff -i src/44k_st.wav -c:a flac -ch_mode right_side flac_rs_44k_st.flac
ff -i src/32k_st.wav -c:a flac -ch_mode indep flac_indep_32k_st.flac
flac -s -f --lax -l 32 -b 4608 -r 8 src/48k_st.wav -o flac_lpc32_48k_st.flac
flac -s -f -0 src/24k_st.wav -o flac_fixed_24k_st.flac
ff -i src/22k_mo.wav -c:a pcm_u8 src/22k_mo_u8.wav
flac -s -f src/22k_mo_u8.wav -o flac_8_22k_mo.flac
python3 "$here/flacgen.py" .

# --- MP3: lame and FFmpeg's libmp3lame --------------------------------------------------------
lame --quiet -b 128 src/44k_st.wav mp3_cbr128_44k_st.mp3            # Info + LAME tag
lame --quiet -V 2 src/48k_st.wav mp3_vbr_48k_st.mp3                 # Xing + LAME tag
lame --quiet -b 64 -m m src/32k_st.wav mp3_cbr64_32k_mo.mp3
lame --quiet -V 5 src/22k_mo.wav mp3_mpeg2_22k_mo.mp3
lame --quiet -V 4 src/24k_st.wav mp3_mpeg2_24k_st.mp3
lame --quiet -b 32 src/16k_mo.wav mp3_mpeg2_16k_mo.mp3
lame --quiet -b 16 src/8k_mo.wav mp3_mpeg25_8k_mo.mp3
lame --quiet -V 6 src/11k_st.wav mp3_mpeg25_11k_st.mp3
lame --quiet -b 32 src/12k_mo.wav mp3_mpeg25_12k_mo.mp3
lame --quiet -t -b 160 src/44k_st.wav mp3_noxing_44k_st.mp3          # no header frame
lame --quiet -V 3 --tt "ID3v2 in front" --ta FW89 --add-id3v2 --pad-id3v2-size 3000 \
	src/44k_st.wav mp3_id3v2_44k_st.mp3
python3 "$here/variants.py" id3v1 mp3_id3v2_44k_st.mp3 mp3_id3both_44k_st.mp3
ff -i src/44k_st.wav -c:a libmp3lame -q:a 4 mp3_lavc_vbr_44k_st.mp3
python3 "$here/variants.py" vbri mp3_noxing_44k_st.mp3 mp3_vbri_44k_st.mp3
lame --quiet -V 4 src/44k_st_long.wav mp3_vbr_long_44k_st.mp3        # > 1 MiB: estimated seeks
lame --quiet -b 128 src/44k_st_long.wav mp3_cbr_long_44k_st.mp3

# --- AAC: FFmpeg's encoder (LC; FFmpeg 8 no longer encodes LTP) ---------------------------
# Perceptual noise substitution is off except in aac_pns_*: PNS bands are noise that every
# decoder generates differently, so those files are only checked for level.
aac() { ff -i "$1" -c:a aac -aac_pns 0 "${@:2}"; }
aac src/44k_st.wav -b:a 128k aac_lc_44k_st.m4a
aac src/44k_st.wav -b:a 128k -movflags +faststart aac_lc_fast_44k_st.m4a
python3 "$here/variants.py" co64 aac_lc_44k_st.m4a aac_lc_co64_44k_st.m4a
aac src/48k_st.wav -b:a 160k aac_lc_48k_st.aac
aac src/22k_mo.wav -b:a 48k aac_lc_22k_mo.m4a
aac src/8k_mo.wav -b:a 24k aac_lc_8k_mo.aac
aac src/44k_st_long.wav -b:a 96k aac_lc_long_44k_st.aac
# ADIF, the container of the phones' own .aac ringtones: the ADTS fixtures' raw data blocks
# behind one ADIF header.
python3 "$here/variants.py" adif aac_lc_48k_st.aac aac_adif_48k_st.aac
python3 "$here/variants.py" adif aac_lc_8k_mo.aac aac_adif_8k_mo.aac
python3 "$here/variants.py" adif aac_lc_long_44k_st.aac aac_adif_long_44k_st.aac
aac src/44k_st_long.wav -b:a 96k aac_lc_long_44k_st.m4a
ff -i src/44k_st.wav -c:a aac -b:a 96k aac_pns_44k_st.m4a
# HE-AAC: no packaged encoder makes it (Ubuntu's fdk-aac has SBR and PS removed). With
# AACENC_HE set to fdk-aac's aac-enc example (aac-enc [-t AOT] [-r BITRATE] IN.wav OUT.aac,
# ADTS out), the HE-AAC v1/v2 fixtures are made too; FFmpeg remuxes one into M4A.
if [ -n "${AACENC_HE:-}" ] && [ -x "$AACENC_HE" ]; then
	"$AACENC_HE" -t 5 -r 48000 src/44k_st.wav aac_he_44k_st.aac >/dev/null
	"$AACENC_HE" -t 29 -r 32000 src/44k_st.wav aac_hev2_44k_st.aac >/dev/null
	"$AACENC_HE" -t 5 -r 24000 src/22k_mo.wav aac_he_22k_mo.aac >/dev/null
	ff -i aac_he_44k_st.aac -c copy aac_he_44k_st.m4a
	ff -i aac_hev2_44k_st.aac -c copy aac_hev2_44k_st.m4a
fi

# --- Vorbis: oggenc and FFmpeg's libvorbis ---------------------------------------------------
oggenc -Q -q 4 src/44k_st.wav -o ogg_q4_44k_st.ogg
oggenc -Q -q 0 src/22k_mo.wav -o ogg_q0_22k_mo.ogg
oggenc -Q -q 2 src/8k_mo.wav -o ogg_q2_8k_mo.ogg
ff -i src/48k_st.wav -c:a libvorbis -q:a 6 ogg_lavc_48k_st.ogg
oggenc -Q -q 3 src/32k_st.wav -o chain_a.ogg
oggenc -Q -q 5 src/32k_st.wav -o chain_b.ogg
cat chain_a.ogg chain_b.ogg > ogg_chained_32k_st.ogg
rm chain_a.ogg chain_b.ogg
oggenc -Q -q 3 src/44k_st_long.wav -o ogg_long_44k_st.ogg

# --- AMR: opencore-amr (NB) and vo-amrwbenc (WB) through amrtool -------------------------------
if [ -n "${AMRTOOL:-}" ] && [ -x "$AMRTOOL" ]; then
	ff -i src/8k_mo.wav -f s16le src/8k_mo.raw
	ff -i src/16k_mo.wav -f s16le src/16k_mo.raw
	"$AMRTOOL" enc-nb 7 0 src/8k_mo.raw amr_122.amr
	"$AMRTOOL" enc-nb 0 0 src/8k_mo.raw amr_475.amr
	"$AMRTOOL" enc-nb 4 1 src/8k_mo.raw amr_dtx_740.amr
	"$AMRTOOL" enc-wb 8 0 src/16k_mo.raw awb_2385.awb
	"$AMRTOOL" enc-wb 0 0 src/16k_mo.raw awb_660.awb
	"$AMRTOOL" enc-wb 2 1 src/16k_mo.raw awb_dtx_1265.awb
fi

# --- Not audio, or not decodable: must fail cleanly ------------------------------------------
: > bad_empty.mp3
head -c 3000 /dev/zero > bad_zeros.wav
python3 "$here/variants.py" noise 20000 bad_noise.mp3
ff -i src/44k_st.wav -c:a mp2 -f mp2 bad_layer2_44k_st.mp3

rm -rf src
echo "gen.sh: $(ls | wc -l) fixtures in $out"
