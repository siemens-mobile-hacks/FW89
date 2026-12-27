# SPDX-License-Identifier: MIT
#
# apps/shortcuts: Settings → Shortcuts, and the picker that the main menu's Options and a held digit
# open. The SGOLD phones have no calls yet, so no speed dial.
set(srcs shortcuts.c pick.c)
if(NOT FW89_SGOLD_FULL)
	list(APPEND srcs speed.c)
endif()
fw89_app(shortcuts ${srcs})
