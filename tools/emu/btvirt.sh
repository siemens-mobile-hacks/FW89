#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
#
# Prints the path of a BlueZ btvirt with private sockets (-s[path]) for the Bluetooth tests
# (doc/bluetooth.md "Virtual peer"): $BTVIRT, build/tools/btvirt here or in the main checkout, the one
# on PATH, or one built from the BlueZ sources of the emulator's QEMU into build/tools/btvirt.
# Without any, says why on stderr and exits 1.
set -u
cd "$(dirname "$0")/../.." || exit 1

usable() {
	[ -n "$1" ] && [ -x "$1" ] && "$1" -h 2>&1 | grep -q -e '-s\[path'
}

main=$(dirname "$(git rev-parse --path-format=absolute --git-common-dir 2>/dev/null)")
for exe in "${BTVIRT:-}" "$PWD/build/tools/btvirt" "$main/build/tools/btvirt" "$(command -v btvirt)"; do
	if usable "$exe"; then
		echo "$exe"
		exit 0
	fi
done

emulator=$(python3 -c 'import sys; sys.path.insert(0, "tools/emu"); import emu; print(emu.EMU)')
src=$(dirname "$(readlink -f "$emulator")")/../qemu/third_party/bluez
if [ ! -f "$src/configure.ac" ]; then
	echo "no btvirt with -s[path], and no BlueZ sources beside the emulator to build one" \
		"(git submodule update --init third_party/bluez in its qemu)" >&2
	exit 1
fi
work=build/btvirt-src log=build/btvirt.log
rm -rf "$work"
mkdir -p build/tools
cp -r "$src" "$work" && rm -rf "$work/.git"
if ! (cd "$work" && ./bootstrap && ./configure --enable-testing --disable-systemd --disable-udev \
	--disable-obex --disable-cups --disable-client --disable-manpages &&
	make -j"$(nproc)" emulator/btvirt) >"$log" 2>&1 || ! usable "$work/emulator/btvirt"; then
	echo "btvirt did not build from the emulator's BlueZ ($log)" >&2
	exit 1
fi
cp "$work/emulator/btvirt" build/tools/btvirt && rm -rf "$work"
echo "$PWD/build/tools/btvirt"
