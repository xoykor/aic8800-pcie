KVER ?= $(shell uname -r)
KDIR ?= /lib/modules/$(KVER)/build
FW_DEST ?= /lib/firmware
UDEV_DEST ?= /etc/udev/rules.d
LIBEXEC_DEST ?= /usr/local/libexec
NM_CONF_DEST ?= /etc/NetworkManager/conf.d

.PHONY: all modules fdrv btusb clean install install_fw install_udev uninstall load unload

all: modules

modules: fdrv btusb

fdrv:
	$(MAKE) -C drivers/aic8800_fdrv KVER=$(KVER) KDIR=$(KDIR) modules

btusb:
	$(MAKE) -C drivers/aic_btusb KVER=$(KVER) KDIR=$(KDIR) modules

clean:
	$(MAKE) -C drivers/aic8800_fdrv clean
	$(MAKE) -C drivers/aic_btusb clean

install_fw:
	install -d $(FW_DEST)/aic8800D80 $(FW_DEST)/aic8800D80X2
	install -m 644 fw/aic8800D80/* $(FW_DEST)/aic8800D80/
	install -m 644 fw/aic8800D80X2/* $(FW_DEST)/aic8800D80X2/

install_udev:
	install -d $(LIBEXEC_DEST) $(UDEV_DEST) $(NM_CONF_DEST)
	rm -f $(UDEV_DEST)/99-ax900-bt.rules $(LIBEXEC_DEST)/ax900-bt-bind.sh
	install -m 755 udev/aic8800-pcie-bt-bind.sh $(LIBEXEC_DEST)/aic8800-pcie-bt-bind.sh
	install -m 644 udev/99-aic8800-pcie-bt.rules $(UDEV_DEST)/99-aic8800-pcie-bt.rules
	install -m 644 udev/90-aic8800-pcie-nm.conf $(NM_CONF_DEST)/90-aic8800-pcie.conf
	udevadm control --reload-rules || true

install: modules install_fw install_udev
	install -d /lib/modules/$(KVER)/kernel/drivers/net/wireless/aic8800D80
	install -d /lib/modules/$(KVER)/kernel/drivers/bluetooth
	install -m 644 drivers/aic8800_fdrv/aic8800D80_fdrv.ko /lib/modules/$(KVER)/kernel/drivers/net/wireless/aic8800D80/
	install -m 644 drivers/aic_btusb/aic_btusb.ko /lib/modules/$(KVER)/kernel/drivers/bluetooth/
	depmod -a $(KVER)
	install -d /etc/modules-load.d
	rm -f /etc/modules-load.d/ax900.conf
	printf "aic_btusb\naic8800D80_fdrv\n" > /etc/modules-load.d/aic8800-pcie.conf

uninstall:
	rm -f /lib/modules/$(KVER)/kernel/drivers/net/wireless/aic8800D80/aic8800D80_fdrv.ko
	rm -f /lib/modules/$(KVER)/kernel/drivers/bluetooth/aic_btusb.ko
	rm -f /etc/modules-load.d/aic8800-pcie.conf /etc/modules-load.d/ax900.conf
	rm -f $(UDEV_DEST)/99-aic8800-pcie-bt.rules $(LIBEXEC_DEST)/aic8800-pcie-bt-bind.sh \
	      $(NM_CONF_DEST)/90-aic8800-pcie.conf \
	      $(UDEV_DEST)/99-ax900-bt.rules $(LIBEXEC_DEST)/ax900-bt-bind.sh
	udevadm control --reload-rules || true
	depmod -a $(KVER)

load:
	modprobe bluetooth
	-rmmod aic8800D80_fdrv 2>/dev/null || true
	-rmmod aic_btusb 2>/dev/null || true
	insmod drivers/aic_btusb/aic_btusb.ko
	insmod drivers/aic8800_fdrv/aic8800D80_fdrv.ko

unload:
	-rmmod aic8800D80_fdrv 2>/dev/null || true
	-rmmod aic_btusb 2>/dev/null || true
