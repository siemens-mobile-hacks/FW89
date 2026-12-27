# SPDX-License-Identifier: MIT
"""What each SGOLD phone's stock firmware does, per FW89 board name, as the extractors in tools/re/
read it from the stocks (doc/hw/sgold-board-facts.md). Their --check compares a dump with these
tables; boardgen takes its board data from them."""
import math

# The boards whose stock runs the card driver of the display bridge's card controller (registers
# 6000-613E, the bridge identity check 0000 & FC == 68): tools/re/stock_card.py, facts 1-6.
R65_CARD_SLOT = ('s66', 's65', 'sp65', 'cx75', 'm75')
# How each stock wakes that bridge for the card (doc/hw/sgold-s66-card.md facts 6-8 and 49;
# tools/re/stock_card_run.py --check): the system clock in kHz, 000E (its PLL), 0014 at the first
# wake (0: only bit 0 is cleared), 0100, 0110, 0180 bit 11, the DIF's BR, and the waits in ticks
# after 0012=0 and after 0014 bit 0 is cleared, at the first wake and at later ones.
_S66_BRIDGE = (52000, 0x2840, 0x0600, 0x0001, 0x0409, True, 1, (11, 0), (25, 21))
_SIRIUS_BRIDGE = (60000, 0x1E48, 0, 0x0009, 0x0409, True, 0, (32, 21), (32, 21))
R65_CARD_BRIDGE = {
    's66': _S66_BRIDGE, 's65': _S66_BRIDGE, 'cx75': _SIRIUS_BRIDGE, 'm75': _SIRIUS_BRIDGE,
    'sp65': (52000, 0x2840, 0x0600, 0x0001, 0x0000, False, 1, (11, 0), (25, 21)),
}

# The boards with a Bluetooth controller, the PMB8761 BlueMoon: only their stocks have its start
# (S66 v34 A12F8044) and its 60-byte configuration, EELITE 218 version 4 (doc/hw/bluetooth-stock.md).
R65_BLUEMOON = ('s66', 's65', 'sp65', 'cx75', 'm75', 'sk65')

# The battery calibration every SGOLD stock loads (EELITE block, bytes copied), the EELITE partition
# (0x20000 bytes) holding it in the stock's own dumps, and the PMIC's I2C address in its register
# writes: tools/re/stock_battery.py, facts 15-20.
_EELITE = {0xA0FE0000: ('s66', 's65', 'sp65', 'cx65', 'cx70', 'm65', 'c65', 'c6v', 'c72', 'sl65'),
           0xA0020000: ('c75', 'cf75', 'me75', 'cx75', 'm75', 'sk65')}
R65_BATTERY = {board: {'block': 67, 'size': 20, 'eelite': base, 'pmic_i2c': 0x31}
               for base, boards in _EELITE.items() for board in boards}

# Side keys the bsp names otherwise than the stock: its codes 15 and 14 at these places are the S75's
# play and camera keys (tools/re/stock_keypad.py, doc/hw/sgold-board-facts.md facts 13-14).
R65_SIDE_KEYS = {board: {(3, 10): 'PLAY_PAUSE', (4, 10): 'CAMERA'} for board in ('cx75', 'm75', 'cf75')}

# The EEFULL partition (two 0x20000 blocks) of each stock, with the panel's contrast (block 5007):
# tools/re/stock_display.py, doc/hw/sgold-small-panels.md "Contrast".
R65_EEFULL = {board: 0xA0220000 if base == 0xA0FE0000 else 0xA1FC0000
              for base, boards in _EELITE.items() for board in boards}

# The first light-on of each stock in the emulator (tools/re/stock_light.py, facts 21-24): VBOOST by
# the PMIC's own step-up (SUPPLY_ENABLE_2 VBOOST_EN), the LIGHT_CONTROL master value before it and
# the first PWM1 level. None: the stock doesn't reach its light-on in the emulator (M65: the clean
# dump stays in the bootcore; SP65: its stock refuses the S65 device's straps). The M75 fades PWM1
# in from 01 to 24, the others start at 40.
_LEVEL = {'m65': None, 'sp65': None, 'm75': 0x01}
_MASTER = {'m65': None, 'sp65': None, 'cx75': 0x38, 'm75': 0x38}
R65_LIGHT = {board: {'boost': 'vboost', 'master': _MASTER.get(board, 0x20),
                     'level': _LEVEL.get(board, 0x40)} for board in R65_BATTERY}

# The boards whose stock, End held at its idle screen in the emulator (tools/re/stock_poweroff.py),
# ends with POWER = 14 as its last PMIC write and the emulated D1094 switching off
# (doc/hw/pmic-stock-writes.md, "SGOLD user-requested switch-off"). FW89 sends its switch-off
# request only on these; elsewhere it lets the PMIC's watchdog expire. Not traced: M65 (the clean
# dump stays in the bootcore), SP65 and C6V (no device of their own), SK65 (End is on the keyboard
# expander), ME75 (End had no effect).
R65_POWEROFF = ('s66', 's65', 'cx65', 'cx70', 'c65', 'c72', 'sl65', 'c75', 'cf75', 'cx75', 'm75')

# The stocks' charging data (tools/re/stock_charging.py, doc/hw/sgold-s66-charging.md): the battery
# row (two identical rows of 0x60 bytes; +0x3C the pulse length, 100 ms on the S66, 102 ms on the
# others), supply class 1's record (class, ?, ceiling, step, pulse allowed, stepped), the
# measurement profile 1000, 1000, 1000, 3330, 2, 5, 0 present, ADC_CTRL of AMC channel 3, the
# SHA-256 of the NTC table the temperature converters search, the regulator form (the S66's pulsed
# and on/off paths) and PASIC_SetChargeCurrent's single CHARGE_CONTROL write. Every SGOLD stock
# checked runs the same code with these numbers.
_ROW = [0, 700, 4000, 4250, 3000, 4050, 4150, 3950, 4200, 4200, 4280, 2730, 3180, 0, 1000, 102,
        1000, 0, 100, 5, 20, 20, 1, 0]
