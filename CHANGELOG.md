# Changelog

## v1.1.3 (2026-12-26)
- **Non-Blocking Firmware Assert Handling (`fw_no_assert_halt=1`):** Optionally applies a version-checked in-SRAM override before releasing the embedded CPU so non-fatal firmware assertions notify the host mailbox (`PCIE_FW_ERR_BIT`) and log a rate-limited kernel warning instead of disabling interrupts and halting the SoC (keeping all `.bin` firmware files untouched on disk).
- **Internal SoC Crash Recovery (No PCIe Bus Reset):** Handles fatal `PCIE_FW_ERR_BIT` exceptions and command queue timeouts by resetting only the embedded SoC cores (`aicwf_pcie_preboot_init()`), reloading firmware, and restoring the active Wi-Fi interface with a 10-second cooldown.
- **PCIe Probe Error-Path Fix:** Releases IRQ, MSI, BAR mappings, and memory cleanly in `aicwf_pcie_probe()` when `aicwf_pcie_setst()` fails, preventing kernel IRQ/MSI domain warnings. Also reordered `pci_disable_msi()` before `pci_disable_device()` in `aicwf_pcie_remove()`.
- **USB Runtime PM & Native `btusb` Auto-Detection:** Triggers `aic8800-pcie-bt-bind.sh` on `add|bind` so `power/control` remains `"on"` for `a69c:8d85/8d95/8d81` even after `btusb_probe()` runs, and automatically keeps `btusb` bound when the running kernel already carries `USB_DEVICE(0xa69c, 0x8d85)`.
- **Driver-Scoped NetworkManager Stability (`90-aic8800-pcie.conf`):** Sets `wifi.scan-rand-mac-address=no` only for `driver:aic8800D80_fdrv` to stop periodic `wlan0` teardown/recreation cycles during background scans while keeping normal Wi-Fi functionality active.
- **Safe Module Unload & PCIe Unbind:** Quiesces PCIe mailbox IRQs and embedded DMA, clears `pcidev->rwnx_hw`, and calls `synchronize_irq()` in `rwnx_platform_off()` before freeing `wiphy`, fixing a use-after-free race during `modprobe -r aic8800D80_fdrv` or PCIe unbind.

## v1.1.2 (2026-12-22)
- **Linux 7.4 Compatibility:** Updated `rwnx_cfg80211_add_key`, `rwnx_cfg80211_get_key`, `rwnx_cfg80211_del_key`, and internal `add_key` call in `drivers/aic8800_fdrv/rwnx_main.c` for the Linux 7.4 `cfg80211_ops` change from `bool pairwise` to `enum nl80211_key_type type` (guarded with `LINUX_VERSION_CODE >= KERNEL_VERSION(7, 4, 0)`).

## v1.1.1 (2026-12-14)
- **Bluetooth `URB_ZERO_PACKET` Fix Out of the Box:** Temporarily restored `aic_btusb` and isolated `udev` binding (`a69c:8d85/8d95/8d81`) so current kernels get `URB_ZERO_PACKET` on 512-byte bulk OUT transfers, preventing `link tx timeout` / stalled connections under concurrent A2DP AAC and BR/EDR HID traffic.
- **Full Bluetooth 5.4 Feature Support:** Removed the 4 unnecessary `HCI_QUIRK_BROKEN_*` quirks from `aic_btusb.c` (`ERR_DATA_REPORTING`, `ENHANCED_SETUP_SYNC_CONN`, `MWS_TRANSPORT_CONFIG`, `LOCAL_EXT_FEATURES_PAGE_2`).
- **Upstream Patch Reference:** Added [`patches/0001-Bluetooth-btusb-Add-URB_ZERO_PACKET-quirk-for-AICSem.patch`](patches/0001-Bluetooth-btusb-Add-URB_ZERO_PACKET-quirk-for-AICSem.patch) (submitted to `linux-bluetooth`). `aic_btusb` will be dropped again once the upstream `btusb` fix lands in mainline/stable kernels.
- Kept all `v1.1.0` `drivers/aic8800_fdrv/` codebase cleanups (~15,000 lines of unused code removed).

## v1.1.0 (2026-12-13)
- **Mainline `btusb` Support:** Removed out-of-tree `aic_btusb` and custom `udev` bind scripts; the internal USB Bluetooth controller (`a69c:8d85`) now runs directly on the mainline Linux `btusb` driver (verified A2DP SBC-XQ, HFP mSBC/CVSD, Bluetooth 5.4).
- **Codebase Cleanup:** Stripped ~15,000 lines of unused SDIO, USB, bridge, beamformer, debugfs, and legacy Android platform code from `drivers/aic8800_fdrv/`.
- **Clean Upgrade Path:** `install.sh`, `Makefile`, and `aic8800-pcie-dkms` automatically remove legacy `aic_btusb` and `udev` rules on upgrade.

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
