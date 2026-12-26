#!/usr/bin/env bash
# Enforce USB runtime PM active ("on") for AICSemi internal USB Bluetooth HCI
# interfaces (VID a69c, PID 8d85/8d95/8d81). When the running kernel's btusb
# already carries the AICSemi ZLP quirk (0xa69c:0x8d85), keep btusb bound;
# otherwise bind to aic_btusb without disturbing external Bluetooth dongles.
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

# Always disable USB runtime autosuspend for AICSemi internal BT (btusb_probe resets it to "auto")
if [[ -w "${SYS_UDEV}/power/control" ]]; then
    printf 'on' > "${SYS_UDEV}/power/control" 2>/dev/null || true
fi

# Detect whether the active kernel's btusb module already includes USB_DEVICE(0xa69c, 0x8d85)
btusb_has_aicsemi() {
    local modpath
    modpath="$(modinfo -n btusb 2>/dev/null || true)"
    [[ -n "$modpath" && -f "$modpath" ]] || return 1
    case "$modpath" in
        *.zst) zstd -dc "$modpath" 2>/dev/null | hexdump -ve '1/1 "%02x"' | grep -q '03009ca6858d' ;;
        *.xz)  xz -dc "$modpath" 2>/dev/null   | hexdump -ve '1/1 "%02x"' | grep -q '03009ca6858d' ;;
        *.gz)  gzip -dc "$modpath" 2>/dev/null | hexdump -ve '1/1 "%02x"' | grep -q '03009ca6858d' ;;
        *)     hexdump -ve '1/1 "%02x"' "$modpath" 2>/dev/null | grep -q '03009ca6858d' ;;
    esac
}

if btusb_has_aicsemi; then
    # Keep mainline/patched btusb bound with power/control="on"
    exit 0
fi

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

# Re-assert power/control="on" after bind
if [[ -w "${SYS_UDEV}/power/control" ]]; then
    printf 'on' > "${SYS_UDEV}/power/control" 2>/dev/null || true
fi
