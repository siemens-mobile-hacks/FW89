############################################################################
# SPDX-License-Identifier: MIT
############################################################################

include $(TOPDIR)/Make.defs

FW89_DIR := $(TOPDIR)/../fw89

# hal/include for hal/boot.h, boardgen's gen/ for the phone's board.h. No register headers.
CFLAGS += -I$(FW89_DIR)/hal/include -I$(FW89_DIR)/gen

CSRCS = pmb887x_board.c

include $(TOPDIR)/boards/Board.mk
