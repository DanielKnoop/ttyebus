ifneq ($(KERNELRELEASE),)
obj-m := ttyebus_gpio_direkt.o
ttyebus_gpio_direkt-y := port.o telegramm.o
else
KDIR ?= /lib/modules/$(shell uname -r)/build
.PHONY: all module clean
all: module ttyebus-gpio-tx.dtbo

module:
	$(MAKE) -C "$(KDIR)" M="$(CURDIR)" W=1 KCFLAGS=-Werror modules

ttyebus-gpio-tx.dtbo: ttyebus-gpio-tx-overlay.dts
	dtc -@ -I dts -O dtb -o $@ $<

clean:
	$(MAKE) -C "$(KDIR)" M="$(CURDIR)" clean
	$(RM) ttyebus-gpio-tx.dtbo
endif
