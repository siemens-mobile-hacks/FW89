#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
#
# Installs FW89's toolchain: arm-none-eabi-gcc with newlib, g++ (host tools such as the DSP
# assembler, dsp/tools/build-teakra.sh), JDK 8 and the 32-bit host compilers (the Java VM is in
# every image: tools/java/build_phoneme.py, doc/java.md), CMake, Ninja, genromfs, Perl, the
# Python venv in .venv/ (tools/requirements.txt), checks Node and pnpm, and installs the TypeScript
# tools' dependencies (tools/fw89img/node_modules, tools/fonts/node_modules: lv_font_conv).
# Idempotent: rerun it whenever the container has lost packages.

set -euo pipefail
cd "$(dirname "$0")/.."

# package:probe pairs; a package is (re)installed when it is not installed or its probe fails.
readonly APT_PACKAGES=(
	"gcc-arm-none-eabi:command arm-none-eabi-gcc"
	"libnewlib-arm-none-eabi:file /usr/lib/arm-none-eabi/newlib/libc.a"
	"g++:command g++"
	"cmake:command cmake"
	"ninja-build:command ninja"
	"genromfs:command genromfs"
	"kconfig-frontends-nox:command kconfig-tweak"
	"python3-venv:python import ensurepip, venv"
	"perl:command perl"
	# Memory card fixtures and fsck (test/fixtures/card/gen.py, T3.4).
	"dosfstools:command mkfs.vfat"
	"mtools:command mcopy"
	"nodejs:command node"
	"node-corepack:command corepack"
	# Codec host tests (T5.1): C++ for the PacketVideo decoders, the ARM runs under qemu-arm,
	# and host-only encoders and reference decoders for the fixtures (never linked or shipped).
	"g++:command g++"
	"qemu-user:command qemu-arm"
	"ffmpeg:command ffmpeg"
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
)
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
		python) python3 -c "$arg" 2>/dev/null ;;
		# A 32-bit program compiles and links: the compilers with their multilib files.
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
	"$compiler" -m32 "$dir/probe.$ext" -o "$dir/probe" 2>/dev/null && "$dir/probe"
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
	pnpm --dir tools/fw89img install --frozen-lockfile --silent || die "pnpm install failed in tools/fw89img"
	log "tools/fw89img: dependencies installed"
	pnpm --dir tools/fonts install --frozen-lockfile --silent || die "pnpm install failed in tools/fonts"
	log "tools/fonts: lv_font_conv installed"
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
setup_venv
check_node
install_node_tools
check_cross_compiler
log "cmake $(cmake --version | head -n1 | cut -d' ' -f3), ninja $(ninja --version)," \
	"genromfs $(command -v genromfs), perl $(perl -e 'print $^V')"
log "done"
