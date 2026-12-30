# The virtual SIM card used to wait for RXB to be read

- Phones: all
- Status: fixed upstream in QEMU commit `4a1b33a981` (smartcard UART bus), verified on S68

## Previous behavior

In `631b8405c5`, `iso7816_card_tx()` (`qemu/hw/smartcard/iso7816.c`) asked the interface's
`can_receive` whether it could send. `sim_can_receive()` (`qemu/hw/ifx/sim/sim.c`) held each
character back while RXB contained an unread byte.

## Current behavior

`iso7816_card_tx()` sends the next byte through the UART bus and schedules the next character
after 12 ETU, about 118 µs at 32 clocks/ETU. In character mode `sim_receive()` raises OVRRUN if
an unread byte is already pending in RXB. The S68 installed boot trace captures this when a NOR
buffer load delays the receive interrupt during GET RESPONSE ([SIM fact 22](../hw/sim.md)).
