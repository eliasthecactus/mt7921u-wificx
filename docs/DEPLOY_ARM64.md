# Windows 11 ARM64 Build, Test-Signing & Deployment Guide

## 1. Prerequisites (Build Host)
- **Visual Studio 2022** with:
  - Desktop development with C++
  - MSVC v143 ARM64/ARM64EC build tools
  - C++ Spectre-mitigated libs (ARM64)
- **Windows 11 SDK + WDK (10.0.22621+ or 10.0.26100+)** with the WDK Visual Studio extension.

## 2. Build `mt7921u.sys` for ARM64
From a Developer PowerShell for VS 2022:
```powershell
msbuild vs\mt7921u.vcxproj /p:Configuration=Release /p:Platform=ARM64 /m
```
Output package (`mt7921u.sys`, `mt7921u.inf`, `mt7921u.cat`) is emitted under `vs\ARM64\Release\mt7921u\`.

## 3. Stage MediaTek Firmware Binaries
Copy MediaTek's official Connac2 firmware files (from `linux-firmware` `mediatek/`) onto the target Windows 11 ARM64 machine:
```powershell
mkdir C:\Windows\System32\drivers\mt7921u
copy WIFI_MT7961_patch_mcu_1_2_hdr.bin C:\Windows\System32\drivers\mt7921u\
copy WIFI_RAM_CODE_MT7961_1.bin       C:\Windows\System32\drivers\mt7921u\
```

## 4. Enable Test Signing & Kernel Debugging (Test Machine / ARM64 VM)
1. Disable **Secure Boot** in UEFI/VM firmware settings.
2. Open an elevated Command Prompt on Windows 11 ARM64:
   ```cmd
   bcdedit /set testsigning on
   bcdedit /debug on
   bcdedit /dbgsettings net hostip:<DEV_HOST_IP> port:50000 key:1.2.3.4
   ```
3. Reboot. Verify the "Test Mode" watermark appears on the desktop.

## 5. Install & Verify Driver
```powershell
pnputil /add-driver .\mt7921u.inf /install
```
Plug in the MT7921U USB adapter and check:
- **Device Manager → Network adapters:** `MediaTek MT7921U Wi-Fi 6/6E USB Adapter (WiFiCx)` starts cleanly (Code 0).
- **WinDbg (`KdPrintEx` `DPFLTR_IHVNETWORK_ID`):** confirm `MT_HW_CHIPID=0x7961`, patch + RAM boot, `FW_N9_RDY`, `GET_NIC_CAPAB` MAC address, and `WDI_TASK_SCAN` BSS entries.
- **Windows 11 Wi-Fi Settings:** SSIDs appear, associate to WPA2/WPA3 AP, obtain DHCP lease, and pass bidirectional traffic.

## 6. Production Signing (Public Distribution)
For distribution without Test Mode:
1. Obtain an **EV Code Signing Certificate** and register with **Microsoft Partner Center Hardware Dashboard**.
2. Run **Windows Hardware Lab Kit (HLK)** WiFiCx WLAN tests on an ARM64 test device (or submit for Microsoft Attestation Signing for Windows 11 ARM64).
