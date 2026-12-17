# mt7921u-wificx — Native Windows 11 ARM64 WiFiCx Driver for MediaTek MT7921U

Native **Windows 11 ARM64** kernel-mode Wi-Fi driver (**KMDF 1.33 + NetAdapterCx 2.2 + WiFiCx 1.0**) for **MediaTek MT7921U** (Connac2) USB Wi-Fi 6 / 6E adapters.

> **Experimental.** The protocol code and a simulation of the whole driver pass their tests on macOS, and the Windows
> sources type-check against the real WDK headers. The driver has **not yet been linked by the WDK or run on real
> hardware**. Expect to debug. Use a test machine.

## Supported Hardware (USB VID/PIDs)

| VID | PID | Device | Firmware Profile |
| :--- | :--- | :--- | :--- |
| `0x0E8D` | `0x7961` | MediaTek MT7921U Reference / Generic | `WIFI_RAM_CODE_MT7961_1.bin` |
| `0x0E8D` | `0x7902` | MediaTek MT7902U | `WIFI_RAM_CODE_MT7902_1.bin` |
| `0x3574` | `0x6211` | Comfast CF-952AX | `WIFI_RAM_CODE_MT7961_1.bin` |
| `0x0846` | `0x9060` | Netgear Nighthawk A8000 (AXE3000) | `WIFI_RAM_CODE_MT7961_1.bin` |
| `0x0846` | `0x9065` | Netgear A7500 | `WIFI_RAM_CODE_MT7961_1.bin` |
| `0x35BC` | `0x0107` | TP-Link Archer TXE50UH | `WIFI_RAM_CODE_MT7961_1.bin` |

## Repository Structure

```text
include/mt7921u/   Portable C11 hardware protocol headers (zero OS dependencies)
src/hw/            Portable C11 MT7921U Connac2 protocol core (USB, FW, MCU, TXD/RXD)
src/wificx/        Windows 11 ARM64 KMDF + NetAdapterCx + WiFiCx kernel driver
inf/               Windows ARM64/x64 WiFiCx INF installation package
vs/                Visual Studio 2022 + WDK ARM64/x64 kernel driver project
tests/             Host tests: wire formats, state machines, and a simulation of the whole driver
firmware/          Where MediaTek's firmware files go (not included)
```

## What It Does

| Area | Status |
| :--- | :--- |
| Scan | 2.4, 5 and 6 GHz by the firmware, active or passive, with abort and time-out |
| Security | Open, WPA2-PSK and WPA2/WPA3 Enterprise, WPA3-SAE (hash-to-element and hunting-and-pecking), protected management frames, CCMP-128 |
| Link | 802.11a/b/g/n/ac/ax, 2x2, 20 to 80 MHz (160 MHz where the firmware reports it), WMM |
| Data | TX and RX A-MPDU, RX reordering with replay check, RX A-MSDU, back-pressure towards Windows |
| Connection | Connect with several candidates, roam, disconnect, beacon loss, SA Query |
| Robustness | Restarts the adapter after a firmware crash or hang; resume after power loss |

Not supported: Wi-Fi Direct, hotspot, TKIP, WEP, GCMP and 256-bit ciphers, 40 MHz on 2.4 GHz, 802.11 fragments, 4-address mode, wake on wireless
LAN, key renewal while asleep, power save.

Known limits: the regulatory table is coarse, Windows is told the highest possible link speed rather than the current
one, and the fine-tuning registers of Linux `mt792x_mac_init_band` are not written.

### Country code

The driver starts with the cautious world-wide setting. To use your country's channels, set the string value
`CountryCode` (for example `CH`) in the adapter's driver key and restart the adapter:

```powershell
# elevated; adjust the pattern if you have more than one
$key = Get-ChildItem 'HKLM:\SYSTEM\CurrentControlSet\Control\Class\{4d36e972-e325-11ce-bfc1-08002be10318}' -ErrorAction SilentlyContinue |
       Where-Object { (Get-ItemProperty $_.PSPath).DriverDesc -like '*(WiFiCx)*' }
Set-ItemProperty $key.PSPath CountryCode CH
```

## Testing on macOS or Linux

```bash
cmake -B build -DCMAKE_BUILD_TYPE=Debug -DMT7921U_SANITIZE=ON
cmake --build build
ctest --test-dir build --output-on-failure
```

`test_driver_sim` compiles everything in `src/wificx` against a small model of Windows (`tests/wdk_shim`), together with
a model of the firmware and of an access point. It covers scan, WPA2, SAE, keys, block ack, traffic, roaming,
disconnects, firmware crashes, suspend and the radio switch. It is single-threaded: races between processors and the real
Windows ABI are outside its reach.

## Building the Windows Driver

See [docs/DEPLOY_ARM64.md](docs/DEPLOY_ARM64.md).

## Origin and Licence

[BSD-3-Clause](LICENSE). The register addresses, descriptor layouts and firmware commands follow the Linux
[mt76](https://github.com/openwrt/mt76) driver (Copyright MediaTek Inc. and others, BSD-3-Clause-Clear). This is therefore
**not** a clean-room implementation. Before you distribute it, check which parts need mt76's copyright notice. The
firmware has its own licence, see [firmware/README.md](firmware/README.md).
