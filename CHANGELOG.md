# Changelog

## v1.0.0 (2026-12-13)
- **Modern Kernel & Clang/LTO Support:** Updated `aic8800D80_fdrv` and `aic_btusb` for Linux 6.x–7.x kernels (tested on 7.3.x BORE + Clang/LTO) with DKMS auto-rebuild.
- **PCIe + Internal USB Bluetooth Coexistence:** Initializes the internal USB HCI (`0x40100020 = 0x3`) and uploads `fmacfwbt_8800D80_pcie.bin` cleanly.
- **Isolated `udev` Binding:** Scoped exclusively to AICSemi USB BT IDs (`a69c:8d85`, `a69c:8d95`, `a69c:8d81`) without unloading `btusb` or disturbing external Bluetooth dongles.
- **Bluetooth Audio & Link Stability:**
  - Restored native Bluetooth max TX power (`0x00007F2F`) matching the vendor `fw_patch_table_8800d80_u02.bin` `AICBT_MODE_T` default.
  - Disabled USB runtime autosuspend (`supports_autosuspend = 0`) to prevent mid-stream HCI suspension.
  - Added `URB_ZERO_PACKET` on bulk ACL TX, fixed SCO byte counting on modern kernels, added `aic_find_isoc_alt()`, 4x bulk RX URBs, and removed `mdelay(10)` busy-waits.
- **Idle Scan Burst Throttling (`scan_cooldown_sec=30`):** Throttles repeated background wildcard scans while `wlan0` is disconnected, preventing 2.4 GHz radio starvation on 1T1R combo hardware without delaying directed SSID scans.
- **Quiet Default Logging:** Set `aicwf_dbg_level=1` (`LOGERROR`) by default.
- **Clean Packaging:** Unified `aic8800-pcie` DKMS, `udev`, and `modules-load.d` naming with automatic cleanup of legacy `ax900-pcie` files.
