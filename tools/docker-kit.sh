#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Translate host paths for Docker. The image entrypoint is tools/kit.py.
set -euo pipefail

die() { echo "docker-kit: $*" >&2; exit 2; }
script=$(realpath "$0")
root=${script%/tools/*}
kit="$root/../FW89-hw"
run=(docker run --rm --user "$(id -u):$(id -g)" -v "$root:/fw89" -e FW89_DOCKER_KIT=1)
if [[ -f $root/.git ]]; then
    # Linked worktrees and submodules use absolute paths to Git metadata.
    common=$(git -C "$root" rev-parse --path-format=absolute --git-common-dir)
    run+=(-v "$common:$common:ro" -v "$root:$root")
fi

args=()
declare -A dumps=() mounted=()
single='' hardware='' generic='' board='' help=''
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
        --help|-h|--kit-help) help=1 ;;
        --board|--board=*) board=1; args+=("$1") ;;
        --quick|--sdcard|--emu-only) hardware=1; args+=("$1") ;;
        --flasher-only|--loader-only|--ram-only) generic=1; args+=("$1") ;;
        *) args+=("$1") ;;
    esac
    shift
done

if [[ $help ]]; then
    args=(--help)
else
    [[ $kit ]] || die '--kit needs a directory'
    [[ ! $single || ${#dumps[@]} == 0 ]] || die 'use MODEL=PATH for multiple phones'
    if [[ ! $board ]]; then
        for key in "${!dumps[@]}"; do args+=(--board "${key##*_}"); done
    fi
    # Keep the hardware workflow for multiple named backups or a named backup with --board.
    if (( ${#dumps[@]} > 1 )) || [[ $board && ${#dumps[@]} != 0 ]]; then hardware=1; fi
    if [[ ! $hardware && ! $generic ]]; then
        args+=(--flasher-only)
        generic=1
    fi
    # Only hardware builds need host configuration. Never execute kit.env as shell code.
    if [[ ! $generic && ! $single ]]; then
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
    if [[ $single ]]; then dumps[backup]=$single; fi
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
    mkdir -p -- "$kit"
    run+=(-v "$(realpath -- "$kit"):/kit")
fi

docker build -t fw89-kit "$root"
exec "${run[@]}" fw89-kit --kit /kit "${args[@]}"
