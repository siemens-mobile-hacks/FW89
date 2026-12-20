# GSM registration and power comparison, 2026-12-19

For external BTS captures and power orders see the
[Osmocom comparison](gsm-osmocom-comparison.md).

The built-in cell of pmb887x-emu 902ba35e62 runs against disposable images
with the same virtual SIM and the same underlying phone calibration. The
debug firmware and stock each boot at three VCXO_TEMP settings. The resistance
in a filename is a target passed to the thermistor model. The cold target
saturates at the emulator's minimum input. QOM inputs of −40, 23 and 66 °C
gave FW89 readings of −30.0, 21.7 and 63.2 °C on EL71. With the radio running,
the optional live cycle observed states 1, 2, 0, 1 in that order.

With the appropriate FW89_FULLFLASH variables set and debug images built, run

```sh
python3 test/emu/gsm_rf_test.py --board el71 --name gold71 --no-build --live
python3 test/emu/gsm_rf_test.py --board s75 --name gold75 --arfcn 30 --no-build
python3 test/emu/gsm_rf_test.py --board el71 --name gold71 --replay
python3 third_party/siegsm/tools/gsmnet/gsmtap.py summary tmp/gold71/el71-512-9300-stock.pcap --messages
ctest --test-dir build/host -R 'test_l1_agc|osmocom.(l1_bridge|cbch|plmn_bcd)' --output-on-failure
```

Each name owns its tmp PCAPs and build/run/NAME-BOARD-ARFCN-OHM-{stock,fw89}/trace.log.
Replay requires both. Regenerate the references from each handset. Calibration
words, images and captures stay local. The live cycle checks the firmware's
periodic sensor updates separately from the cold-start burst comparisons.

## Results and interpretation

* EL71 v45 on DCS 512 and S75 v40 on GSM 900 channel 30 registered and
  released at each input. At the built-in cell's PCL 5 the initialization,
  TX R1, PA R3, end telegram, relative strobes (2 µs tolerance) and 36 TPU
  ramp words matched. The EL71 produced three distinct first-burst ramps.
  Every dedicated burst is checked against the first stock dedicated burst,
  including the rest of stock's own bursts. This assumes a constant order
  throughout this short exchange.
* Match the RACH cause, assignment except its request reference, and ordered
  SDCCH/4 messages through DISC. Random access bits, absolute frame numbers,
  repeated system information and idle paging depend on boot and access time.
  Tests retain the first four bits of these location-update access requests.
  The virtual SIM's unused location and routing identities originally came
  back as 66 55 61 followed by FF bytes. The decimal conversion of filler
  digits lost their meaning. The private libosmocore patches restore the FF
  records. Both registration and packet attach now carry the stock values.
* Stock advertises revision 2 and the Osmocom mobile station advertises
  revision 1 (support.c). Only that revision difference is normalized in the
  request and its UA echo. The power class and remaining classmark bits are
  checked. Advertising the later revision needs corresponding feature support.
* A typical stock trace has 29 bursts, FW89 17. Both have one access burst
  and four blocks carrying SABM, two acknowledgments and DISC. Stock adds one
  empty UI frame and two four-burst groups at uplink SACCH positions (FN mod
  102 = 57). The built-in cell did not export their payloads. SieGSM's
  l1_camp.c sends an active or pending block only. Do not infer equivalent
  reporting on longer connections. Correlate RF time to the GSMTAP access FN
  at 60/13 ms per frame. Stop at the fourth DISC burst, since teardown can
  otherwise include the subsequent GPRS RACH.
* Stock varies receive gain. FW89 keeps the search gain during demodulation
  and uses 0x2D for monitors. See [fact 22](../hw/gsm-l1-rf.md) for prior
  feedback experiments that lost the camp. The test prints DIFF and checks
  the held value against acquisition and the prior FW89 setting. On S75 a
  held 0x14 appeared during stock acquisition but was absent after access.
  The [fixed carrier](../emu-gaps/2026-12-19-gsm-signal-level.md) prevents
  stock fade tests. The EL71 and S75 host tests instead sweep synthetic
  −115 to −35 dBm and back, −20 to 76 °C and back, with independent PCL orders
  on GSM 900, DCS and PCS. The receive calibration still uses the nominal
  block 58 row. The sweep does not validate temperature-dependent receive gain.
* In a separate EL71 capture, stock used AT+CGDCONT=1,"IP","internet" and
  AT+CGACT=1,1 after registration. FW89 attached automatically. Both requested
  IPv4 and the internet APN. Reassembled uplink LLC contained a 45-byte stock
  Attach Request and a 42-byte FW89 request. Network and radio capabilities,
  attach options and DRX differ. Stock supports GPRS/EGPRS multislot class 10.
  SieGSM limits its claims to its single-slot GPRS scheduler. FW89 additionally
  sent an 8-byte Attach Complete LLC frame. PDP activation used different
  transaction identifiers, NSAPI (5 versus 6) and QoS encodings (11 versus
  14 octets). These are observed differences. DRX, QoS and the extra
  acknowledgment still need a private-core interoperability check.

The built-in cell cannot measure conducted or radiated power, ramp mask,
spectral emissions, nonzero timing advance or response to real power-control
orders. The stock digital comparison alone gives no clearance for RF use.
