#!/bin/sh
# SPDX-License-Identifier: MIT
# Fetches the recording-codec comparison's inputs into WORK/dl (D140, amendment "recording
# codecs compared"): PacketVideo's H.264 encoder (AOSP, Apache-2.0, the last revision before its
# removal), libvpx (BSD-3-Clause), a vanilla qemu for qemu-arm with TCG plugins (GPL-2.0, host
# tool only), and the Xiph "derf" test clips (not committed anywhere).
#   tools/video/reccodecs/fetch.sh WORK
set -e
W=$1
mkdir -p "$W/dl"
cd "$W/dl"
if [ ! -d pvavc ]; then
	git clone -q --filter=blob:none --no-checkout https://android.googlesource.com/platform/frameworks/av aosp-av
	# 58e7a269 "Remove old software avc encoder" (2017-03-16) deleted it: take its parent.
	git -C aosp-av archive efb7b9b26b966f6440bc8c5126c78c46090bf590 media/libstagefright/codecs/avc |
		(mkdir pvavc && tar xf - -C pvavc)
	rm -rf aosp-av
fi
if [ ! -d libvpx ]; then
	git clone -q --depth 1 --branch v1.15.2 https://chromium.googlesource.com/webm/libvpx libvpx
	test "$(git -C libvpx rev-parse HEAD)" = d168454ecd099805c675d4a98c66f4891373302a
fi
if [ ! -d qemu ]; then
	mkdir qemu
	curl -sSfL -o qemu/qemu.tar.xz https://download.qemu.org/qemu-10.1.2.tar.xz
	python3 -c "import tarfile; tarfile.open('qemu/qemu.tar.xz').extractall('qemu', filter='tar')"
	rm qemu/qemu.tar.xz
fi
mkdir -p derf
for s in akiyo foreman mobile; do
	for z in qcif cif; do
		[ -f derf/${s}_$z.y4m ] || curl -sSfL -o derf/${s}_$z.y4m https://media.xiph.org/video/derf/y4m/${s}_$z.y4m
	done
done
echo fetched
