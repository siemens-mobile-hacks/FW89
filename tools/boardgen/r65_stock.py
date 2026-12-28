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
# How long each stock waits for it to wake, in microseconds (S66 v34 A11294EA: 4000 slots, CX75 v25 A04F5F30:
# 100), and whether FF 0D 00 isn't yet its wake-up (CX75 v25 A0546EAE): "BlueMoon sleep", 7 and 8.
R65_BLUEMOON = {**dict.fromkeys(('s66', 's65', 'sp65', 'sk65'), (2500000, False)),
                **dict.fromkeys(('cx75', 'm75'), (62500, True))}

# The battery calibration every SGOLD stock loads (EELITE block, bytes copied), the EELITE partition
# (0x20000 bytes) holding it in the stock's own dumps, and the PMIC's I2C address in its register
# writes: tools/re/stock_battery.py, facts 15-20.
_EELITE = {0xA0FE0000: ('s66', 's65', 'sp65', 'cx65', 'cx70', 'm65', 'c65', 'c6v', 'c72', 'sl65'),
           0xA0020000: ('c75', 'cf75', 'me75', 'cx75', 'm75', 'sk65')}
R65_BATTERY = {board: {'block': 67, 'size': 20, 'eelite': base, 'pmic_i2c': 0x31}
               for base, boards in _EELITE.items() for board in boards}

# The stocks' voltages in mV for 100, 95 ... 10, 9 ... 0 % (tools/re/stock_battery.py,
# doc/hw/sgold-board-facts.md fact 28). The stock stretches them down to the phone's idle cut-off;
# FW89 takes the one of the S66's trace (doc/hw/sgold-s66-power.md).
_LEVELS_S66 = (4150, 4103, 4056, 4028, 4000, 3970, 3940, 3917, 3895, 3877, 3859, 3846, 3833, 3823, 3813,
               3801, 3790, 3771, 3752, 3741, 3730, 3720, 3710, 3700, 3690, 3680, 3670, 3660, 3650)
R65_LEVELS = {**dict.fromkeys(R65_BATTERY, _LEVELS_S66),
              'me75': (4189, 4106, 4062, 4013, 3955, 3923, 3886, 3872, 3816, 3794, 3789, 3774, 3735, 3725, 3733,
                       3711, 3691, 3672, 3638, 3623, 3628, 3628, 3623, 3613, 3603, 3574, 3545, 3491, 3423)}
_IDLE_CUTOFF_MV = 3550


