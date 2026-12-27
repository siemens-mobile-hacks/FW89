# The PMB8761 BlueMoon is absent from the SGOLD boards

- Phones: s65, s66 and the other SGOLD phones with a BlueMoon
- Status: open, seen in the source and board files of 631b8405c5 (hwdb describes the chip and pins;
  qemu models only the BRF6150)

## What happens

The S65 and S66 boards have no BlueMoon UART and PCM endpoint for the stock's PMB8761 transport. The
boot trace shows OUTPORT `0x02` and an idle USART1.

## What should happen

In the stock, **More Settings → Connectivity → Bluetooth** enables the controller: the reset
transition, the controller's CTS and its HCI replies follow. A model would allow testing the stock's
reset and flow sequence, baud negotiation, wake signals and headset PCM
([../hw/bluetooth-stock.md](../hw/bluetooth-stock.md#bluemoon-transport)).

## Minimal reproducer

```sh
python3 tools/emu/emu.py start s66-bt --device siemens-s66 --flash <copy of S66v34> \
    --gsm off --sim virtual --trace-io USART1,GPIO,PMIC --trace-time
```

## Effect on FW89

`tools/emu/bluemoon_peer.py` plays the controller from outside, with the answers that the stocks' own checks
ask for. What a real one answers stays unproven.
