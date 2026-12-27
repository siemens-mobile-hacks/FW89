# SPDX-License-Identifier: MIT
"""What each SGOLD phone's stock firmware does, per FW89 board name, as the extractors in tools/re/
read it from the stocks (doc/hw/sgold-board-facts.md). Their --check compares a dump with these
tables; boardgen takes its board data from them."""

# The boards whose stock runs the card driver of the display bridge's card controller (registers
# 6000-613E, the bridge identity check 0000 & FC == 68): tools/re/stock_card.py, facts 1-6.
R65_CARD_SLOT = ('s66', 's65', 'sp65', 'cx75', 'm75')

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

# The PMIC route each stock takes to the loudspeaker, and a gain it was seen to use there (register 50, an
# attenuation: a higher code is quieter; tools/re/stock_speaker.py, doc/hw/sgold-board-facts.md facts
# 30-32). S66, S65 and CX70: the S66 stock's in its media player. The others: their start melody's, at
# the ringer volume the dump was left with, so not their loudest. The M75 dump's melody is muted: the
# CX75's. SP65, M65 and C6V play no melody: their nearest relative's.
R65_SPEAKER = {
    **{b: ('mono', 0x83) for b in ('s66', 's65', 'cx70')},
    **{b: ('mono', 0x8B) for b in ('sp65', 'cx65', 'm65', 'c65', 'c6v', 'c72')},
    **{b: ('mono', 0x8C) for b in ('sl65', 'sk65')},
    'cf75': ('mono', 0x92),
    **{b: ('mixed', 0x8B) for b in ('c75', 'me75')},
    **{b: ('sirius', 0x90) for b in ('cx75', 'm75')},
}
