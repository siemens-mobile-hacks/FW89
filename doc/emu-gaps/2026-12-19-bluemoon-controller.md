# PMB8761 BlueMoon is absent from the SGOLD emulator

- Stock examples — S65 and S66
- Emulator — `/workspace/pmb887x-emu-latest/build/pmb887x-emu` at `902ba35e62`
- Status — open

The BSP describes the PMB8761 hardware and the SGOLD board pins. QEMU's Bluetooth
device implementation models BRF6150. The S65 and S66 runtime board profiles lack
a BlueMoon UART and PCM endpoint for the stock PMB8761 transport.

## Reproduce

```sh
python3 tools/emu/emu.py start s66-bt --device siemens-s66 \
    --flash /workspace/fullflashes/clean-fullflashes/S66v34.bin \
    --gsm off --sim virtual --trace-io USART1,GPIO,PMIC --trace-time
```

The boot trace shows OUTPORT `0x02` and an idle USART1. In stock,
**More Settings → Connectivity → Bluetooth** enables the controller.
When reproducing an activation, check for the reset transition, the
controller's CTS and HCI replies. The local model provides the USART and PMIC
writes. The controller response and synchronous PCM path require a BlueMoon
endpoint.

A model would allow testing the stock reset and flow sequence, baud
negotiation, wake signals and headset PCM, independent of the TI BRF6150
behavior. See [BlueMoon transport evidence](../hw/bluetooth-stock.md#bluemoon-transport).