_PULSE_MS = {'s66': 100}
_NTC_S66 = 'd253d6c8fbcf1d52942023da138b321ed57bb0e3a1c6f90bd6bf4cd84b573939'
_CHARGE_BOARDS = ('s66', 's65', 'sl65', 'c65', 'cx65', 'm65', 'sk65', 'cx70', 'c72', 'c75',
                  'cf75', 'cx75', 'm75', 'me75')
R65_CHARGE = {board: {'row': _ROW[:15] + [_PULSE_MS.get(board, 102)] + _ROW[16:], 'rows': 2,
                      'class1': [1, 6500, 450, 450, 1, 0], 'profile': True, 'adc_ch3': 0x4018,
                      'ntc': [_NTC_S66], 'regulator': 's66', 'set_current': 'single'}
              for board in _CHARGE_BOARDS}
# The boards FW89 charges on (D120): the S66, whose hardware the owner tests, the S65, the same
# phone, and the CX70, whose stock's charger code and PMIC were compared with the S66's
# (doc/hw/sgold-s66-charging.md "CX70"; emulator only). The others run the same stock code but FW89's PMIC access, PM_CHARGE_UC and temperature
# path are unverified on them, so their supply stays "unsupported".
R65_CHARGE_ENABLED = ('s66', 's65', 'cx70')

# The PMIC route each stock takes to the loudspeaker (tools/re/stock_speaker.py) and what it writes to
# register 50 there at each volume step above mute, quietest first (tools/re/stock_volume.py; doc/hw/
# sgold-board-facts.md facts 30-32 and 34). The register attenuates by 1.5 dB a code, so the last
# value is the stock's loudest: FW89 never goes below it.
_STEPS_6DB = (0x8F, 0x8B, 0x87, 0x83)
_STEPS_C65 = (0x8F, 0x8B, 0x88, 0x85)
_STEPS_SL65 = (0x8C, 0x88, 0x84, 0x81)
_STEPS_CX75 = tuple(range(0x9E, 0x83, -2))
R65_SPEAKER = {
    **{b: ('mono', _STEPS_6DB) for b in ('s66', 's65', 'sp65', 'cx65', 'cx70', 'm65')},
    **{b: ('mono', _STEPS_C65) for b in ('c65', 'c72')},
    'c6v': ('mono', (0x8A, 0x86, 0x82, 0x80)),
    **{b: ('mono', _STEPS_SL65) for b in ('sl65', 'sk65')},
    'cf75': ('mono', (0x92, 0x8E, 0x8A, 0x86)),
    **{b: ('mixed', _STEPS_6DB) for b in ('c75', 'me75')},
    **{b: ('sirius', _STEPS_CX75) for b in ('cx75', 'm75')},
}
# The first word of the DSP's command 28 on the loudspeaker and the limiters in the DSP's chain
# (fact 36): 4000 and two, but on the C6V.
R65_SPEAKER_DSP = {'c6v': (0x7FFF, 1)}

# The DSP filters the loudspeaker's sound for each model (record 612F, fact 36). The S66's filter is in
# FW89's image and serves the phones whose stock sends the same; it lets through more bass than the
# others' stocks do. For those FW89 has a filter of its own, a rough fit that stays at or below the
# stock's output: a notch (Hz, depth as the damping's ratio; 0 Hz: none) with a high-pass (Hz, Q), a
# second high-pass (Hz, Q) and the gain. stock_volume.py --check compares them with a dump's.
_FILTER_C65 = (230, 0.0025, 1200, 0.86, 610, 4.7, 0.93)
_FILTER_SL65 = (0, 2, 1200, 1, 430, 0.33, 0.9)
_FILTER_CX75 = (1200, 0.12, 770, 1.8, 1700, 1.5, 0.84)
R65_SPEAKER_FILTER = {
    **{b: _FILTER_C65 for b in ('c65', 'c72', 'c6v')},
    **{b: _FILTER_SL65 for b in ('sl65', 'sk65')},
    'cf75': (1900, 2.4, 1700, 0.75, 680, 0.8, 0.47),
    **{b: _FILTER_CX75 for b in ('cx75', 'm75')},
}


def _section(zero, damping, pole, q, gain, rate):
    """A bilinear second-order section as the DSP's record has it: b1/2, a1/2, b2, a2, b0."""
    z, p = math.tan(math.pi * zero / rate), math.tan(math.pi * pole / rate)
    a0 = 1 + p / q + p * p
    return [v / a0 for v in (gain * (z * z - 1), p * p - 1, gain * (1 - z * damping + z * z),
                             1 - p / q + p * p, gain * (1 + z * damping + z * z))]


def speaker_filter(board, rate):
    """The ten Q15 words of the board's own loudspeaker filter at RATE; None: the S66's serves."""
    if board not in R65_SPEAKER_FILTER:
        return None
    notch, depth, pole, q, pole2, q2, gain = R65_SPEAKER_FILTER[board]
    words = _section(notch, depth, pole, q, gain, rate) + _section(0, 2, pole2, q2, 1, rate)
    if max(map(abs, words)) >= 1:
        raise ValueError(f'{board}: a filter word does not fit Q15')
    return [round(w * 32768) & 0xFFFF for w in words]
