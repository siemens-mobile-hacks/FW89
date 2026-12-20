# SPDX-License-Identifier: MIT
#
# A package: the textutil library and a program using it, with a resource file, installed
# together (fw89pkg.py pkg). Install it from Files; uninstalling the program also removes the
# library if nothing else uses it.
shout.pkg89: textutil.elf shout.elf motd.txt
	$(FW89PKG) pkg -o $@ --name shout --version 1.0 --title Shout --title-lang ru=Крик \
		--res motd.txt=motd.txt textutil.elf shout.elf

textutil.elf: ../library/textutil.c
	$(FW89PKG) cc --sdk $(FW89_SDK) $(CFLAGS) -c $< -o textutil.o
	$(FW89PKG) elf --sdk $(FW89_SDK) -o $@ textutil.o

shout.elf: shout.o textutil.elf
	$(FW89PKG) elf --sdk $(FW89_SDK) --lib textutil.elf -o $@ shout.o

include ../common.mk
