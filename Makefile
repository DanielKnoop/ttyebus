ifneq ($(KERNELRELEASE),)
obj-m := ttyebus.o
ttyebus-y := ttyebusm.o
else
KDIR ?= /lib/modules/$(shell uname -r)/build
HOSTCC ?= cc
.PHONY: all module check clean
all: module ttyebus-zero-w.dtbo

module:
	$(MAKE) -C "$(KDIR)" M="$(CURDIR)" W=1 KCFLAGS=-Werror modules

ttyebus-zero-w.dtbo: ttyebus-zero-w-overlay.dts
	dtc -@ -I dts -O dtb -o $@ $<

check: all
	$(HOSTCC) -std=c11 -Wall -Wextra -Werror -O2 tests/pl011.c -o tests/pl011
	./tests/pl011
	$(CROSS_COMPILE)gcc -std=c11 -Wall -Wextra -Werror -O2 tests/mode.c -o tests/mode
	qemu-arm -L /usr/arm-linux-gnueabihf tests/mode
	python3 tests/check.py

clean:
	$(MAKE) -C "$(KDIR)" M="$(CURDIR)" clean
	$(RM) tests/pl011 tests/mode ttyebus-zero-w.dtbo
endif
