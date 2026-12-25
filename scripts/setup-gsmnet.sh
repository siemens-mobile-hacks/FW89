#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
#
# Sets up the Osmocom GSM/GPRS network of tools/gsmnet/gsmnet.py on a fresh development VM
# (doc/gsm-test-network.md, "What it needs"): checks that the kernel has SCTP and TUN, installs Osmocom's
# packages and the emulator's runtime libraries, lets osmo-ggsn make apn0, routes its pool out,
# and builds the patched osmo-sgsn into build/gsmnet-sgsn/. Idempotent; the routing part is lost on
# every guest boot, so rerun it after a restart. Needs passwordless sudo.
#
# Then: python3 tools/gsmnet/gsmnet.py start --sgsn build/gsmnet-sgsn/osmo-sgsn

set -euo pipefail
cd "$(dirname "$0")/.."

readonly OSMOCOM_REPO=https://downloads.osmocom.org/packages/osmocom:/latest/xUbuntu_26.04
readonly KEYRING=/usr/share/keyrings/osmocom-latest.gpg
readonly GGSN_POOL=172.16.32.0/24
readonly BTS=${PMB887X_BTS:-/workspace/pmb887x-emu-latest/bts}
readonly SGSN_PATCH=$BTS/patches/osmo-sgsn-llc-ui-command.patch
readonly SGSN_DIR=build/gsmnet-sgsn

readonly OSMOCOM_PACKAGES=(osmo-bsc osmo-bts-trx osmo-cbc osmo-ggsn osmo-hlr osmo-mgw osmo-msc
	osmo-pcu osmo-stp osmo-sgsn)
# What pmb887x-emu's qemu-system-arm links against beyond a minimal image.
readonly EMULATOR_LIBS=(libcapstone5 libslirp0 libcacard0 libgtk-3-0t64 libaio1t64 libpulse0)

log() { printf 'setup-gsmnet: %s\n' "$*"; }
die() { printf 'setup-gsmnet: %s\n' "$*" >&2; exit 1; }

apt_install() {
	local missing=()
	for p in "$@"; do
		dpkg-query -W -f='${Status}' "$p" 2>/dev/null | grep -q 'install ok installed' || missing+=("$p")
	done
	((${#missing[@]})) || return 0
	log "installing ${missing[*]}"
	sudo DEBIAN_FRONTEND=noninteractive apt-get install -y -qq --no-install-recommends "${missing[@]}"
}

check_kernel() {
	python3 -c 'import socket; socket.socket(socket.AF_INET, socket.SOCK_STREAM, 132)' 2>/dev/null ||
		die "the kernel has no SCTP (CONFIG_IP_SCTP=y): osmo-msc and osmo-cbc can't run"
	[[ -c /dev/net/tun ]] || die "no /dev/net/tun: osmo-ggsn can't make apn0"
	sudo ip tuntap add dev gsmnetprobe mode tun 2>/dev/null ||
		die "TUNSETIFF is refused even as root (no CAP_NET_ADMIN): osmo-ggsn can't make apn0"
	sudo ip link del gsmnetprobe
}

install_packages() {
	sudo apt-get update -qq
	apt_install ca-certificates curl gpg iproute2 iptables libcap2-bin "${EMULATOR_LIBS[@]}"
	check_kernel
	if [[ ! -s $KEYRING ]]; then
		curl -fsS "$OSMOCOM_REPO/Release.key" | gpg --dearmor | sudo tee "$KEYRING" >/dev/null
	fi
	local list=/etc/apt/sources.list.d/osmocom-latest.list
	local want="deb [signed-by=$KEYRING] $OSMOCOM_REPO/ ./
deb-src [signed-by=$KEYRING] $OSMOCOM_REPO/ ./"
	if [[ "$(cat "$list" 2>/dev/null)" != "$want" ]]; then
		printf '%s\n' "$want" | sudo tee "$list" >/dev/null
		sudo apt-get update -qq
	fi
	apt_install "${OSMOCOM_PACKAGES[@]}"
}

setup_ggsn() {
	local ggsn
	ggsn=$(command -v osmo-ggsn)
	getcap "$ggsn" | grep -q cap_net_admin || sudo setcap cap_net_admin+ep "$ggsn"
	sudo sysctl -qw net.ipv4.ip_forward=1
	sudo iptables -t nat -C POSTROUTING -s "$GGSN_POOL" -j MASQUERADE 2>/dev/null ||
		sudo iptables -t nat -A POSTROUTING -s "$GGSN_POOL" -j MASQUERADE
}

# The stock phones can't attach to GPRS without the bts project's SGSN patch (§3). The patch is
# read from the emulator's checkout, not copied: that project has no licence.
build_sgsn() {
	local version built
	version=$(dpkg-query -W -f='${Version}' osmo-sgsn)
	[[ -f $SGSN_PATCH ]] || die "no $SGSN_PATCH (set PMB887X_BTS to the emulator's bts/ checkout)"
	built="$version $(sha256sum <"$SGSN_PATCH")"
	if [[ -x $SGSN_DIR/osmo-sgsn && "$(cat "$SGSN_DIR/version" 2>/dev/null)" == "$built" ]]; then
		return 0
	fi
	log "building osmo-sgsn $version with $(basename "$SGSN_PATCH")"
	apt_install dpkg-dev
	sudo DEBIAN_FRONTEND=noninteractive apt-get build-dep -y -qq osmo-sgsn >/dev/null
	rm -rf "$SGSN_DIR"
	mkdir -p "$SGSN_DIR/src"
	(
		cd "$SGSN_DIR/src"
		apt-get source -qq "osmo-sgsn=$version"
		cd osmo-sgsn-*/
		patch -p1 <"$SGSN_PATCH"
		DEB_BUILD_OPTIONS="nocheck nodoc" dpkg-buildpackage -b -uc -us -j"$(nproc)" >../build.log 2>&1 ||
			die "osmo-sgsn build failed, see $SGSN_DIR/src/build.log"
		cd ..
		dpkg-deb -x osmo-sgsn_*.deb extract
	)
	cp "$SGSN_DIR/src/extract/usr/bin/osmo-sgsn" "$SGSN_DIR/osmo-sgsn"
	printf '%s\n' "$built" >"$SGSN_DIR/version"
}

install_packages
setup_ggsn
build_sgsn
log "ready: python3 tools/gsmnet/gsmnet.py start --sgsn $SGSN_DIR/osmo-sgsn"
