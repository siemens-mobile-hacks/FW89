# A second Bluetooth search can fail at once: the model and btvirt time inquiries on two clocks

- Phones: el71, s75, s68, e71 (the BRF6150 model with BlueZ's btvirt)
- Status: open, seen in the source of 631b8405c5

## What happens

The BRF6150 model ends an inquiry after 1.28 s times its length on the phone's clock
(`inquiry_timer`, `qemu/hw/bluetooth/brf6150/brf6150.c`) and drops btvirt's own Inquiry Complete.
btvirt times the same inquiry on the host's clock. When the phone's clock runs ahead, FW89's next
Inquiry reaches btvirt while the first is still running (inferred). btvirt accepts the command and
then sends Inquiry Complete with status 0x0C (Command Disallowed), which the model passes on:
`bluetooth: inquiry ended len 1 status 0x0c`.

## What should happen

The model cancels btvirt's inquiry when its own timer ends it, as it does when the number of
responses is reached.

## Minimal reproducer

`test/emu/bluetooth_files_test.py --audio sbc` on a busy host: 3 of 16 and 1 of 16 runs.

## Effect on FW89

FW89 repeats a search that the controller ends with an error 1.5 s later, gives up at the third
error in a row, and leaves Bluetooth on.
