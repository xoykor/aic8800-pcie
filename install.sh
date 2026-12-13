#!/usr/bin/env bash
# Installer for aic8800-pcie (AIC8800D80 / AIC8800M80P / AIC8800D80X2) PCIe WiFi 6 + BT initializer
# Mainline Linux btusb handles the internal USB Bluetooth HCI (a69c:8d85 / a69c:8d95).
set -euo pipefail

if [[ "${EUID}" -ne 0 ]]; then
    echo "Erro: execute como root (ex.: sudo ./install.sh)" >&2
    exit 1
fi

REPO_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PKG_NAME="aic8800-pcie"
PKG_VER="1.1.0"

echo "[1/4] Instalando firmwares AICSemi em /lib/firmware/..."
make -C "$REPO_DIR" install_fw

echo "[2/4] Removendo regras udev legadas (btusb nativo assume automaticamente)..."
rm -f /etc/udev/rules.d/99-aic8800-pcie-bt.rules /usr/local/libexec/aic8800-pcie-bt-bind.sh \
      /etc/udev/rules.d/99-ax900-bt.rules /usr/local/libexec/ax900-bt-bind.sh
udevadm control --reload-rules || true

if command -v dkms >/dev/null 2>&1; then
    echo "[3/4] Registrando e compilando módulo via DKMS (${PKG_NAME}/${PKG_VER})..."
    for old_ver in $(dkms status -m "ax900-pcie" 2>/dev/null | awk -F'[,:/ ]+' '{print $2}' | sort -u); do
        dkms remove -m "ax900-pcie" -v "$old_ver" --all 2>/dev/null || true
        rm -rf "/usr/src/ax900-pcie-${old_ver}"
    done
    for old_ver in $(dkms status -m "$PKG_NAME" 2>/dev/null | awk -F'[,:/ ]+' '{print $2}' | sort -u); do
        dkms remove -m "$PKG_NAME" -v "$old_ver" --all 2>/dev/null || true
        rm -rf "/usr/src/${PKG_NAME}-${old_ver}"
    done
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
    printf "aic8800D80_fdrv\n" > /etc/modules-load.d/aic8800-pcie.conf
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

echo "[4/4] Carregando btusb nativo e aic8800D80_fdrv..."
modprobe -r aic_btusb 2>/dev/null || true
modprobe btusb
modprobe -r aic8800D80_fdrv 2>/dev/null || true
modprobe aic8800D80_fdrv

echo ""
echo "=== Status aic8800-pcie ==="
lspci -nnk -d a69c: || true
lsusb -d a69c: || true
echo "Instalação concluída com sucesso!"
