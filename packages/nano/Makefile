# SPDX-License-Identifier: MIT
ROOT := ../..
FW89_SDK ?= $(ROOT)/build/sgold2-240x320/sdk
OUT := build
NANO := $(OUT)/upstream
PATCHED := $(OUT)/patched/src
VERSION := $(shell python3 -c 'import json; print(json.load(open("fw89.json"))["version"])')
PKG := python3 $(ROOT)/tools/sdk/fw89pkg.py
FLAGS := $(shell $(PKG) flags --sdk $(FW89_SDK)) -I$(NANO)/include -I$(PATCHED)/core \
	-I$(PATCHED)/port/posix -DNJ_ENABLE_SYSTEM_AMR=0 -DNJ_ENABLE_SAX=1 \
	-DNJ_ENABLE_MEDIA=1 -DNJ_ENABLE_JPEG=1 -DNJ_ENABLE_M4V=1 -DNJ_MAX_HEAP=1048576
SRC := $(shell sed -n '/^set(NJ_SOURCES/,/^)/p' $(NANO)/CMakeLists.txt 2>/dev/null | grep '^  src/' | grep -v src/client)
OBJ := $(patsubst %.c,$(OUT)/%.o,$(SRC)) $(OUT)/launcher.o $(OUT)/port.o $(OUT)/network.o $(OUT)/url.o $(OUT)/audio.o $(OUT)/device.o $(OUT)/tools.o

.PHONY: all modules
all:
	$(PKG) build . --sdk $(FW89_SDK) -o $(ROOT)/build/nano/nano.pkg89
	cp $(OUT)/LICENSES.txt $(ROOT)/build/nano/

modules: $(NANO)/CMakeLists.txt
	$(MAKE) $(OUT)/nano.elf $(OUT)/LICENSES.txt

$(NANO)/CMakeLists.txt: upstream.tar.gz
	mkdir -p $(NANO)
	tar xzf $< -C $(NANO)
	touch $@

$(OUT)/LICENSES.txt: $(NANO)/LICENSE $(wildcard $(NANO)/docs/licenses/*.txt)
	cat $^ > $@

$(OUT)/launcher.o: fw89.json
$(OUT)/launcher.o: FLAGS += -DFW89_APP_VERSION='"$(VERSION)"'

$(OUT)/nano.elf: $(OBJ)
	$(PKG) elf --sdk $(FW89_SDK) -o $@ $^

# All VM translation units must see the same private heap layout, including
# sources that include nj_internal.h relative to their own directory.
$(PATCHED)/.ready: $(NANO)/CMakeLists.txt Makefile interp.patch gfx.patch heap.patch rms.patch \
		http.patch
	@mkdir -p $(PATCHED)
	cp -R $(NANO)/src/. $(PATCHED)/
	patch --batch -s -d $(PATCHED) -p0 < interp.patch
	patch --batch -s -d $(PATCHED)/gfx -p0 < gfx.patch
	patch --batch -s -d $(PATCHED)/core -p0 < heap.patch
	patch --batch -s -d $(PATCHED)/midp -p0 < rms.patch
	patch --batch -s -d $(PATCHED)/midp -p0 < http.patch
	touch $@

$(OUT)/src/core/nj_lib_math.o: FLAGS += -I. -O2
# Keep the threaded dispatch sites separate on ARM926.
$(OUT)/src/core/nj_interp.o: FLAGS += -I. -O3 -fno-gcse -fno-crossjumping -DNJ_THREADED_DISPATCH=1 -DNJ_FW89_LOOPS=1
$(OUT)/src/midp/nj_lib_lcdui.o: FLAGS += -O2
$(OUT)/src/midp/nj_lib_midlet.o: FLAGS += -I.
$(OUT)/src/gfx/%.o: FLAGS += -O3
$(addprefix $(OUT)/src/core/,nj_heap.o nj_string.o nj_lib_string.o nj_thread.o nj_vm.o nj_class.o): FLAGS += -O2
$(OUT)/src/midp/nj_lib_datagram.o: FLAGS += -DNJ_USE_LIBC=0
$(OUT)/src/%.o: $(NANO)/src/%.c $(PATCHED)/.ready Makefile
	@mkdir -p $(@D)
	@arm-none-eabi-gcc $(FLAGS) -MMD -c $(PATCHED)/$*.c -o $@

$(OUT)/url.o: $(ROOT)/apps/market/url.c Makefile
	arm-none-eabi-gcc $(FLAGS) -MMD -c $< -o $@

$(OUT)/%.o: %.c Makefile | $(PATCHED)/.ready
	arm-none-eabi-gcc $(FLAGS) -Wall -Wextra -Werror -MMD -c $< -o $@

-include $(OBJ:.o=.d)
