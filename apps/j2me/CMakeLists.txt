# SPDX-License-Identifier: MIT
#
# apps/j2me: Java, the list of the games in the Java folders and their output on the CLDC VM
# (doc/java.md). Built only with the VM (every build of FW89's userland): without it the menu
# would list an app whose every call fails with -ENOENT.
if(FW89_JAVA)
	fw89_app(j2me j2me.c icon.c HIDDEN)
endif()