def level_mv(board):
    """The voltages below which FW89 shows 100, 95 ... 0 %; None for the S66's, the code's own."""
    ref = R65_LEVELS[board]
    top, span = ref[0], ref[0] - ref[-1]
    return None if ref == _LEVELS_S66 else [
        top - (top - _IDLE_CUTOFF_MV) * ((top - mv) * 100 // span) // 100 for mv in ref]


# How long the light is off on the main screen before the stock reduces the panel, in its ticks of
# 4.615 ms (tools/re/stock_panel_rest.py, doc/hw/sgold-small-panels.md).
R65_PANEL_REST_TICKS = {**dict.fromkeys(R65_BATTERY, 6500), **dict.fromkeys(('c65', 'c6v', 'sl65'), 0)}

# How often the display driver sends the panel's registers again, in the same ticks (the same tool and
# document, "The periodic register list").
R65_PANEL_REFRESH_TICKS = {**dict.fromkeys(R65_BATTERY, 650), **dict.fromkeys(('s65', 'sp65'), 866),
                           **dict.fromkeys(('c72', 'c75', 'cf75', 'me75', 'cx75', 'm75'), 1083)}


# Side keys the bsp names otherwise than the stock: its codes 15 and 14 at these places are the S75's
# play and camera keys (tools/re/stock_keypad.py, doc/hw/sgold-board-facts.md facts 13-14).
R65_SIDE_KEYS = {board: {(3, 10): 'PLAY_PAUSE', (4, 10): 'CAMERA'} for board in ('cx75', 'm75', 'cf75')}

# The slider's switches by their hwdb names, low when closed, low when open; the stock doesn't
# debounce them (doc/hw/sl65-slider.md facts 1-3, 8).
R65_SLIDER = {'sl65': ('HALL_1', 'HALL_2')}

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

# The stocks' charging data (tools/re/stock_charging.py, doc/hw/sgold-s66-charging.md): the battery
# row (two identical rows of 0x60 bytes; +0x3C the pulse length, 100 ms on the S66 and C6V, 102 ms on
# the others), supply class 1's record (class, ?, ceiling, step, pulse allowed, stepped), the
# measurement profile 1000, 1000, 1000, 3330, 2, 5, 0 present, ADC_CTRL of AMC channel 3, the
# SHA-256 of the NTC table the temperature converters search, the regulator form (the S66's or the
# S65's, which differ in the pulsed path's cap and its tick), PASIC_SetChargeCurrent's single
# CHARGE_CONTROL write and the checks of 5 s a charge may take (3 hours, 4 in the newest firmware of
# the X75 phones; FW89 stops after 3 hours on all).
_ROW = [0, 700, 4000, 4250, 3000, 4050, 4150, 3950, 4200, 4200, 4280, 2730, 3180, 0, 1000, 102,
        1000, 0, 100, 5, 20, 20, 1, 0]
_PULSE_MS = {'s66': 100, 'c6v': 100}
_NTC_S66 = 'd253d6c8fbcf1d52942023da138b321ed57bb0e3a1c6f90bd6bf4cd84b573939'
_CHARGE_BOARDS = ('s66', 's65', 'sp65', 'sl65', 'c65', 'c6v', 'cx65', 'm65', 'sk65', 'cx70', 'c72',
                  'c75', 'cf75', 'cx75', 'm75', 'me75')
_S66_REGULATOR = ('s66', 'c6v')
_FOUR_HOURS = ('c72', 'c75', 'me75', 'cf75', 'cx75', 'm75')
R65_CHARGE = {board: {'row': _ROW[:15] + [_PULSE_MS.get(board, 102)] + _ROW[16:], 'rows': 2,
                      'class1': [1, 6500, 450, 450, 1, 0], 'profile': True, 'adc_ch3': 0x4018,
                      'ntc': [_NTC_S66], 'regulator': 's66' if board in _S66_REGULATOR else 's65',
                      'set_current': 'single',
                      'limit': 2880 if board in _FOUR_HOURS else 2160}
              for board in _CHARGE_BOARDS}
# The boards FW89 charges on (D120): those whose stock's charging code was run against FW89's
# (tools/re/charge_compare.py) and whose PMIC access and PM_CHARGE_UC pin were compared
# (doc/hw/sgold-s66-charging.md, "The phones"): all 16.
R65_CHARGE_ENABLED = _CHARGE_BOARDS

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


# The DSP's patch stream each model's newest stock at hand loads, by SHA-256 (doc/hw/sgold-s66-dsp.md, "The
# streams of the stocks"; tools/re/stock_dsp_stream.py).
_STREAM_S65 = '693f539c6bd91665d822ce8f42eb783b2a83240809f9d47e5d2334f1c81940d2'
_STREAM_CX75 = '6f83d473ee65a5e272440b4f76666703d6a1bac2c9e74f684afd6fc5ccb8db16'
R65_DSP_STREAM = {
    's66': '63b53f6e21d9670d38a3f469e773bbbefae2bc24cb6849e6f74910ff866a6fce',
    'c6v': 'fcda3e6aa12b1a9542deb2456a86b6d05e541566cc0818a37e237db295a9f1b8',
    **{b: _STREAM_S65 for b in ('s65', 'sp65', 'cx65', 'cx70', 'm65', 'c65', 'sl65', 'sk65')},
    **{b: _STREAM_CX75 for b in ('c72', 'c75', 'me75', 'cf75', 'cx75', 'm75')},
}

# The voice recorder's way from the microphone (doc/hw/sgold-board-facts.md fact 38, compared with a
# dump's by tools/re/stock_microphone.py): register 4A, words 2 and 4 of the DSP's command 2C, word 10 of command 25, the
# chain's gain records (types 13 and 15 before the filter, 16 after the gate; 0: not there), and the
# gate's last two words behind its header (0: numbered as the others; else sent after the chain's end).
_MIC = {'gain': 3, 'front': (0x003E, 0x8008), 'clock': 0x0710, 'levels': (0, 0, 0),
        'gate': (0, 0x0900, 0x3000)}
_MIC_CX65 = {**_MIC, 'gain': 4, 'front': (0, 0x0008)}
_MIC_C65 = {**_MIC, 'levels': (0x2000, 0, 0), 'gate': (0x2011, 0x0900, 0x3000)}
_MIC_CX75 = {**_MIC, 'clock': 0x0714, 'levels': (0, 0, 0x6000), 'gate': (0, 0x0200, 0x7FFF)}
_MIC_SL65 = {**_MIC, 'gain': 5, 'levels': (0x2000, 0x1000, 0x6000), 'gate': (0, 0x0200, 0x7FFF)}
R65_MICROPHONE = {
    **{b: _MIC for b in ('s66', 's65', 'sp65', 'cf75')},
    **{b: _MIC_CX65 for b in ('cx65', 'cx70', 'm65')},
    **{b: _MIC_C65 for b in ('c65', 'c72')},
    'c6v': {**_MIC_C65, 'gate': (0x2011, 0x0800, 0x7FFF)},
    'sl65': _MIC_SL65,
    'sk65': {**_MIC_SL65, 'gain': 3, 'levels': (0x2000, 0x11FE, 0x6000)},
    **{b: {**_MIC, 'clock': 0x0714} for b in ('c75', 'me75')},
    **{b: _MIC_CX75 for b in ('cx75', 'm75')},
}
# Command 29's two words come from EELITE block 0x42; what the routing script's header allows of each,
# minimum and maximum (doc/hw/sgold-board-facts.md fact 41).
_SCALE = (0x1000, 0x3000, 0x1000, 0x3000)
R65_AUDIO_SCALE = {
    **{b: _SCALE for b in R65_MICROPHONE},
    **{b: (0x0F24, 0x35D8, 0x1000, 0x3000) for b in ('cx65', 'cx70', 'm65')},
    'sl65': (0x1000, 0x4000, 0x2000, 0x2000),
    'sk65': (0x11FE, 0x38E7, 0x1000, 0x3000),
}
# The filter of that chain (record 08) at 8 kHz: the S66's, or a fit of FW89's own within 1 dB of the
# stock's from 200 Hz up. Two sections, each the zeros' Hz and damping and the poles' Hz and Q, and
# the gain.
_MIC_FILTER_C65 = (311, 7.251, 253, 1.124, 297, 2.748, 649, 0.965, 0.516)
R65_MICROPHONE_FILTER = {
    **{b: _MIC_FILTER_C65 for b in ('c65', 'c72', 'c6v')},
    'sl65': (158, 4.072, 246, 1.683, 304, 1.506, 580, 1.163, 0.805),
    'sk65': (353, 3.406, 261, 1.126, 280, 7.838, 1061, 0.64, 0.735),
}

def _section(zero, damping, pole, q, gain, rate):
    """A bilinear second-order section as the DSP's record has it: b1/2, a1/2, b2, a2, b0."""
    z, p = math.tan(math.pi * zero / rate), math.tan(math.pi * pole / rate)
    a0 = 1 + p / q + p * p
    return [v / a0 for v in (gain * (z * z - 1), p * p - 1, gain * (1 - z * damping + z * z),
                             1 - p / q + p * p, gain * (1 + z * damping + z * z))]


def _q15(board, words):
    if max(map(abs, words)) >= 1:
        raise ValueError(f'{board}: a filter word does not fit Q15')
    return [round(w * 32768) & 0xFFFF for w in words]


def speaker_filter(board, rate):
    """The ten Q15 words of the board's own loudspeaker filter at RATE; None: the S66's serves."""
    if board not in R65_SPEAKER_FILTER:
        return None
    notch, depth, pole, q, pole2, q2, gain = R65_SPEAKER_FILTER[board]
    return _q15(board, _section(notch, depth, pole, q, gain, rate) + _section(0, 2, pole2, q2, 1, rate))


def microphone_filter(board):
    """The ten Q15 words of the board's own recorder filter at 8 kHz; None: the S66's serves."""
    if board not in R65_MICROPHONE_FILTER:
        return None
    zero, damping, pole, q, zero2, damping2, pole2, q2, gain = R65_MICROPHONE_FILTER[board]
    return _q15(board, _section(zero, damping, pole, q, gain, 8000) +
                _section(zero2, damping2, pole2, q2, 1, 8000))


# The boards whose stock's Hitachi transceiver driver is the HD155165BP's; the others' is the HD155155's
# (tools/re/sgold_l1_compare.py, doc/hw/gsm-l1-sgold.md "The phones' stocks").
R65_HD155165 = ('c75', 'me75', 'cf75')

# The boards whose stock takes the number of dummy bits in front of a burst from the transceiver's driver
# (tools/re/sgold_l1_programs.py, doc/hw/gsm-l1-sgold.md "The dummy bits").
R65_DUMMY_BY_DRIVER = ('c72', 'cx75', 'm75', *R65_HD155165)

# The boards whose stock keeps the PMIC's second SIM regulator (SUPPLY_ENABLE_1 bit 5) on; the others
# switch it off at their start (doc/hw/sim.md "SGOLD").
R65_SIMB_ON = ('s65', 'sp65', 's66', 'sk65', 'cx75', 'm75')

# The boards whose stock starts with SUPPLY_VOLTAGE_3 = 11 and SUPPLY_ENABLE_3 = 00: VRF3 at 2.7 V,
# switched by its pin; the others' 01 and 20 (doc/hw/gsm-l1-sgold.md "Supplies").
R65_VRF3_PIN = ('s65', 'sp65', 's66', 'sk65', 'cx75', 'm75')
