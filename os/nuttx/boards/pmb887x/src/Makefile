############################################################################
# SPDX-License-Identifier: MIT
############################################################################

include $(TOPDIR)/Make.defs

FW89_DIR := $(TOPDIR)/../fw89

# hal/include for hal/boot.h, boardgen's gen/ for the phone's board.h, platform/include for
# /dev/keys' events and the flash map, siesexit for the EXIT log (fw89_crash.c, fw89_logs.c). No register
# headers.
CFLAGS += -I$(FW89_DIR)/hal/include -I$(FW89_DIR)/gen -I$(FW89_DIR)/platform/include
CFLAGS += -I$(FW89_DIR)/siesexit/include

CSRCS = pmb887x_board.c fw89_syslog.c pmb887x_input.c fw89_apps_area.c fw89_apps_flash.c
ifneq ($(CONFIG_PMB887X_SGOLD_DIAG),y)
CSRCS += pmb887x_power.c fw89_crash_stop.c
else ifeq ($(CONFIG_PMB887X_SGOLD_FULL)$(CONFIG_FW89_RAMBOOT),y)
CSRCS += fw89_crash_stop.c
endif

ifeq ($(CONFIG_PMB887X_SGOLD_FULL),y)
CSRCS += fw89_sgold_storage.c fw89_storage_progress.c fw89_disk_resize.c fw89_storage_cut.c pmb887x_power.c fw89_logs.c fw89_crash.c \
	fw89_usb_snapshot.c
CFLAGS += -I$(TOPDIR)/fs/sieffs/sieffs/include -I$(TOPDIR)/fs/sieffs/sieffs/src
ifneq ($(CONFIG_FW89_RAMBOOT),y)
CSRCS += fw89_update.c
endif
else ifeq ($(CONFIG_FS_SIEFFS),y)
CSRCS += fw89_data.c fw89_storage_progress.c fw89_disk_resize.c fw89_storage_cut.c fw89_logs.c fw89_crash.c fw89_hang_test.c fw89_usb_snapshot.c \
	fw89_update.c
CFLAGS += -I$(TOPDIR)/fs/sieffs/sieffs/include -I$(TOPDIR)/fs/sieffs/sieffs/src
endif

ifeq ($(CONFIG_FS_FAT),y)
CSRCS += fw89_card.c
endif

ifeq ($(CONFIG_FS_ROMFS),y)
CSRCS += fw89_rom.c
endif

ifeq ($(CONFIG_FW89_APPFS),y)
CSRCS += fw89_appfs.c
endif

include $(TOPDIR)/boards/Board.mk
