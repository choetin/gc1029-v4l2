# SPDX-License-Identifier: GPL-2.0
obj-m := intel_skl_int3472_discrete.o
intel_skl_int3472_discrete-y := discrete.o discrete_quirks.o clk_and_regulator.o led.o

KDIR ?= /lib/modules/$(shell uname -r)/build
PWD  := $(shell pwd)

CC_IS_CLANG := $(shell grep -hqs '^CONFIG_CC_IS_CLANG=y' \
	$(KDIR)/.config $(KDIR)/include/config/auto.conf && echo y)
ifeq ($(CC_IS_CLANG),y)
  KBUILD_ARGS := LLVM=1
endif

all:
	$(MAKE) -C $(KDIR) M=$(PWD) $(KBUILD_ARGS) modules

clean:
	$(MAKE) -C $(KDIR) M=$(PWD) $(KBUILD_ARGS) clean
	rm -f Module.symvers modules.order

.PHONY: all clean
