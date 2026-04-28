# Makefile — axi_hub kernel module
#
# Cross-compilación para Zynq-7000 (ARM Cortex-A9):
#   make ARCH=arm CROSS_COMPILE=arm-linux-gnueabihf- KDIR=/path/to/kernel
#
# Compilación nativa en la placa (si tenés kernel-headers instalados):
#   make

obj-m := axi_hub.o

KDIR ?= /lib/modules/$(shell uname -r)/build

all:
	$(MAKE) -C $(KDIR) M=$(PWD) modules

clean:
	$(MAKE) -C $(KDIR) M=$(PWD) clean

install:
	$(MAKE) -C $(KDIR) M=$(PWD) modules_install
	depmod -A
