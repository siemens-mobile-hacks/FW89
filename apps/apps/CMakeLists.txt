# SPDX-License-Identifier: MIT
#
# apps/apps: the installed UI apps and the Java programs (the menu's key 7) and Settings → Apps
# (D111). It uses the headers for FW89's own apps, fw89/system/store.h and jars.h.
fw89_app(apps apps.c packages.c java.c java_options.c uninstall.c icon.c work.c ../j2me/jars.c ../files/fop.c)
