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
