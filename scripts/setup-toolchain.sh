#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
#
# Installs FW89's toolchain: arm-none-eabi-gcc with newlib, g++ (host tools such as the DSP
# assembler, dsp/tools/build-teakra.sh), JDK 8 and the 32-bit host compilers (the Java VM is in
# every image: tools/java/build_phoneme.py, doc/java.md; 32-bit programs that the kernel cannot
# run itself go through qemu-i386, by binfmt_misc), CMake, Ninja, genromfs, Perl, the
# Python venv in .venv/ (tools/requirements.txt), checks Node and pnpm, and installs the TypeScript
# tools' dependencies (tools/fw89img/node_modules, tools/fonts/node_modules: lv_font_conv).
# Idempotent: rerun it whenever the container has lost packages.

set -euo pipefail
cd "$(dirname "$0")/.."

# package:probe pairs; a package is (re)installed when it is not installed or its probe fails.
readonly APT_PACKAGES=(
	"gcc-arm-none-eabi:command arm-none-eabi-gcc"
	"libnewlib-arm-none-eabi:file /usr/lib/arm-none-eabi/newlib/libc.a"
	"libstdc++-arm-none-eabi-dev:file /usr/include/newlib/c++" # Agave
	"g++:command g++"
	"cmake:command cmake"
	"pkg-config:command pkg-config"
	"zlib1g-dev:file /usr/include/zlib.h" # JNI bridge for the M3G host test
	"ninja-build:command ninja"
	# tools/fw89.py compiles through it when present: a fresh NuttX tree rebuilds every object.
	"ccache:command ccache"
	"genromfs:command genromfs"
	# NuttX apps unpacks and patches the pinned Dropbear archive.
	"curl:command curl"
	"unzip:command unzip"
	"patch:command patch"
	"kconfig-frontends-nox:command kconfig-tweak"
	"python3-venv:python import ensurepip, venv"
	"perl:command perl"
	# Memory card fixtures and fsck (test/fixtures/card/gen.py).
	"dosfstools:command mkfs.vfat"
	"mtools:command mcopy"
	"nodejs:command node"
	"node-corepack:command corepack"
	# Codec host tests: C++ for the PacketVideo decoders, the ARM runs under qemu-arm,
	# and host-only encoders and reference decoders for the fixtures (never linked or shipped).
	"g++:command g++"
	"qemu-user:command qemu-arm"
	"ffmpeg:command ffmpeg"
	# The emulator plays camera_input.py's PNG-in-AVI clip through GStreamer.
	"gstreamer1.0-tools:command gst-inspect-1.0"
	"gstreamer1.0-plugins-base:gst appsink videoconvert decodebin"
	"gstreamer1.0-plugins-good:gst avidemux pngdec"
	"lame:command lame"
	"flac:command flac"
	"vorbis-tools:command oggenc"
	"libopencore-amrnb-dev:file /usr/include/opencore-amrnb/interf_enc.h"
	"libopencore-amrwb-dev:file /usr/include/opencore-amrwb/dec_if.h"
	"libvo-amrwbenc-dev:file /usr/include/vo-amrwbenc/enc_if.h"
	# The Java VM, in every image (doc/java.md): phoneME's classes are compiled with JDK 8 and
	# its generators are 32-bit host programs.
	"openjdk-8-jdk-headless:file /usr/lib/jvm/java-8-openjdk-amd64/jre/lib/rt.jar"
	"gcc-multilib:c32 int main(void) { return 0; }"
	"g++-multilib:cxx32 int main() { return 0; }"
	# The 32-bit generators run through qemu-i386 where the kernel cannot execute them itself
	# (setup_32bit).
	"qemu-user:command qemu-i386"
)
# binfmt_misc's entry for 32-bit x86 ELF programs: run them with qemu-i386 (as qemu-user-binfmt's
# does; F opens the interpreter once, so the entry works in other namespaces and chroots).
readonly BINFMT_DIR=/proc/sys/fs/binfmt_misc
readonly BINFMT_I386=':qemu-i386:M::\x7fELF\x01\x01\x01\x00\x00\x00\x00\x00\x00\x00\x00\x00\x02\x00\x03\x00:\xff\xff\xff\xff\xff\xfe\xfe\x00\xff\xff\xff\xff\xff\xff\xff\xff\xfe\xff\xff\xff:/usr/bin/qemu-i386:OCF'
readonly NODE_MIN_MAJOR=20
# pnpm 12 does not run under Ubuntu's corepack 0.24; this is used only when pnpm doesn't start.
readonly PNPM_FALLBACK=pnpm@10.34.9

