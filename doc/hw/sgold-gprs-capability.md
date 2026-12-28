# GPRS multislot capability on S65v58 and C75v24

The stock firmware builds the MS Radio Access Capability for the network.
Its GPRS multislot class depends on a configuration bit. Both versions have
the same two choices.

| Operation | S65v58 | C75v24 |
|---|---|---|
| `gprs_encode_ms_radio_access_capability` | A13C0412 | A0C04CB2 |
| `gprs_fill_ms_ra_capabilities`, GPRS class at offset 13 | A13C5478 | A0C09D30 |
| `GAPI_IsConfigBitSet`, mask 2 in byte zero | A13C54F6 calls A134822A | A0C09DAE calls A0A50BBE |
| Use class 4 when the test returns zero | A13C5506 | A0C09DBE |
| Otherwise take bits 2–6 of the capability halfword, giving class 10 | A13C54FE–A13C5504, A13ECF70 | A0C09DB6–A0C09DBC, A0C58B70 |
| `gprs_check_multislot_constraints` checks slot counts and spacing | A141C7BC | A0B15D18 |

With no configuration table the bit test returns true. With a table the
value depends on the device configuration. These are the possible classes
from the code. The table alone does not establish the class sent by any
particular handset.

The S65 addresses come from the S65v58 Ghidra project and disassembly of
the v58 backup. The C75 Ghidra project has a different layout. Its
capability builder at A0C09A68, encoder at A0C049EA and constraint check
at A0B15A50 were located again in the v24 backup with
`tools/re/ff_find.py` and checked with `tools/re/dis.sh`. The addresses in
the table are for v24.

## Packet assignment on the Osmocom test network

The SGOLD debug image tested from the separate SGOLD GSM branch has the
one-slot packet scheduler. SieGSM's `osmo_l23_packet_assignment` in
`third_party/osmocom/port/inproc/l23_gprs.c` rejects a slot mask with
more than one bit set before applying the assignment. On the CX65 the
default PCU offered four slots and the phone refused the assignment.
Both calls, SMS and detach still worked. A passing voice and messaging
test does not prove that a packet context opened.

Keep the advertised class within the scheduler's capabilities. Raising
it to a stock value would require handling every assigned slot, including
the inter-slot RF transitions. To test single-slot service independently,
use `alloc-algorithm a` in the `pcu` section of a private OsmoPCU
configuration and confirm the phone has a running data interface.
