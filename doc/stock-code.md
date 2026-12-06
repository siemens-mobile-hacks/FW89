# Stock code in use

Vendor code that FW89 runs, copied from the user's fullflash at build time into the `stock`
flash region and never committed ([decisions.md](decisions.md) D1, D12, D19). Every entry has a
plan to replace it, except the DSP startup stream, which is kept permanently (D12).

| Name | Phones | Source (firmware, address, size) | Accepted SHA-256 | Why it is needed | Replaced by |
|---|---|---|---|---|---|
| DSP startup stream | el71, s75 | EL71v45 0xA0C83C18; S75 from S0.2 | in `boards/*.toml` | DSP runtime code (D12) | permanent |

A task that adds a stock routine adds its row here, its hash to the board overlay, and a roadmap
task (or an existing one) that replaces it.
