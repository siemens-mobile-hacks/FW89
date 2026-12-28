# SPDX-License-Identifier: MIT
ROOT := ../..
FW89_SDK ?= $(ROOT)/build/sgold2-240x320-debug/sdk
OUT := $(ROOT)/build/nano
NANO ?= $(OUT)/upstream
REV := 199065c67357f2b935192447be0297776bcfe1e6
PKG := python3 $(ROOT)/tools/sdk/fw89pkg.py
FLAGS := $(shell $(PKG) flags --sdk $(FW89_SDK)) -I$(NANO)/include -I$(NANO)/src/core \
	-I$(NANO)/src/port/posix -DNJ_ENABLE_SYSTEM_AMR=0 -DNJ_ENABLE_SAX=1 \
	-DNJ_ENABLE_MEDIA=1 -DNJ_ENABLE_JPEG=1 -DNJ_ENABLE_M4V=1 -DNJ_MAX_HEAP=1048576
SRC := $(shell sed -n '/^set(NJ_SOURCES/,/^)/p' $(NANO)/CMakeLists.txt 2>/dev/null | grep '^  src/' | grep -v src/client)
OBJ := $(patsubst %.c,$(OUT)/%.o,$(SRC)) $(OUT)/launcher.o $(OUT)/port.o $(OUT)/network.o $(OUT)/url.o $(OUT)/audio.o $(OUT)/device.o $(OUT)/tools.o

.PHONY: all fetch
all: fetch
	$(MAKE) $(OUT)/nano.pkg89

fetch:
	@if ! test -e $(NANO)/CMakeLists.txt; then \
		git init -q $(NANO) && git -C $(NANO) fetch --depth 1 https://github.com/lucinhu/nano_j2me $(REV) && git -C $(NANO) checkout -q FETCH_HEAD; fi
	@test "$$(git -C $(NANO) rev-parse HEAD)" = "$(REV)"

$(OUT)/LICENSES.txt: $(NANO)/LICENSE $(wildcard $(NANO)/docs/licenses/*.txt)
	cat $^ > $@

$(OUT)/nano.pkg89: $(OUT)/nano.elf $(OUT)/LICENSES.txt
	$(PKG) pkg -o $@ --name nano --version 0.6.4 --title "Nano J2ME" --res LICENSES.txt=$(OUT)/LICENSES.txt $<

$(OUT)/nano.elf: $(OBJ)
	$(PKG) elf --firmware --sdk $(FW89_SDK) -o $@ $^

# Optimize the hot bytecode loop without growing the entire runtime.
$(OUT)/src/core/nj_interp.o: FLAGS += -O2 -DNJ_THREADED_DISPATCH=1
$(OUT)/audio.o: FLAGS += -I$(ROOT)/services/audiod/include -I$(ROOT)/services/audiod/decoder/include -I$(ROOT)/lib/bus/include -I$(ROOT)/lib/tags/include
$(OUT)/src/midp/nj_lib_datagram.o: FLAGS += -DNJ_USE_LIBC=0
$(OUT)/src/%.o: $(NANO)/src/%.c Makefile
	@mkdir -p $(@D)
	@arm-none-eabi-gcc $(FLAGS) -MMD -c $< -o $@

$(OUT)/url.o: $(ROOT)/apps/market/url.c Makefile
	arm-none-eabi-gcc $(FLAGS) -MMD -c $< -o $@

$(OUT)/%.o: %.c Makefile
	arm-none-eabi-gcc $(FLAGS) -Wall -Wextra -Werror -MMD -c $< -o $@

-include $(OBJ:.o=.d)
