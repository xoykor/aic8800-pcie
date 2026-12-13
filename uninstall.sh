#!/usr/bin/env bash
set -euo pipefail

if [[ "${EUID}" -ne 0 ]]; then
    echo "Erro: execute como root (ex.: sudo ./uninstall.sh)" >&2
    exit 1
fi

REPO_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PKG_NAME="aic8800-pcie"
PKG_VER="1.0.0"

echo "[1/3] Descarregando módulos AX900 (sem tocar em btusb ou dongles externos)..."
modprobe -r aic8800D80_fdrv 2>/dev/null || true
modprobe -r aic_btusb 2>/dev/null || true

echo "[2/3] Removendo módulos DKMS / diretos..."
if command -v dkms >/dev/null 2>&1; then
    dkms remove -m "ax900-pcie" -v "$PKG_VER" --all 2>/dev/null || true
    rm -rf "/usr/src/ax900-pcie-${PKG_VER}"
    dkms remove -m "$PKG_NAME" -v "$PKG_VER" --all 2>/dev/null || true
    rm -rf "/usr/src/${PKG_NAME}-${PKG_VER}"
fi
make -C "$REPO_DIR" uninstall || true

echo "[3/3] Removendo firmwares AICSemi..."
rm -rf /lib/firmware/aic8800D80 /lib/firmware/aic8800D80X2

echo "Desinstalação concluída."
