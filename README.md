# mt7921u-wificx — Native Windows 11 ARM64 WiFiCx Driver for MediaTek MT7921U

Clean-room native **Windows 11 ARM64** kernel-mode Wi-Fi driver (**KMDF 1.33 + NetAdapterCx 2.0+ + WiFiCx 1.0+**) for **MediaTek MT7921U** (Connac2) USB Wi-Fi 6 / 6E adapters.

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
tests/             Host unit tests verifying wire formats & state machines
```

## Phase Status

- **Phase 1 (Done):** Project scaffold, portable MT7921U hardware protocol core (`src/hw/`), Windows ARM64 WiFiCx/KMDF/NetAdapterCx driver skeleton (`src/wificx/`), INF, WDK `.vcxproj`, GitHub Actions workflow, and host unit test suite.
- **Phase 2 (Done):** Portable WDI TLV codec, 2.4/5/6 GHz radio & PHY capability profile builder, MT7921U post-boot MAC init (`Mt7921uMacInit`), full WiFiCx Band/PHY/Station capability reporting, and WDI command handlers (`OPEN`, `CLOSE`, `SET_RADIO_STATE`, `SET_POWER_STATE`, `SET_PRIVACY_EXEMPTION_LIST`, `SET_MULTICAST_LIST`, `SET_RECEIVE_PACKET_FILTER`).
- **Phase 3 (Done):** Hardware scanning (`MCU_CE_CMD_START_HW_SCAN`, `CANCEL_HW_SCAN`, `CHANNEL_SWITCH`), 802.11 Beacon/Probe-Response parser, BSS cache, `WDI_TASK_SCAN` handler, and deferred `NDIS_STATUS_WDI_INDICATION_BSS_ENTRY_LIST` / `SCAN_COMPLETE` indications.
- **Phase 4 (Done):** Station MLME state machine (`IDLE → AUTH_SENT → ASSOC_SENT → ASSOCIATED`), 802.11 Auth/Assoc/Deauth codecs, unified `BSS_INFO_UPDATE` / `STA_REC_UPDATE` / WTBL `STA_REC_KEY_V2` MCU builders, and `WDI_TASK_CONNECT` / `DISCONNECT` / `ADD/DELETE_CIPHER_KEYS` + association/disassociation indications.
- **Phase 5 (Done):** NetAdapterCx 2.0+ TX/RX 802.3 datapath (`datapath_cx.c`), WMM TID → USB Bulk-OUT QoS mapping, privacy-exemption filter, A-MPDU `STA_REC_BA`, Modern Standby `D0Entry`/`D0Exit` (`HIF_CTRL`), USB bus-hung recovery, and [ARM64 Deployment Guide](docs/DEPLOY_ARM64.md).

## Building & Testing Host Protocol Core (macOS / Linux / Windows)

```bash
cmake -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build
ctest --test-dir build --output-on-failure
```

## Building Windows ARM64 Driver (Windows + VS 2022 + WDK 11)

1. Install Visual Studio 2022 with **Desktop development with C++** + **MSVC ARM64 build tools** + **Spectre-mitigated libs (ARM64)**.
2. Install **Windows 11 WDK (10.0.22621+ / 10.0.26100+)** with the WDK Visual Studio extension.
3. Open `vs/mt7921u.vcxproj`, select **Debug | ARM64** (or **Release | ARM64**), and build.
4. Place MediaTek firmware files (`WIFI_MT7961_patch_mcu_1_2_hdr.bin` and `WIFI_RAM_CODE_MT7961_1.bin` from `linux-firmware`) into `C:\Windows\System32\drivers\mt7921u\`.
5. On the test ARM64 machine, enable test signing (`bcdedit /set testsigning on`, Secure Boot disabled) and install via `pnputil /add-driver inf\mt7921u.inf /install`.
