# The S68 board has two keys the phone lacks

- Phone(s): s68
- Emulator: /workspace/pmb887x-emu, commit ef7555cf19 (qemu 96ef1208ad, bsp e0a5937)
- Found by: S68 bring-up (D69)
- Status: fixed in bsp ed6d39f6 ("bsp: correct EL71 and S68 board data"); FW89 follows it from bsp
  43e8e23, and the S68 key-log golden no longer has the two keys

## What happens

`bsp/lib/data/board/siemens-s68.toml` maps `MUSIC` to [1,6] and `PLAY_PAUSE` to [2,6], so with
`--device siemens-s68` the QEMU keys F5 and F6 press switches at those matrix points.

## What should happen

The S68's keypad has no switches at [1,6] and [2,6]: the schematic shows the OPERATOR, TASK and
CUSTOMER keys as not fitted ([../hw/board-s68.md](../hw/board-s68.md), "Keypad"). The board
should have no keys there. Its side keys are right: the stock S68's key-code table (the one the
running stock selects, A03B8060 in S68v52) gives [1,10] 0x0E, [2,10] 0x0D, [3,10] 0x14 and
[4,10] 0x15, the codes behind the bsp names VOLUME_DOWN, VOLUME_UP, CAMERA and PTT.

## Minimal reproducer

```sh
grep -n 'keys\.' /workspace/pmb887x-emu/bsp/lib/data/board/siemens-s68.toml
```

## Effect on FW89

None on the firmware: `boards/s68.toml` gives no role to either key. `test/emu/key_log.py` presses
every key of the bsp's matrix, so the S68 golden has events for two keys a real S68 can't send.