log() { echo "setup-toolchain: $*"; }
die() { echo "setup-toolchain: error: $*" >&2; exit 1; }

as_root() {
	if [ "$(id -u)" -eq 0 ]; then
		"$@"
	elif command -v sudo >/dev/null; then
		sudo "$@"
	else
		die "need root (or sudo) for: $*"
	fi
}

probe() {
	local kind=${1%% *} arg=${1#* }
	case $kind in
		command) command -v "$arg" >/dev/null ;;
		file) [ -e "$arg" ] ;;
		gst)
			local element
			for element in $arg; do
				gst-inspect-1.0 "$element" >/dev/null 2>&1 || return 1
			done
			;;
		python) python3 -c "$arg" 2>/dev/null ;;
		# A 32-bit program compiles and links: the compilers with their multilib files. (Running it
	# is setup_32bit's: a kernel without IA32 emulation is not a broken package.)
		c32) multilib_probe c "$arg" ;;
		cxx32) multilib_probe c++ "$arg" ;;
	esac
}

multilib_probe() {
	local lang=$1 src=$2 compiler=gcc ext=c dir
	[ "$lang" != c++ ] || compiler=g++ ext=cpp
	dir=tmp/setup-toolchain/$lang
	mkdir -p "$dir"
	printf '%s\n' "$src" >"$dir/probe.$ext"
	"$compiler" -m32 "$dir/probe.$ext" -o "$dir/probe" 2>/dev/null
}

