# Third-party components

## Policy

These rules come from [doc/decisions.md](doc/decisions.md) D6.

- **FW89's own code is MIT.**
- **Dependencies are chosen permissive first:** MIT, BSD, Apache-2.0, zlib, ISC, CC0, public
  domain. Fonts may be OFL.
- **GPL-2.0-or-later** is used only when no permissive option exists, and only with the owner's
  agreement. Linked with NuttX (Apache-2.0), it makes the firmware binary GPLv3.
- **GPL-2.0-only** code is never linked into the same binary as NuttX. One exception, by the
  owner's decision (D61): phoneME, the J2ME VM, which makes the image that contains it
  GPL-2.0 as a whole.
- **No Siemens, BenQ or Infineon code or data** is ever committed. The DSP startup stream is read
  from the user's fullflash at build time.
- **Every component is listed here** with its license, its location, and what FW89 uses it for. A
  task that adds a component adds its row in the same commit.
- **Vendored code** that isn't a git submodule keeps its license file next to it and a
  `PROVENANCE` file: upstream URL, revision, local changes.

## Planned components (version 1)

Status "planned" means a roadmap task will add it.

| Component | License | Where | Use | Status |
|---|---|---|---|---|
| Apache NuttX | Apache-2.0 | `third_party/nuttx` (submodule) | Kernel, VFS, vfat glue, MTD, pthreads, mqueues; the network stack (IPv4, TCP, UDP, loopback, DNS client) and its TUN driver (`drivers/net/tun.c`, BSD-3-Clause) | submodule, `nuttx-13.1.1` |
| Dropbear | MIT and BSD-style, public domain (see upstream LICENSE) | NuttX apps netutils/dropbear, fetched and SHA-256 checked by tools/fw89.py | Interactive SSH on Bluetooth PAN | 54ef47adf8c99b422be6a8f694f2866e62f88b9e |
| NuttX apps | Apache-2.0 | `third_party/nuttx-apps` (submodule) | NSH and `ostest` for bring-up; `nshlib` (the shell's commands, D100) in the debug images' console | submodule, `nuttx-13.1.1` |
| pmb887x bsp | MIT | `third_party/bsp` (submodule) | The kit RAM receiver links its startup, UART, watchdog, flasher89 framing, LZ4 and XXH32. Board TOMLs, register data, generated headers (through `hal/regs/pmb887x.h`); reference tests. Short generic sequences adapted in `hal/src/boot/head.S`, `wdt.c`, `clock.c` and `hal/src/usart/usart.c`, attributed in their headers; its test support and EL71 audio driver are linked unchanged into the S0.3 DSP harness `test/emu/el71/dsp-hello` (a test program, not the firmware) | submodule, commit `e0a5937` (the emulator's pin) |
| printf (eyalroz, the bsp's nested submodule) | MIT | `third_party/bsp/third_party/printf` | Pulled in by the bsp's CMake helpers; used by bare-metal test programs (`test/emu/el71/dsp-hello`) and the kit RAM receiver | commit `22318ed` (the bsp's pin), initialised by `run.py` (S0.3) |
| siegsm | MIT | `third_party/siegsm` (submodule) | GSM layer 1, SIM, RF drivers, L1CTL bridge, Osmocom build and NuttX port. The separate upstream licences below apply to the fetched stack. | submodule, commit `f09fc58` |
| sieffs | MIT | `third_party/sieffs` (submodule) | The Siemens file system with read-only SGOLD stock volumes and SGOLD2/ELKA support on `/data` (D67, D68); host tool `tools/sieffsimg` | submodule, commit `ddb92a2` |
| siesexit | MIT | `third_party/siesexit` (submodule) | The stock EXIT region (crash and turn-off log) read and written as the stock does: FW89's crash reports and turn-off records (D101); host tool `siesexit-dump` | submodule, commit `29324f1` |
| LVGL v9 | MIT | `third_party/lvgl` (submodule) | UI toolkit (`ui/`, configured by `ui/port/lv_conf.h`) | submodule, `v9.6.0`, in use (T4.2) |
| libjpeg-turbo | IJG License (its libjpeg API library, all that is vendored; upstream's `LICENSE.md` also carries the Modified BSD License of its TurboJPEG API and build system, not used). This software is based in part on the work of the Independent JPEG Group | `third_party/libjpeg-turbo` (vendored decoder subset, with `PROVENANCE`; FW89's configuration and glue in `fw89/`, upstream files unchanged) | Every JPEG decode: the picture viewer and wallpaper, cover art and folder thumbnails in `services/mediad`, Java's `Image.createImage` in `services/java` (D76's amendment); 8-bit, Huffman and arithmetic, baseline and progressive, no SIMD; replaced TJpgDec R0.03 | 3.2.1 |
| lodepng | zlib | `third_party/lodepng` (vendored, with `PROVENANCE`) | Cover art PNG decode in `services/mediad` (decoder only); not LVGL's bundled copy, see `doc/mediad.md`. Also the UI host tests' screenshots (`test/host/ui`, encoder too; never in the firmware) | `079d5f9` (T5.3) |
| stb_image | MIT (or public domain, Unlicense) | `third_party/stb` (vendored, with `PROVENANCE`) | The picture viewer's GIF (animated), BMP, TGA and PNM decoders in `services/mediad` (`doc/mediad.md`, "Pictures"; D76); its JPEG decoder is not compiled (libjpeg-turbo's is) | v2.34 `1da9ade` |
| SimpleWebP | BSD-3-Clause (with Google's WebP patent grant) | `third_party/simplewebp` (vendored, with `PROVENANCE`; one local bounds fix) | The picture viewer's WebP decoder, lossy and lossless, in `services/mediad` (D76) | 20260718 `749fea4` |
| FFmpeg (libavformat, libavcodec, libavutil) | LGPL-2.1-or-later; a few files IJG, zlib or MIT (`third_party/ffmpeg/NOTICE`). Per part: demuxers mov, avi, flv, matroska, mpegts, mpegps, ogg, and the elementary streams mpegvideo, h264, hevc, m4v, ac3; decoders h264 and hevc (8-bit), mpeg4, h263, h263p, flv, msmpeg4v1-v3, mjpeg, vp8, vp6, vp6f, vp6a, mpeg1video, mpeg2video, theora, msvideo1, aac_fixed, flac, ac3_fixed, PCM and ADPCM; parsers h264, hevc, mpeg4video, h263, vp8, mjpeg, mpegvideo, mpegaudio, aac, ac3, flac, opus, vorbis: all LGPL-2.1-or-later. No GPL file is compiled | `third_party/ffmpeg` (vendored subset, with `PROVENANCE`; eight local patches) | The video player's demuxing and video decoding in `services/video` (D77, `doc/video.md`); linked statically into an image that is GPL-2.0 as a whole already (D61) | 9.1 |
| bzip2 | bzip2-1.0.6 | `third_party/bzip2` | bzip2 decoder for libarchive | 1.0.8 |
| libarchive | BSD-2-Clause and others | `third_party/libarchive` | ZIP reader and writer, TAR, RAR, RAR5, CPIO, raw and compression filters | 3.8.2 |
| zlib | Zlib | `third_party/zlib` | Deflate, inflate and CRC for libarchive | 1.3.2 |
| zstd | BSD-3-Clause | `third_party/zstd` | Zstandard decoder for libarchive | 1.5.7 |
| miniz | MIT | `third_party/miniz` (vendored, with `PROVENANCE`) | Its streaming inflate (tinfl) only: the picture viewer's PNG decoder in `services/mediad` (D76) | 3.1.2 |
| Mbed TLS 3.6.8 | Apache-2.0 (dual-licensed Apache-2.0 OR GPL-2.0-or-later; FW89 takes the Apache-2.0) | `third_party/mbedtls` (submodule); FW89's configuration, build and root bundle generator in `third_party/tls/` and `tools/tls/` | The browser's TLS client (`sdk/src/tls.c` on `fw89/tls.h`): TLS 1.2/1.3 with ECDSA, RSA, ECDHE and AES-GCM, X.509 verified against the Mozilla root bundle; in debug images also the TLS side of the test HTTP server (`fw89 httpd start --tls`) | submodule, `mbedtls-3.6.8` (`82e6999`), in use (HTTPS) |
| Mozilla root certificates, as curl's `cacert.pem` distributes them (Mozilla's NSS of 3 December 2026, 113 certificates) | MPL-2.0 (the bundle's notice, `assets/tls/LICENSE-MPL-2.0.txt`); the certificates are public data | `assets/tls/cacert.pem` (with `PROVENANCE`) | The root bundle the browser's HTTPS verifies a server's chain against, compiled in as DER arrays by `tools/tls/gen_roots.py` | fetched 2026-12-08 (HTTPS) |
| phoneME Feature (Sun's open-source CLDC 1.1 HotSpot VM, MIDP 2.0 and the javacall porting layer) | GPL-2.0-only, with Sun's narrow "Assembly Exception" (it covers only Sun's own designated binary modules, not Apache-2.0 code; `legal/license.txt`, `www/license_mr4.txt`) | `third_party/phoneme` (submodule); FW89's build scripts and port in `third_party/j2me/` and `services/java` | The CLDC 1.1 Java VM for the J2ME host (doc/java.md, D61): the javacall-ported HotSpot VM with the ROMized CLDC class library and PCSL, under FW89's own MIDP 2.0 (MIT). In every image, which is therefore GPL-2.0 as a whole (D61); only a `--no-java` build leaves it out | submodule `magicus/phoneME` (the java.net `phoneme~svn` archive), commit `5a13f65` |
| Helix DNA AAC and MP3 | RPSL-1.0 or RCSL (RealNetworks sources), see also upstream License.txt | `third_party/codec-helix` (submodule) | SGOLD2 AAC-LC and MP3 playback, C and ARM kernels; its `MP3SetDsp()` hooks feed mp3-dsp (D108) | [siemens-mobile-hacks/codec-helix](https://github.com/siemens-mobile-hacks/codec-helix) `dcc932e` |
| PacketVideo MP3 decoder (AOSP `mp3dec`) | Apache-2.0 | `third_party/codecs/pvmp3` (vendored, with `PROVENANCE`) | ARM fallback MP3 decoder (`services/audiod/decoder`); its synthesis window table also feeds `dsp/mp3/tables.py` | `android-16.0.0_r1` (`4b21118`), one local fix (T5.1) |
| PacketVideo AAC decoder (AOSP/OpenCORE `aacdec`) | Apache-2.0 | `third_party/codecs/pvaac` (vendored, with `PROVENANCE`) | ARM fallback AAC-LC, HE-AAC v1/v2 decoder (`services/audiod/decoder`) | `android-2.3.7_r1` (`3f28214`), local fixes (T5.1) |
| opencore-amr | Apache-2.0 | `third_party/codecs/opencore-amr` (vendored decoder subset, with `PROVENANCE`) | AMR-NB fallback (the DSP's mask ROM decoder ranks first, D22) and the AMR-WB decoder | `v0.1.6` (`7dba8c3`), local fixes (T5.1) |
| Tremor (low-memory branch) | BSD-3-Clause | `third_party/codecs/tremor` (vendored, with `PROVENANCE`) | Ogg Vorbis decoder, fixed point | branch `lowmem` (`89a7534`), local fixes (T5.1) |
| libopus (decoder) | BSD-3-Clause, with royalty-free patent licences (`LICENSE`) | `third_party/codecs/opus` (vendored decoder subset, with `PROVENANCE`) | Opus sound in videos, fixed point (`services/video/src/pcm.c`, D77) | 1.5.2 |
| dr_flac | Public domain or MIT-0 | `third_party/codecs/dr_libs` (vendored, with `PROVENANCE`) | ARM fallback FLAC decoder; reference for the DSP decoder | v0.13.5 (`dfbebc3`) (T5.1) |
| SpeexDSP resampler | BSD-3-Clause | `third_party/codecs/speexdsp` (vendored `resample.c` and its headers, with `PROVENANCE`) | Fixed-point resampling to the DSP's 32, 44.1 or 48 kHz (`services/audiod`) | `7a15878` (2025-07-05), unchanged (T5.2) |
| Noto fonts: Noto Sans (with its condensed width), Noto Sans Hebrew, Noto Sans Arabic, Noto Sans JP, Noto Sans KR | SIL OFL 1.1 | `assets/fonts/` (subsets made by `tools/fonts/subset.py`, licenses `OFL-*.txt` and `PROVENANCE` beside them) | The EL71's UI fonts, converted to LVGL fonts at build time (`tools/fonts/build_fonts.py`); the S75 uses pixel fonts (D35) | in use (T4.2); subsets of Noto Sans and Noto Sans JP are also embedded in `doc/ui/mockups/index.html` (T0.3, licenses in `doc/ui/mockups/licenses/`) |
| Ark Pixel Font 10 px and 12 px (release 2026.11.10), 16 px (2026.09.01), proportional, BDF | SIL OFL 1.1 (no Reserved Font Name) | `assets/fonts/pixel/` (subsets made by `tools/fonts/subset.py --pixel`, `OFL-ArkPixel.txt` and `PROVENANCE` beside them; FW89's composed additions `fw89-ark*-extra.bdf`, OFL too) | The S75's text fonts (D35), converted at 1 bpp by `tools/fonts/build_pixel_fonts.py` | in use (T4.2b); subsets also embedded in `doc/ui/mockups/index.html` |
| Fusion Pixel Font 12 px (release 2026.11.10), proportional, BDF, `ja` and `ko` variants; includes glyphs of Ark Pixel, Cubic 11 and Galmuri | SIL OFL 1.1 (its parts: OFL 1.1) | `assets/fonts/pixel/` (subsets, `OFL-FusionPixel.txt`, `OFL-Cubic11.txt`, `OFL-Galmuri.txt`) | The S75's CJK, kana and Hangul fallback (D35) | in use (T4.2b); subset embedded in the mockup page |
| misc-fixed 5x8, 6x12 and 9x15 (Markus Kuhn's `ucs-fonts.tar.gz`) | Public domain | `assets/fonts/pixel/` (subsets, `NOTICE-misc-fixed.txt`) | Compact Terminal (5x8), Hebrew and Arabic (D35) | in use (T4.2b) |
| GNU Unifont 18.0.02, BDF | SIL OFL 1.1 (dual-licensed with GPLv2+; FW89 takes the OFL) | `assets/fonts/pixel/unifont.bdf` (the ten Arabic presentation forms 9x15 lacks, `OFL-Unifont.txt`) | The S75's Arabic (D35) | in use (T4.2b) |
| Phosphor Icons 2.1.1 (`@phosphor-icons/core`) | MIT | `assets/icons/phosphor/` (vendored SVGs, bold and fill) | The EL71's UI icons; the set was chosen in T0.3 (reasons in `doc/ui/README.md`); the S75 uses FW89's pixel art (D35) | in use (T0.3) |
| Viktor89 snowflake (boot image, from SE89 commit `3b6ca34`) | CC0-1.0 | `assets/images/boot/` (with `PROVENANCE`) | Boot and shutdown screens (D20) | in use (T0.3 mockups, T4.2 firmware) |
| fontTools | MIT | host tool (pip, `tools/requirements.txt`) | Subsetting the mockup page's fonts (`tools/ui/mockup_assets.py`) and the UI fonts (`tools/fonts/subset.py`), the icon font (`tools/ui/gen_icons.py`), the glyph check (`tools/fonts/check_glyphs.py`) | in use (T0.3, T4.2) |
| brotli (Python) | MIT | host tool (pip, `tools/requirements.txt`) | WOFF2 compression of the mockup page's fonts (`tools/ui/mockup_assets.py`) | `1.2.1` (T4.2b) |
| lv_font_conv | MIT; its bundled dependencies MIT (bit-buffer, debug, mkdirp, ms, opentype.js, pngjs, string.prototype.codepointat, tiny-inflate), ISC (make-error) and Python-2.0 (argparse) | host tool (`tools/fonts`, npm) | Converting the Noto subsets and the icon font to LVGL fonts | `1.5.3` (T4.2) |
| `@sie-js/serial` and `tsx` | MIT | BSP host dependencies | Kit ram89 transfer, XXH32 and LZ4, and running the BSP serial host | 1.12.0 and 4.23.15 (BSP lockfile) |
| `@sie-js/fw` (node-sie-fw) | MIT; its dependencies MIT (binary-parser, debug, ms, iconv-lite, safer-buffer, luxon) and BSD-3-Clause (moo, sprintf-js) | host tool dependency (`tools/fw89img`, npm) | Listing a stock image's partitions in `fw89img inspect`; not used to build flashes | `1.3.0` (T1.1) |
| smol-toml | BSD-3-Clause | host tool dependency (`tools/fw89img`, npm) | Reading `boards/*.toml` | `1.9.1` (T1.1) |
| tsx (with esbuild) | MIT | host tool dependency (`tools/fw89img`, npm) | Running fw89img's TypeScript on Node | `4.23.15` (T1.1) |
| TypeScript, `@types/node` | Apache-2.0, MIT | host tool dev dependency (`tools/fw89img`, npm) | Typecheck in the host tests | `5.9.3`, `22.20.7` (T1.1) |
| Audio fixture encoders: FFmpeg, LAME, FLAC, vorbis-tools, opencore-amr and vo-amrwbenc (through `test/host/audio/amrtool.c`); optionally fdk-aac's `aac-enc` example for HE-AAC | LGPL/GPL (FFmpeg, LAME), BSD (FLAC, vorbis-tools), Apache-2.0 (opencore-amr, vo-amrwbenc), Fraunhofer FDK license (fdk-aac) | host tools (apt; fdk-aac built by hand, see `doc/audiod-decoders.md`) | Generating the decoder test fixtures (`test/fixtures/audio/gen.sh`) and reference decodes; never linked or shipped | in use (T5.1) |
| Teakra, siemens-mobile-hacks fork (`teak-assembler`, `teak-disassembler`, `pmb887x_dsp_emu`) | MIT | host tools, not vendored: `dsp/tools/build-teakra.sh` fetches and builds them into `build/teakra/` | Assembler and disassembler for FW89's TeakLite code (`dsp/tools/dspasm.py`); nothing from it goes into the firmware | pinned commit `48b078bf` (S0.3) |
| BlueZ `btvirt` | LGPL-2.1-or-later | external host process, `tools/emu/bt_peer.py` | Private virtual BR/EDR controllers for emulator tests | tested with BlueZ `a083e526` from pmb887x-emu `b843c39334` |
| SE89 `tools/emu.py` | MIT (relicensed by its owner for FW89) | `tools/emu/emu.py` | Base of the emulator driver | copied and extended (T0.2) |
| NumPy | BSD-3-Clause | host tool dependency (`tools/requirements.txt`) | WAV analysis and screenshot comparison in `tools/emu/`; the UI's wallpaper and boot image (`tools/ui/gen_images.py`) | `2.3.5` (T0.2) |
| Pillow | MIT-CMU | host tool dependency (`tools/requirements.txt`) | PNG reading and writing in `tools/emu/`; scaling the boot image (`tools/ui/gen_images.py`) | `12.1.1` (T0.2) |

Reference only, never compiled in: minimp4 (CC0), elfloader3-linux.

## Later (not version 1)

| Component | License | Use | Note |
|---|---|---|---|
| OsmocomBB `layer23` (mobile, modem), libosmo-gprs, libosmocore, talloc | layer23 and libosmocore GPL-2.0-or-later with some AGPL-3.0-or-later files (all of layer23's `modem/`); libosmo-gprs AGPL-3.0-or-later with GPL-2.0-or-later CSN.1/RLC parts, LGPL-2.1-only `v42bis.c` and BSD-like `slhc.c`; libosmocore's milenage/kdf GPL-2.0 or BSD (BSD taken); talloc LGPL-3.0-or-later. Nothing GPL-2.0-only is linked (`crc16.c`, `isdnhdlc.c`, `hashtable.h`, `jhash.h` left out) | Telephony upper stack (D30), in all FW89 images: `third_party/siegsm/third_party/osmocom/` is the build and NuttX port (MIT), the sources are fetched at pinned commits by `tools/telephony/fetch_osmocom.py` | A telephony image is AGPL-3.0 as a whole (D30, D66). File-level inventory and pins in [doc/spikes/S8.3-osmocom.md](doc/spikes/S8.3-osmocom.md) |
| libgsm (Debian libgsm1) | TU-Berlin-2.0 | Optional GSM FR encoder for the local MNCC hold and DTMF test | Loaded from the host as `libgsm.so.1`. FW89 ships neither the library nor its sources. |
| Osmocom network elements (osmo-stp, -hlr, -mgw, -msc, -bsc, -bts-virtual, -pcu, -sgsn) and OsmocomBB `virtphy` | AGPL-3.0-or-later and GPL-2.0-or-later | Host test network (`tools/telephony/hostnet/`): the elements from the osmocom-latest apt repository, `virtphy` built from the fetched osmocom-bb with one local patch | Test tools, never linked or shipped (S8.3) |
| phoneME Feature | GPL-2.0-only | J2ME (D16) | In every image by the owner's decision (D61): an image is GPL-2.0 as a whole, and About > Licenses says so (every image has the VM, D66) |

## Patents

Codec patents are not a license question, but the owner should know. MP3 patents have expired;
AAC-LC and AMR are mostly expired but vary by country; Vorbis and FLAC are royalty-free.
