#!/usr/bin/env bash
# Bind ONLY AICSemi internal USB Bluetooth HCI interfaces (VID a69c, PID 8d85/8d95/8d81)
# to aic_btusb without disturbing generic btusb or any external USB Bluetooth dongles.
set -euo pipefail

IFACE="${1:-}"
if [[ -z "$IFACE" ]]; then
    exit 0
fi

SYS_IFACE="/sys/bus/usb/devices/${IFACE}"
SYS_UDEV="${SYS_IFACE}/.."

if [[ ! -d "$SYS_IFACE" || ! -f "${SYS_UDEV}/idVendor" || ! -f "${SYS_UDEV}/idProduct" ]]; then
    exit 0
fi

VID="$(tr '[:upper:]' '[:lower:]' < "${SYS_UDEV}/idVendor")"
PID="$(tr '[:upper:]' '[:lower:]' < "${SYS_UDEV}/idProduct")"

# Strict hardware safety check: ONLY act on AICSemi Bluetooth USB IDs
if [[ "$VID" != "a69c" ]]; then
    exit 0
fi
case "$PID" in
    8d85|8d95|8d81) ;;
    *) exit 0 ;;
esac

modprobe aic_btusb 2>/dev/null || true

if [[ ! -d /sys/bus/usb/drivers/aic_btusb ]]; then
    exit 0
fi

# Already bound to aic_btusb?
if [[ -L "${SYS_IFACE}/driver" ]]; then
    CUR_DRV="$(basename "$(readlink -f "${SYS_IFACE}/driver")")"
    if [[ "$CUR_DRV" == "aic_btusb" ]]; then
        exit 0
    fi
    if [[ "$CUR_DRV" == "btusb" ]]; then
        printf '%s' "$IFACE" > /sys/bus/usb/drivers/btusb/unbind 2>/dev/null || true
    fi
fi

printf '%s' "$IFACE" > /sys/bus/usb/drivers/aic_btusb/bind 2>/dev/null || true
