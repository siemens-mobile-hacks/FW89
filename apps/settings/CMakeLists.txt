# SPDX-License-Identifier: MIT
#
# apps/settings: the phone's settings (doc/ui/README.md, "Settings"). About is apps/about.
set(phone phone.c network.c)
if(FW89_SGOLD_FULL AND NOT FW89_TELEPHONY)
	set(phone) # no GSM
endif()
fw89_app(settings settings.c keys.c profiles.c datetime.c themes.c icon_packs.c fonts.c bluetooth.c
	${phone})
