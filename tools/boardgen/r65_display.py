# SPDX-License-Identifier: MIT
"""The display path of each SGOLD (PMB8875) board, as its stock drives it (doc/hw/sgold-r65-peripherals.md,
doc/hw/sgold-sirius.md, doc/hw/sgold-sk65.md, doc/hw/sgold-small-panels.md). tools/re/stock_display.py
--check compares it with the stocks.

board -> (bridge, wide, panel, width, height)
  bridge: 's1d13716', 's1d13732' or None (serial DIF straight to the panel)
  wide:   the stock starts the bridge in 16-bit mode (00/14/1600); otherwise 8-bit (40/4C/00/80/03)
  panel:  the panel controller FW89 drives (tools/boardgen/overlay.py PANELS)
  width, height: the panel's visible pixels; FW89 renders 132x176 and drops what doesn't fit
"""

R65_DISPLAY = {
    's66': ('s1d13716', True, 'lr38826', 132, 176),
    's65': ('s1d13716', True, 'lr38826', 132, 176),
    'sp65': ('s1d13716', True, 'lr38826', 132, 176),
    'cx65': ('s1d13716', False, 'lr38826', 132, 176),
    'cx70': ('s1d13716', False, 'lr38826', 132, 176),
    'm65': ('s1d13716', False, 'lr38826', 132, 176),
    'c75': ('s1d13716', False, 'ssd1286', 132, 176),
    'me75': ('s1d13716', False, 'ssd1286', 132, 176),
    'cx75': ('s1d13732', True, 'pcf8882', 132, 176),
    'm75': ('s1d13732', True, 'ssd1286', 132, 176),
    'sk65': (None, True, 'lr38826', 132, 176),
    # The traced types of doc/hw/sgold-small-panels.md (codes 28, 2A, 39); the stocks also select
    # codes 29/2F (c65, c6v), 36 (c72) and 37 (cf75) on other straps, not yet driven.
    'c65': ('s1d13716', False, 'lh15kah2', 130, 130),
    'c6v': ('s1d13716', False, 'lh15kah2', 130, 130),
    'c72': ('s1d13716', False, 'lh15kah2', 130, 130),
    'sl65': ('s1d13716', False, 'l2f50250', 130, 130),
    'cf75': ('s1d13716', False, 's6b33b2', 128, 160),
}
