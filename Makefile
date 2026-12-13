KVER ?= $(shell uname -r)
KDIR ?= /lib/modules/$(KVER)/build
FW_DEST ?= /lib/firmware
UDEV_DEST ?= /etc/udev/rules.d
LIBEXEC_DEST ?= /usr/local/libexec

.PHONY: all modules fdrv clean install install_fw uninstall load unload

all: modules

modules: fdrv

fdrv:
	$(MAKE) -C drivers/aic8800_fdrv KVER=$(KVER) KDIR=$(KDIR) modules

clean:
	$(MAKE) -C drivers/aic8800_fdrv clean

install_fw:
	install -d $(FW_DEST)/aic8800D80 $(FW_DEST)/aic8800D80X2
	install -m 644 fw/aic8800D80/* $(FW_DEST)/aic8800D80/
	install -m 644 fw/aic8800D80X2/* $(FW_DEST)/aic8800D80X2/

install: modules install_fw
	install -d /lib/modules/$(KVER)/kernel/drivers/net/wireless/aic8800D80
	install -m 644 drivers/aic8800_fdrv/aic8800D80_fdrv.ko /lib/modules/$(KVER)/kernel/drivers/net/wireless/aic8800D80/
	rm -f /lib/modules/$(KVER)/kernel/drivers/bluetooth/aic_btusb.ko
	rm -f $(UDEV_DEST)/99-aic8800-pcie-bt.rules $(LIBEXEC_DEST)/aic8800-pcie-bt-bind.sh \
	      $(UDEV_DEST)/99-ax900-bt.rules $(LIBEXEC_DEST)/ax900-bt-bind.sh
	udevadm control --reload-rules || true
	depmod -a $(KVER)
	install -d /etc/modules-load.d
	rm -f /etc/modules-load.d/ax900.conf
	printf "aic8800D80_fdrv\n" > /etc/modules-load.d/aic8800-pcie.conf

uninstall:
	rm -f /lib/modules/$(KVER)/kernel/drivers/net/wireless/aic8800D80/aic8800D80_fdrv.ko
	rm -f /lib/modules/$(KVER)/kernel/drivers/bluetooth/aic_btusb.ko
	rm -f /etc/modules-load.d/aic8800-pcie.conf /etc/modules-load.d/ax900.conf
	rm -f $(UDEV_DEST)/99-aic8800-pcie-bt.rules $(LIBEXEC_DEST)/aic8800-pcie-bt-bind.sh \
	      $(UDEV_DEST)/99-ax900-bt.rules $(LIBEXEC_DEST)/ax900-bt-bind.sh
	udevadm control --reload-rules || true
	depmod -a $(KVER)

load:
	modprobe btusb
	-rmmod aic8800D80_fdrv 2>/dev/null || true
	insmod drivers/aic8800_fdrv/aic8800D80_fdrv.ko

unload:
	-rmmod aic8800D80_fdrv 2>/dev/null || true
