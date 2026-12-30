# The SK65 keypad reports volume events from other keys

- Phones: SK65
- Status: open, reproduced on pmb887x-emu 5ce5b26bc7 (qemu 09e814446e, hwdb 6f8befb)

## What happens

Tapping numeric 5 on an emulated SK65 running stock v50 queues `C7` on press and `47 C9` on
release. Stock reads these bytes from the COP8's I²C event register `20` at A09DFD3C. `C9` is a
volume-up press. FW89 also sees these extra transitions. Its keypad sweep observes `C1 49` and
`41 C9` when tapping QWERTY Z, which include a volume-up release and press respectively.

## What should happen

Each independent contact should report its own transitions. The SK65 matrix puts numeric 5 at
`[2, 6]`, QWERTY Z at `[2, 0]`, and volume-up on the separate ground contact at `[2, 10]`.
The corresponding COP8 codes are in [the SK65 board facts](../hw/sgold-sk65.md) facts 4 and 5.

## Minimal reproducer

```sh
python3 tools/emu/emu.py start sk65-ghost --device siemens-sk65 --flash "$FW89_FULLFLASH_SK65" \
    --rw --serial --sim none --trace-io I2C --trace-time
python3 tools/emu/emu.py wait sk65-ghost --seconds 7
python3 tools/emu/emu.py mon sk65-ghost sendkey 5 300
python3 tools/emu/emu.py wait sk65-ghost --seconds 1
python3 tools/emu/emu.py stop sk65-ghost
rg '000000C7|0000C947' build/run/sk65-ghost/trace.log
```

At 7.051976 s stock reads `000000C7` from `I2C_RTB`. At 7.331976 s it reads `0000C947`.
The bytes in RTB are ordered from least to most significant.

## Effect on FW89

The SK65 `phone-smoke` and `sgold-disk` checks require exactly one press and one release for each
key. Extra volume events fail the check. The boot-time End release and menu navigation work.
