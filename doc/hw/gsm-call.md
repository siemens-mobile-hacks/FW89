# Stock call control on EL71

EL71 v45, Ghidra /es89/EL71. Function names below describe the observed
actions. The CCALA traces at the end of each function identify the events.

| Address | Descriptive name | Evidence |
|---|---|---|
| A09BE28C | `ccala_send_dtmf_started` | A0930C4E posts 0x6006. The trace at A09BE4F8 names `M_MSMDTMF_SEND_START_ICNF` and `E_CCAL_ICNF_STARTED`. |
| A09BE2B4 | `ccala_send_dtmf_ok` | Sends 0x61A8 to 0x406B, then 0x6005 with result 0 through A0930C4E. Trace A0C52208 names success. |
| A09BE2F6 | `ccala_send_dtmf_error` | Sends 0x61A9 to 0x406B, then 0x6005 with result 1 through A0930C4E. Trace A0C52258 names error. Both final results carry the unknown cause. |
| A09BE700 | `ccala_indicate_call_on_hold` | A0904EFE receives the call number and 5. A0930D66 sends 0x600D with the call number and notification 0x12. Trace A0C52588 identifies `E_SSN_CALL_ON_HOLD`. |

A keypad request alone cannot establish that the network accepted a tone.
Check start and completion separately and keep a rejection distinct from
both. The hold notification identifies one call. These traces do not
establish how the peer hears a tone or whether the MSC supports hold.
