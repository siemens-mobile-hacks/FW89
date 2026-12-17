#!/bin/sh
# SPDX-License-Identifier: MIT
set -eu
cd "$(dirname "$0")/../.."
for board in s66 el71 s75 s68; do
    out=build/uart-probe/$board
    cmake -S hal/uart_probe -B "$out" -G Ninja -DBOARD=siemens-$board
    cmake --build "$out" --parallel 4
    cp "$out/probe.bin" "build/uart-probe/$board.bin"
done
