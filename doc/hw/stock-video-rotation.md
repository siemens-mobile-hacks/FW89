# The stock media player's full-screen rotation (facts)

Which way the stock EL71v45 turns a landscape picture in full screen, for FW89's video player
([../video.md](../video.md), `#`). Facts only: addresses from the fullflash
(`/workspace/es89/EL71v45.bin`, file offset + 0xA0000000, the bytes the same in the Ghidra program
/es89/EL71); no stock code is copied. Studied 2026-12-11.

| # | Fact | Phones | Source | Status |
|---|---|---|---|---|
| 1 | **`MediaCSM_CalculateRotation`** (A07A7AD8, trace file `mediaplayer/playback/mediacsm_tool.c`, line 0x350) takes the object group in `r0`, the content's width and height in `r1`/`r2`, the display mode in `r3` and a pointer to a 16-bit angle on the stack. It stores 0, and then, only for groups 0 and 2 (traced as `OBJECT_GROUP_IMAGE, OBJECT_GROUP_VIDEO`, A0896FEC) in display mode 1 (traced as `e_DISPLAY_FULLSCREEN width = %d, height = %d`, A0897030) with width > height, stores **-90** (`mvn r0, #89` / `strh` at A07A7B98-A07A7B9C, traced as `*angle = -90`, A07A7BD8). A portrait or square picture is not turned. | el71 | objdump of A07A7AD8-A07A7BA0 | verified (static) |
| 2 | **What -90 means on the screen** is read here with the display's own axes (x right, y down, as every framebuffer on the phone): a turn by -90 degrees takes the picture's top to the screen's left edge, its right to the screen's top: the picture turned a quarter **counter-clockwise**, so the phone is held turned clockwise (its top to the right, the keypad under the left hand). The consumer of the angle (the output's `Rotation set`, A07A6720) was not followed to the pixel copy, so the sign convention is this reading, not traced; it agrees with the owner's report that FW89's clockwise turn (round 2) was the wrong way. | el71 | fact 1; owner, 2026-12-11 | inferred |

There is no S75 program in Ghidra; FW89 turns the same way on both phones.
