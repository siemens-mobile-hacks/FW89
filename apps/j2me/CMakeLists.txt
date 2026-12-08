# SPDX-License-Identifier: MIT
#
# apps/j2me: Java, the list of the jars under /data/java and their output on the CLDC VM
# (doc/java.md). Built only with the VM (tools/fw89.py build --java): without it the menu
# would list an app whose every call fails with -ENOENT.
if(FW89_JAVA)
	fw89_app(j2me j2me.c)
endif()
