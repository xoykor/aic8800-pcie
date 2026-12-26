#!/usr/bin/env bash
# Installer for AX900 (AIC8800D80 / AIC8800M80P / AIC8800D80X2) PCIe WiFi 6 + Internal USB Bluetooth
# Safe coexistence: NEVER unloads or modifies generic btusb or external USB Bluetooth dongles.
set -euo pipefail

if [[ "${EUID}" -ne 0 ]]; then
    echo "Erro: execute como root (ex.: sudo ./install.sh)" >&2
    exit 1
fi

REPO_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PKG_NAME="aic8800-pcie"
PKG_VER="1.1.3"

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

echo "[1/4] Instalando firmwares AICSemi em /lib/firmware/..."
make -C "$REPO_DIR" install_fw

echo "[2/4] Instalando regra udev e perfil NetworkManager para AICSemi..."
make -C "$REPO_DIR" install_udev
if command -v nmcli >/dev/null 2>&1; then
    nmcli general reload conf 2>/dev/null || true
fi

if command -v dkms >/dev/null 2>&1; then
    echo "[3/4] Registrando e compilando módulos via DKMS (${PKG_NAME}/${PKG_VER})..."
    for old_ver in 1.0.0 1.1.0 1.1.1 1.1.2; do
        dkms remove -m "ax900-pcie" -v "$old_ver" --all 2>/dev/null || true
        rm -rf "/usr/src/ax900-pcie-${old_ver}"
        dkms remove -m "$PKG_NAME" -v "$old_ver" --all 2>/dev/null || true
        rm -rf "/usr/src/${PKG_NAME}-${old_ver}"
    done
    dkms remove -m "$PKG_NAME" -v "$PKG_VER" --all 2>/dev/null || true
    rm -rf "/usr/src/${PKG_NAME}-${PKG_VER}"
    mkdir -p "/usr/src/${PKG_NAME}-${PKG_VER}"
    cp -a "$REPO_DIR/Makefile" "$REPO_DIR/dkms.conf" "$REPO_DIR/drivers" "/usr/src/${PKG_NAME}-${PKG_VER}/"
    make -C "/usr/src/${PKG_NAME}-${PKG_VER}" clean >/dev/null

    dkms add -m "$PKG_NAME" -v "$PKG_VER"
    for kdir in /lib/modules/*/build; do
        [[ -d "$kdir" ]] || continue
        kver="$(basename "$(dirname "$kdir")")"
        echo "  -> Compilando e instalando para kernel ${kver}..."
        dkms build -m "$PKG_NAME" -v "$PKG_VER" -k "$kver"
        dkms install -m "$PKG_NAME" -v "$PKG_VER" -k "$kver" --force
    done
    install -d /etc/modules-load.d
    rm -f /etc/modules-load.d/ax900.conf
    if btusb_has_aicsemi; then
        printf "aic8800D80_fdrv\n" > /etc/modules-load.d/aic8800-pcie.conf
    else
        printf "aic_btusb\naic8800D80_fdrv\n" > /etc/modules-load.d/aic8800-pcie.conf
    fi
else
    echo "[3/4] DKMS não encontrado; compilando e instalando para todos os kernels instalados..."
    for kdir in /lib/modules/*/build; do
        [[ -d "$kdir" ]] || continue
        kver="$(basename "$(dirname "$kdir")")"
        echo "  -> Compilando e instalando para kernel ${kver}..."
        make -C "$REPO_DIR" clean >/dev/null
        make -C "$REPO_DIR" KVER="$kver" install
    done
    make -C "$REPO_DIR" clean >/dev/null
fi

echo "[4/4] Carregando módulos aic8800D80_fdrv (sem tocar em dongles USB externos)..."
modprobe bluetooth
modprobe -r aic8800D80_fdrv 2>/dev/null || true
if ! btusb_has_aicsemi; then
    modprobe -r aic_btusb 2>/dev/null || true
    modprobe aic_btusb
else
    modprobe btusb 2>/dev/null || true
fi
modprobe aic8800D80_fdrv

# Aguarda a re-enumeração USB interna (a69c:8d84 -> a69c:8d85) e garante o bind em aic_btusb
for _ in {1..30}; do
    if lsusb -d a69c:8d85 >/dev/null 2>&1 || lsusb -d a69c:8d95 >/dev/null 2>&1; then
        break
    fi
    sleep 0.2
done

for devpath in /sys/bus/usb/devices/*:1.0; do
    [[ -e "$devpath" ]] || continue
    iface="$(basename "$devpath")"
    /usr/local/libexec/aic8800-pcie-bt-bind.sh "$iface" || true
done

echo ""
echo "=== Status AX900 ==="
lspci -nnk -d a69c: || true
lsusb -d a69c: || true
echo "Instalação concluída com sucesso!"
