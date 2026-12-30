# The SK65's board has a data cable that can't be unplugged

- Phones: sk65, sk65ru
- Status: open at hwdb 6f8befb, seen in the board file and in FW89

## What happens

`board/siemens-sk65.toml` has a USB connector that switches VBUS and the USB data pair. Its `[gpio.inputs]` fix `AC_RX = 1` and `AC_CTS = 0`, a
DCA-510 data cable, and `--accessory none` changes nothing. A phone with a data cable doesn't enter deep
sleep, neither with the stock's rule nor in FW89.

## What should happen

The connector of the S65's board (`include/mixins/siemens-accessory-lumberg.toml`), so that `--accessory`
works.

## Minimal reproducer

```sh
python3 tools/emu/emu.py start sk65 --device siemens-sk65 --flash <an FW89 SK65 flash> --rw --serial \
    --sim none --accessory none
python3 tools/emu/emu.py serial sk65 --send 'fw89 power-info\r' --expect 'veto=2'
```

## Effect on FW89

The tests that need a phone without a cable add switchable accessory pins to the connector in a board file of their own
(`device_of()` in `tools/re/stock_accessory.py`; used by `test/emu/sgold_sleep_test.py`).
