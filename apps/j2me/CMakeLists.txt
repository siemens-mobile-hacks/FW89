# SPDX-License-Identifier: MIT
#
# apps/j2me: Java, the screen of a program that runs on the phone's Java VM (doc/java.md). Built
# only with the VM (every build of FW89's userland): without it every call fails with -ENOENT.
if(FW89_JAVA)
	fw89_app(j2me j2me.c ../../sdk/src/jar.c HIDDEN)
endif()
