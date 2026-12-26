# Stock radio resource and mobility management on EL71

Causes, counters and timers of the stock's layer 3, which FW89's patches to Osmocom's layer 23 follow.
EL71 v45, Ghidra, Thumb bit cleared. Read from the code, unless a line says otherwise. Not checked on
air: there is no 2G network to test on.

## Changing the dedicated channel

| Subject | What the stock does | Addresses |
|---|---|---|
| ASSIGNMENT FAILURE | cause **0x6F** when the new channel doesn't answer; sent on the old channel | A0E3BEC2, A0E3BC18 |
| HANDOVER FAILURE | cause **8** (handover impossible) after a failed access, **3** when the handover timer ends; sent on the old channel | A0E3BFB2, A0E3C00E, A0E3BC18 |
| Unknown target cell | looked for during up to 4 s, then refused | A0E3C2DE |
