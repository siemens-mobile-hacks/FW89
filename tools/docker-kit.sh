#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Translate host paths for Docker. The image entrypoint is tools/kit.py.
set -euo pipefail

die() { echo "docker-kit: $*" >&2; exit 2; }
script=$(realpath "$0")
root=${script%/tools/*}
kit="$root/../FW89-hw"
run=(docker run --rm --user "$(id -u):$(id -g)" -v "$root:/fw89" -e FW89_DOCKER_KIT=1)

launch() {
    docker build -t fw89-kit "$root"
    exec "${run[@]}" fw89-kit --kit /kit "$@"
}

args=()
declare -A dumps=() mounted=()
single='' mode='' selection=''
while (($#)); do
    case $1 in
        --kit|--fullflash)
            [[ $# -ge 2 && $2 != -* ]] || die "$1 needs a path"
            set -- "$1=$2" "${@:3}"
            continue ;;
        --kit=*) kit=${1#*=} ;;
        --fullflash=*)
            file=${1#*=}
            if [[ ! -f $file && $file =~ ^([[:alnum:]]+)=(.+)$ ]]; then
                dumps[FW89_FULLFLASH_${BASH_REMATCH[1]^^}]=${BASH_REMATCH[2]}
            else
                [[ -z $single && -n $file ]] || die 'use MODEL=PATH for multiple phones'
                single=$file
            fi ;;
        --help|-h|--kit-help) launch --help ;;
        --image|--image=*|--board|--board=*) selection=${1%%=*}; args+=("$1") ;;
        --quick|--sdcard|--emu-only) mode=${mode:-hardware}; args+=("$1") ;;
        --flasher-only|--loader-only|--ram-only) mode=generic; args+=("$1") ;;
        *) args+=("$1") ;;
    esac
    shift
done

[[ $kit ]] || die '--kit needs a directory'
[[ ! $single || ${#dumps[@]} == 0 ]] || die 'use MODEL=PATH for multiple phones'
if [[ ! $selection ]]; then
    for key in "${!dumps[@]}"; do args+=(--board "${key##*_}"); done
fi
# Named backups with an explicit board or multiple phones select the hardware kit.
if [[ ! $mode && $selection != --image && ${#dumps[@]} != 0 ]] &&
   [[ $selection == --board || ${#dumps[@]} -gt 1 ]]; then
    mode=hardware
fi
if [[ ! $mode ]]; then
    args+=(--flasher-only)
    mode=generic
fi
if [[ $single ]]; then
    dumps[backup]=$single
elif [[ $mode != generic ]]; then
    for key in "${!FW89_FULLFLASH_@}" "${!FW89_EMU_FULLFLASH_@}" "${!FW89_AUDIO_@}"; do
        dumps[$key]=${dumps[$key]-${!key}}
    done
    if [[ -f $kit/kit.env ]]; then
        while read -r line || [[ $line ]]; do
            [[ $line =~ ^(FW89_(EMU_FULLFLASH|FULLFLASH|AUDIO)_[A-Z0-9]+)[[:space:]]*=[[:space:]]*(.*)$ ]] || continue
            key=${BASH_REMATCH[1]}
            value=${BASH_REMATCH[3]}
            value=${value#\"}; value=${value%\"}
            dumps[$key]=${dumps[$key]-$value}
        done < "$kit/kit.env"
    fi
fi
for key in "${!dumps[@]}"; do
    file=${dumps[$key]}
    [[ $file ]] || continue
    if [[ $file == '~/'* ]]; then file="$HOME/${file:2}"; fi
    [[ -f $file ]] || die "$key: no such file: $file"
    path=$(realpath -- "$file")
    if [[ ! ${mounted[$path]-} ]]; then
        mounted[$path]="/dumps/$key.bin"
        run+=(-v "$path:${mounted[$path]}:ro")
    fi
    if [[ $key == backup ]]; then
        args+=(--fullflash "${mounted[$path]}")
    else
        run+=(-e "$key=${mounted[$path]}")
    fi
done
# NuttX and CMake cache absolute paths. Share only downloaded sources.
mkdir -p -- "$kit" "$root/build/docker"
kit=$(realpath -- "$kit")
run+=(-v "$kit:/kit" -e "DOCKER_KIT_OUTPUT=$kit" -v "$root/build/docker:/fw89/build")
if [[ -f $root/build/osmocom-src/libosmocore/src/core/msgb.c ]]; then
    run+=(-v "$(realpath "$root/build/osmocom-src"):/fw89/build/osmocom-src:ro")
fi
if [[ -d $root/build/agave-source ]]; then
    run+=(-v "$(realpath "$root/build/agave-source"):/fw89/build/agave-source")
fi
if [[ -f $root/.git ]]; then
    common=$(git -C "$root" rev-parse --path-format=absolute --git-common-dir)
    run+=(-v "$common:$common:ro" -v "$root:$root")
fi
launch "${args[@]}"
