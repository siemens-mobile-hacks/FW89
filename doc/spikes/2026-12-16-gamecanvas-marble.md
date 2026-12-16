# GameCanvas snapshots on the EL71

Marble Madness (JAR SHA-256 prefix `2c59859518e8`) repeatedly submits
the entire 240 × 320 frame. The VM's Java screen and the UI's frame are
independent snapshots. They must both be updated before the synchronous
flush returns, including for a small or off-centre rectangle. The UI
can hold its frame while the display controller is reading it.

## Replay

Relink the same EL71 debug archives at 079f7850 with the control and
candidate frame.c. Use a new data image for each run. Set
`PMB887X_MEMORY_TIMING=1` and confirm the setting in QEMU's environment.
After END release wait three seconds and send `fw89 test-cfg hold=1 noanim=1`,
then launch the JAR using `fw89 j2me run`. Collect 35 one-second windows
of PC samples with a 2 ms pause, taking screenshots after even-numbered
windows (zero-based). Send kp_enter for 120 ms after windows 15, 18,
21, 24, 27, 30 and 33. Reset gfx-stats after window 20 and read it after
the final window. All four matched runs reached the first level's
countdown. Each java_write accounted for 76,800 pixels.

| Image SHA-256 prefix | Writes | Mean write µs | Displayed frames | Window ms |
| --- | ---: | ---: | ---: | ---: |
| `b05bb336c2b0` control | 214 | 9028 | 163 | 13638 |
| `b05bb336c2b0` control | 221 | 9077 | 170 | 13972 |
| `0ddcc4b7d301` sequential | 241 | 7253 | 171 | 14119 |
| `0ddcc4b7d301` sequential | 239 | 7184 | 171 | 14018 |

ba3e8cac uses the existing copy_pixels block loop once for each
destination. This took about 20% less time per write than alternating
between two destinations every four pixels. The displayed rate stayed
near 12 fps. This test does not establish an improvement in displayed
frame rate or hardware performance.

## Other trials and checks

ARM block transfers with address writeback for eight pixels averaged
9,131 µs. Unrolling to 16 and 32 pixels gave 9,035 and 9,050 µs in the
matched replays. Two library memcpy calls averaged 23,797 µs. Kept
the C block copies. A temporary qemu-arm harness ran the compiled
ARM926 game_pixels symbol for lengths 0 through 321 and all combinations
of three independent zero-to-three-word offsets, then a full 76,800
pixels. It checked both destinations, untouched edges and input in
20,609 cases. The sanitizer host test includes a partial flush with two
blocks and a two-pixel tail while the untouched row differs between
the two snapshots.