install_apt_packages() {
	local entry package missing=()
	for entry in "${APT_PACKAGES[@]}"; do
		package=${entry%%:*}
		if ! dpkg-query -W -f='${db:Status-Status}' "$package" 2>/dev/null | grep -qx installed \
			|| ! probe "${entry#*:}"; then
			missing+=("$package")
		fi
	done
	if [ ${#missing[@]} -eq 0 ]; then
		log "apt packages: all present"
		return
	fi
	log "apt packages to install: ${missing[*]}"
	as_root env DEBIAN_FRONTEND=noninteractive apt-get update -q
	as_root env DEBIAN_FRONTEND=noninteractive apt-get install -y -q --reinstall "${missing[@]}"
	for entry in "${APT_PACKAGES[@]}"; do
		if ! dpkg-query -W -f='${db:Status-Status}' "${entry%%:*}" 2>/dev/null | grep -qx installed \
			|| ! probe "${entry#*:}"; then
			die "apt installed ${entry%%:*}, but its probe still fails: \"${entry#*:}\""
		fi
	done
}

# The Java VM's generators and the preverifier are 32-bit x86 host programs (doc/java.md).
# gcc-multilib only builds them: running them needs either the kernel's IA32 emulation or, where
# the kernel has none (a VM whose kernel is built without CONFIG_IA32_EMULATION: the binary then
# dies with "Exec format error"), binfmt_misc running them with qemu-i386. That registration is
# not persistent (it lives in the kernel and is lost at every restart of the machine or VM), so
# a 32-bit program is run here every time and the entry is made when it does not start.
setup_32bit() {
	local dir=tmp/setup-toolchain/run32
	mkdir -p "$dir"
	printf '%s\n' '#include <stdio.h>' 'int main(void) { puts("32-bit ok"); return 0; }' >"$dir/probe.c"
	gcc -m32 "$dir/probe.c" -o "$dir/probe" || die "gcc -m32 cannot build a program"
	if "$dir/probe" >/dev/null 2>&1; then
		log "32-bit programs: start (the kernel runs them itself)"
		return
	fi
	log "32-bit programs do not start (Exec format error: the kernel has no IA32 emulation): registering qemu-i386 with binfmt_misc"
	if ! grep -qs " $BINFMT_DIR " /proc/mounts; then
		as_root mkdir -p "$BINFMT_DIR"
		as_root mount -t binfmt_misc binfmt_misc "$BINFMT_DIR" \
			|| die "cannot mount binfmt_misc ($BINFMT_DIR); 32-bit programs cannot run without it"
	fi
	# An entry can't be changed: -1 written to its own file removes it, "register" makes a new one.
	if [ -e "$BINFMT_DIR/qemu-i386" ]; then
		echo -1 | as_root tee "$BINFMT_DIR/qemu-i386" >/dev/null
	fi
	printf '%s\n' "$BINFMT_I386" | as_root tee "$BINFMT_DIR/register" >/dev/null
	"$dir/probe" >/dev/null 2>&1 \
		|| die "32-bit programs still do not start through qemu-i386; see $BINFMT_DIR/qemu-i386"
	log "32-bit programs: run through qemu-i386 (binfmt_misc; rerun this script after a restart)"
}

setup_venv() {
	if ! .venv/bin/python -c "import sys" 2>/dev/null; then
		log "creating .venv"
		rm -rf .venv
		python3 -m venv .venv
	fi
	.venv/bin/pip install -q --disable-pip-version-check -r tools/requirements.txt
	log "venv: $(.venv/bin/python --version), $(.venv/bin/pip freeze | tr '\n' ' ')"
}

check_node() {
	local major
	major=$(node -p 'process.versions.node.split(".")[0]')
	[ "$major" -ge "$NODE_MIN_MAJOR" ] || die "Node $(node --version) is older than $NODE_MIN_MAJOR"
	if ! pnpm --version >/dev/null 2>&1; then
		log "pnpm does not start; installing $PNPM_FALLBACK through corepack"
		command -v pnpm >/dev/null || as_root corepack enable pnpm
		corepack install -g "$PNPM_FALLBACK"
		pnpm --version >/dev/null 2>&1 || die "pnpm still does not start"
	fi
	log "node $(node --version), pnpm $(pnpm --version)"
}

install_node_tools() {
	local tool
	for tool in tools/fw89img tools/fonts; do
		# A worktree may link another tree's modules, which pnpm would remove first.
		if [ -L "$tool/node_modules" ] && [ -d "$tool/node_modules" ]; then
			log "$tool: linked to $(readlink "$tool/node_modules")"
			continue
		fi
		pnpm --dir "$tool" install --frozen-lockfile --silent || die "pnpm install failed in $tool"
		log "$tool: dependencies installed"
	done
}

check_cross_compiler() {
	local dir=tmp/setup-toolchain
	mkdir -p "$dir"
	cat > "$dir/probe.c" <<-'EOF'
		#include <stdlib.h>
		#include <string.h>
		volatile int result;
		void _start(void) {
			char buf[16];
			memset(buf, 0, sizeof(buf));
			strcpy(buf, "42");
			result = (int)strtol(buf, NULL, 10) + (int)strlen(buf);
			for (;;) {
			}
		}
	EOF
	arm-none-eabi-gcc -mcpu=arm926ej-s -marm -std=c17 -O2 --specs=nano.specs -nostartfiles \
		"$dir/probe.c" -o "$dir/probe.elf" || die "arm-none-eabi-gcc cannot link against newlib"
	log "$(arm-none-eabi-gcc --version | head -n1); newlib-nano link ok"
}

install_apt_packages
setup_32bit
setup_venv
check_node
install_node_tools
check_cross_compiler
log "cmake $(cmake --version | head -n1 | cut -d' ' -f3), ninja $(ninja --version)," \
	"genromfs $(command -v genromfs), perl $(perl -e 'print $^V')"
log "done"
