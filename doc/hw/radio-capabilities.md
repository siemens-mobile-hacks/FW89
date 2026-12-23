# Radio capabilities the stock firmware announces

What the EL71 and S75 stock tell the network they can do, and what FW89 announces.

## Summary

What the stock firmware tells the network about the phone in its GPRS Attach Request (MS network
capability and MS Radio Access Capability, 3GPP TS 24.008 §10.5.5.12, §10.5.5.12a). This is a
statement of what the hardware and the stock protocol stack support. FW89 announces GPRS multislot
class 1, A5/1 and GEA/0 only, because its layer 1 uses one timeslot and its LLC doesn't cipher
(SieGSM's `gmm-ms-capabilities.patch`; the classmarks' A5/1: `mobile-no-a5-2.patch`). Both phones are GPRS **and EDGE** multislot class 10 with
8PSK uplink. The EL71 offers only A5/1 for ciphering; the S75 offers A5/1 and A5/2. Neither offers
A5/3. Both offer GEA/1, GEA/2 and GEA/3.

## Facts

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 1 | GPRS multislot class 10 (4 RX, 2 TX, sum 5); no extended dynamic allocation | el71, s75 | emulator trace (below) | verified |
| 2 | EGPRS multislot class 10; 8PSK power class E2 on GSM 900 and DCS1800 | el71, s75 | emulator trace | verified |
| 3 | GMSK power class 4 (2 W) on GSM 900, class 1 (1 W) on DCS1800 | el71, s75 | emulator trace | verified |
| 4a | Ciphering on the air: A5/1 only | el71 | emulator trace | verified |
| 4b | Ciphering on the air: A5/1 and A5/2 | s75 | emulator trace | verified |
| 5 | GPRS ciphering: GEA/1, GEA/2, GEA/3 | el71, s75 | emulator trace | verified |
| 6 | Release 99 or later; GERAN feature package 1; DARP phase I; no DTM, HSCSD, ECSD, multiple TBF, UMTS | el71, s75 | emulator trace | verified |
| 7 | MT SMS over dedicated channels and over GPRS; PFC (packet flow) procedures supported | el71, s75 | emulator trace | verified |
| 8 | On a DCS1800 cell the attach lists GSM E (900) and DCS1800 only; PCS1900 support is seen only by registration on a 1900 cell ([test networks](../gsm-test-network.md#stock-registration-operator-and-bands)) | el71, s75 | emulator trace | verified |
| 9 | Speech codecs offered for a call, in preference order: AMR, EFR, HR, FR (osmo-msc's reading of the call's bearer capability) | el71, s75 | emulator trace, Osmocom network (below) | verified |

"Verified" means seen in the stock firmware's own messages in the emulator. The values are the
firmware's claims; whether, for example, the RF hardware's 8PSK path works was not tested (the
emulator's air interface, `qemu/hw/gsm/`, has no 8PSK).

**Emulator trace.** Stock EL71v45 and S75v40 on the built-in cell, the GPRS attach script, GSMTAP
captured; the uplink LLC frames are reassembled and the Attach Request is decoded with Wireshark:

```sh
E="python3 tools/emu/emu.py"
python3 tools/gsmnet/gsmtap.py capture tmp/gsm/a.pcap --pidfile tmp/gsm/a.pid &
$E capture gsm-attach --device siemens-el71 --flash "$FW89_FULLFLASH_EL71" --serial \
    --gsm-gsmtap 127.0.0.1 --script tools/emu/scripts/stock-gprs-attach.txt --out tmp/gsm/attach
kill "$(cat tmp/gsm/a.pid)"
python3 tools/gsmnet/gsmtap.py llc tmp/gsm/a.pcap       # the 45-byte SAPI 1 UI frame
# put that frame's bytes into tmp/gsm/attach.hex as "000000 01 c0 01 08 01 …", then:
text2pcap -q -l 147 tmp/gsm/attach.hex tmp/gsm/attach-llc.pcap
tshark -r tmp/gsm/attach-llc.pcap -V \
    -o 'uat:user_dlts:"User 0 (DLT=147)","llcgprs","0","","0",""'
```

**Codecs** (fact 9): two phones on the Osmocom network, a call with osmo-msc's CC logging at debug
level; the MSC logs the MS codec list (`MS={AMR…,GSM-EFR…,GSM-HR-08…,GSM…}`) per call:

```sh
python3 tools/gsmnet/gsmnet.py start --sgsn PATCHED_SGSN --codecs efr,fr
# in a VTY session to the MSC (telnet 127.0.0.1 4254): enable, logging enable,
# logging level cc debug; then:
python3 tools/gsmnet/stock_check.py --out tmp/codecs --skip sms,gprs
```

## Open questions

- Whether the EGPRS capability works on the real hardware, and what the RF chip needs for 8PSK.
- The capabilities a phone lists on a PCS1900 cell (not captured).
