#!/bin/sh
# SPDX-License-Identifier: MIT
# Builds the comparison's tools in WORK (after fetch.sh): qemu-arm with TCG plugins and the
# markcount plugin, libvpx's VP8 encoder (host and ARM926, plain C, realtime only), and
# codecbench for the host and for the ARM926 under qemu-arm (newlib semihosting). The vendored
# encoders are built at -O2 -marm, as the image builds its codecs.
#   tools/video/reccodecs/build.sh WORK
set -e
T=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$T/../../.." && pwd)
W=$(cd "$1" && pwd)
AVC=$W/dl/pvavc/media/libstagefright/codecs/avc
PVM=$ROOT/third_party/codecs/pvm4venc
ENC=$ROOT/services/encode
VPXOPT="--target=generic-gnu --disable-vp9 --disable-vp8-decoder --enable-vp8-encoder
	--disable-examples --disable-tools --disable-docs --disable-unit-tests --disable-multithread
	--enable-realtime-only --disable-webm-io --disable-libyuv"

if [ ! -x "$W/qemu-build/qemu-arm" ]; then
	mkdir -p "$W/qemu-build"
	(cd "$W/qemu-build" && "$W"/dl/qemu/qemu-*/configure --target-list=arm-linux-user \
		--enable-plugins --disable-docs --disable-werror --disable-rust --disable-tools \
		> configure.log && make -j"$(nproc)" qemu-arm > make.log)
fi
gcc -shared -fPIC -O2 -I"$(echo "$W"/dl/qemu/qemu-*/include/qemu)" $(pkg-config --cflags glib-2.0) \
	"$T/markcount.c" -o "$W/markcount.so"

if [ ! -f "$W/vpx-x86/libvpx.a" ]; then
	mkdir -p "$W/vpx-x86"
	(cd "$W/vpx-x86" && "$W/dl/libvpx/configure" $VPXOPT > configure.log && make -j"$(nproc)" > make.log)
fi
if [ ! -f "$W/vpx-arm/libvpx.a" ]; then
	mkdir -p "$W/vpx-arm"
	# newlib's uint32_t is unsigned long, libvpx's prototypes say unsigned int: the same ABI on
	# ARM, so int32.h makes them agree.
	(cd "$W/vpx-arm" && CROSS=arm-none-eabi- CFLAGS="-mcpu=arm926ej-s -marm -include $T/int32.h" \
		LDFLAGS=--specs=rdimon.specs "$W/dl/libvpx/configure" $VPXOPT --disable-runtime-cpu-detect \
		--disable-pic > configure.log && CROSS=arm-none-eabi- make -j"$(nproc)" > make.log)
fi

mkdir -p "$W/obj"
python3 -I "$T/patch_avc_zeromv.py" "$AVC/enc/src/motion_est.cpp" "$W/obj/avc_motion_est_x.cpp"
cp "$ENC/src/m4v.c" "$W/obj/m4v_x.c" && cat "$T/m4v_tune.c" >> "$W/obj/m4v_x.c"
PVDEF="-include $T/pvdefs.h -Dsimd_sad_mb=avc_simd_sad_mb"

build() { # name cc cxx flags codecflags ldflags vpxdir
	name=$1 CC=$2 CXX=$3 FL=$4 CFL=$5 LDF=$6 VPX=$7
	O=$W/obj/$name
	mkdir -p "$O"
	for f in "$PVM"/src/*.cpp; do
		$CXX $FL $CFL -w -fwrapv -fno-exceptions -fno-rtti -DBX_RC -I"$PVM/include" -I"$PVM/src" \
			-c "$f" -o "$O/m4v_$(basename "$f" .cpp).o" &
	done
	for f in $(ls "$AVC"/enc/src/*.cpp | grep -v /motion_est.cpp) "$W/obj/avc_motion_est_x.cpp" \
		"$AVC"/common/src/*.cpp "$T/pvavc_tune.cpp"; do
		$CXX $FL $CFL -w -fwrapv -fno-exceptions -fno-rtti $PVDEF -I"$AVC/enc/src" \
			-I"$AVC/common/include" -c "$f" -o "$O/avc_$(basename "$f" .cpp).o" &
	done
	wait
	$CC $FL $CFL -std=gnu17 -I"$ENC/include" -I"$PVM/include" -I"$PVM/src" -c "$W/obj/m4v_x.c" \
		-o "$O/m4v_x.o"
	$CC $FL $CFL -std=gnu17 -I"$ENC/include" -I"$ROOT/third_party/minih264" -w -c "$ENC/src/h264.c" \
		-o "$O/h264.o"
	$CC $FL $CFL -std=gnu17 -I"$ENC/include" -DWITH_PVAVC -DWITH_VP8 $PVDEF -I"$AVC/enc/src" \
		-I"$AVC/common/include" -I"$W/dl/libvpx" -I"$VPX" -c "$T/codecbench.c" -o "$O/codecbench.o"
	$CXX $FL $LDF -o "$W/codecbench-$name" "$O"/*.o "$VPX/libvpx.a" -lm \
		-Wl,-Map="$W/codecbench-$name.map"
}

build x86 gcc g++ "-g" "-O2" "" "$W/vpx-x86"
build arm arm-none-eabi-gcc arm-none-eabi-g++ \
	"-mcpu=arm926ej-s -mfloat-abi=soft -marm -include $T/int32.h" "-O2 -DPV_ARM_GCC_V5" \
	"--specs=rdimon.specs -Wl,-Ttext-segment=0x100000" "$W/vpx-arm"
echo built
