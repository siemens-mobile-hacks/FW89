# Stock code in use

The [FW89-stock-resources](https://github.com/siemens-mobile-hacks/FW89-stock-resources)
submodule at [third_party/stock-resources](../third_party/stock-resources) supplies the vendor
code for all shared images. The build verifies files against the submodule's SHA-256 manifest.
If you provide a stock backup, the build checks it and uses it for that model. Other models
still use the submodule ([decisions.md](decisions.md) D1, D12, D19).

| Name | Phones | Source | Accepted SHA-256 | Why it is needed | Replaced by |
|---|---|---|---|---|---|
| DSP startup stream | all | the phone's fullflash or its vendor resources, copied into the image as `gen/fw89_dsp_stream.h` by `tools/dsp_bundle.py` | in `boards/*.toml` | the DSP's runtime code (D12) | nothing: permanent |
| Bluetooth service pack | EL71, E71, S75, S68, C81 | the newest BTSB script in the phone's fullflash or its vendor asset, its vendor commands copied into the image as `gen/fw89_bt_script.h` by `tools/bt_script.py` | vendor manifest for bundled commands, script and opcode checks for supplied backups | TI's corrections to the BRF6150's ROM, run by the Bluetooth controller only ([hw/bluetooth.md](hw/bluetooth.md#service-pack)) | nothing: without it the controller runs its ROM |

FW89 runs no other stock routine. A change that adds one adds its row here with its source address,
its hash to the board overlay, and what would replace it. Its symbols are named `stock_code_…`, so
that `tools/ramboot/check_flash_writes.py` finds them in a RAM-boot image.
