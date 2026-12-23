# Stock code in use

Vendor code that FW89 runs. `tools/fw89.py` takes it from the user's fullflash at build time; it is
never committed ([decisions.md](decisions.md) D1, D12, D19).

| Name | Phones | Source | Accepted SHA-256 | Why it is needed | Replaced by |
|---|---|---|---|---|---|
| DSP startup stream | all | each phone's fullflash, at `[dsp] stream` of its board file, copied into the image as `gen/fw89_dsp_stream.h` by `tools/dsp_bundle.py` | in `boards/*.toml` | the DSP's runtime code (D12) | nothing: permanent |

FW89 runs no other stock routine. A change that adds one adds its row here with its source address,
its hash to the board overlay, and what would replace it. Its symbols are named `stock_code_…`, so
that `tools/ramboot/check_flash_writes.py` finds them in a RAM-boot image.
