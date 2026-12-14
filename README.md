# aic8800-pcie

Linux PCIe Wi-Fi 6 + internal USB Bluetooth driver (**DKMS**) for **AICSemi AIC8800D80 / AIC8800M80P** cards (PCI `a69c:8d80`, internal USB BT `a69c:8d84` -> `a69c:8d85`, e.g. **Fenvi FV-AX900Pro**), updated for modern Linux kernels (**6.x – 7.x**, Clang/LTO).

![Fenvi FV-AX900Pro (AIC8800M80P)](docs/fv-ax900pro.png)

## Supported Hardware
| Chip / Card | PCI ID | Internal USB BT ID | Status |
| :--- | :--- | :--- | :--- |
| **AIC8800D80 / AIC8800M80P** (e.g. Fenvi FV-AX900Pro) | `a69c:8d80` | `a69c:8d84` -> `a69c:8d85` | **Tested & Verified** |
| **AIC8800D80X2 / AIC8800M80X2P** | `a69c:8d90` | `a69c:8d95` | Experimental / Untested |

## Key Features & Improvements
- **Modern Kernel & Clang/LTO Support:** Compiles cleanly on Linux 6.x and 7.x kernels (tested on CachyOS 7.3.x BORE + LTO) with DKMS auto-rebuild.
- **PCIe + Bluetooth Coexistence (`aic8800D80_fdrv` + `aic_btusb`):**
  - Uploads `fmacfwbt_8800D80_pcie.bin` and initializes the internal USB HCI (`0x40100020 = 0x3`) cleanly.
  - Temporarily ships `aic_btusb` (with isolated `udev` binding for `a69c:8d85/8d95/8d81` and the 4 unnecessary `HCI_QUIRK_BROKEN_*` quirks removed) to provide `URB_ZERO_PACKET` on 512-byte bulk OUT transfers, preventing `link tx timeout` / stalled connections under concurrent A2DP AAC audio and BR/EDR HID controller load.
  - **Upstream Kernel Fix:** Submitted to `linux-bluetooth` ([lore.kernel.org](https://lore.kernel.org/r/20261213-aic8800-zlp-v1-1-0069d8d1fbb3@ufrn.edu.br) | [Patchwork](https://patchwork.kernel.org/series/1242249/) | [`patches/0001-Bluetooth-btusb-Add-URB_ZERO_PACKET-quirk-for-AICSem.patch`](patches/0001-Bluetooth-btusb-Add-URB_ZERO_PACKET-quirk-for-AICSem.patch)). Once this lands in mainline/stable distro kernels, `aic_btusb` will be dropped in favor of mainline `btusb`.
- **Bluetooth RF & Coexistence Tuning (`aic8800_fdrv`):**
  - Restores native Bluetooth max TX power (`0x00007F2F`) matching the vendor `fw_patch_table_8800d80_u02.bin` default (`AICBT_MODE_T`).
- **Driver-Side Idle Scan Burst Throttling (`scan_cooldown_sec=30`):**
  - On 1T1R combo chips sharing a single 2.4 GHz radio chain, aggressive background wildcard scans from user-space network managers while `wlan0` is disconnected can cause periodic 0.5–1s Bluetooth audio dropouts.
  - The driver throttles repeated wildcard background scans while `wlan0` is disconnected (`scan_cooldown_sec=30` by default; `0` disables), while immediately allowing directed SSID scans and active connections.
- **Quiet Default Kernel Logging:**
  - Sets `aicwf_dbg_level=1` (`LOGERROR`) by default to avoid `LOGTRACE` spam in `dmesg`/`journalctl` (still adjustable at runtime via module parameter).

## Installation

### Arch Linux / CachyOS (AUR)
```bash
paru -S aic8800-pcie-dkms
# or
yay -S aic8800-pcie-dkms
```

### Manual (DKMS)
```bash
git clone https://github.com/xoykor/aic8800-pcie.git
cd aic8800-pcie
sudo ./install.sh
```

## Uninstallation
```bash
sudo ./uninstall.sh
```

## Module Parameters
- `aic8800D80_fdrv`:
  - `scan_cooldown_sec=30` — Minimum seconds between idle wildcard scans while disconnected (`0` to disable).
  - `aicwf_dbg_level=1` — Kernel log verbosity bitmask (`1` = errors only).

## Verification
```bash
lspci -nnk -d a69c:
lsusb -d a69c:
dkms status
```

## License
- Kernel driver sources (`drivers/`): **GPL-2.0** (see [`LICENSE`](LICENSE)).
- Firmware binaries (`fw/`): unmodified vendor binaries from the official AICSemi/Fenvi distribution.
