# SPDX-License-Identifier: MIT
#
# Shared rules of the SDK templates (sdk/guide.md). FW89_SDK is a firmware build's OUT/sdk;
# point it at yours: make FW89_SDK=/path/to/FW89/build/sgold2-240x320/sdk
TEMPLATES := $(dir $(lastword $(MAKEFILE_LIST)))
FW89_SDK ?= $(if $(wildcard $(TEMPLATES)../sdk.json),$(TEMPLATES)..,$(TEMPLATES)../../build/sgold2-240x320/sdk)
FW89PKG ?= python3 $(TEMPLATES)../../tools/sdk/fw89pkg.py
CFLAGS ?= -Wall -Wextra

%.o: %.c
	$(FW89PKG) cc --sdk $(FW89_SDK) $(CFLAGS) -c $< -o $@

clean:
	rm -f *.o *.elf *.so *.pkg89
.PHONY: clean
