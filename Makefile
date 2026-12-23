# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 divilis <choetin@gmail.com>
obj-m := gc1029.o

KDIR ?= /lib/modules/$(shell uname -r)/build
PWD  := $(shell pwd)

CC_IS_CLANG := $(shell grep -hqs '^CONFIG_CC_IS_CLANG=y' \
	$(KDIR)/.config $(KDIR)/include/config/auto.conf && echo y)
ifeq ($(CC_IS_CLANG),y)
  KBUILD_ARGS := LLVM=1
endif

all:
	$(MAKE) -C $(KDIR) M=$(PWD) $(KBUILD_ARGS) modules

install: all
	$(MAKE) -C $(KDIR) M=$(PWD) $(KBUILD_ARGS) modules_install
	depmod -a

clean:
	$(MAKE) -C $(KDIR) M=$(PWD) $(KBUILD_ARGS) clean
	rm -f Module.symvers modules.order

.PHONY: all install clean
