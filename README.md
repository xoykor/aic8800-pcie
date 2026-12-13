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
- **PCIe + Native Mainline Bluetooth Coexistence:**
  - Uploads `fmacfwbt_8800D80_pcie.bin` and initializes the internal USB HCI (`0x40100020 = 0x3`) cleanly.
  - The internal USB Bluetooth controller (`a69c:8d85`) binds directly to the mainline Linux **`btusb`** driver (verified A2DP SBC-XQ, HFP mSBC/CVSD, Bluetooth 5.4), eliminating out-of-tree `aic_btusb` and custom `udev` bind scripts.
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
