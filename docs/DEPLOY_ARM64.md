# Windows 11 ARM64 Build, Test-Signing & Deployment Guide

**Without a Windows build machine:** run the workflow **Test package** (GitHub → Actions) and download
`mt7921u-ARM64-Debug` from the finished run. It is the package of section 3, so go on with section 4.

## 1. Prerequisites (Build Host)
- **Visual Studio 2022** with:
  - Desktop development with C++
  - MSVC v143 ARM64/ARM64EC build tools
  - C++ Spectre-mitigated libs (ARM64)
- **Windows 11 SDK + WDK (10.0.22621+ or 10.0.26100+)** with the WDK Visual Studio extension.

## 2. Add the Firmware
Copy the four MediaTek files named in [firmware/README.md](../firmware/README.md) into `firmware\`. Without them the
driver compiles, but there is no catalog and the package cannot be installed.

## 3. Build the ARM64 Package
From a Developer PowerShell for VS 2022:
```powershell
msbuild vs\mt7921u.vcxproj /p:Configuration=Debug /p:Platform=ARM64 /m
```
The package (`mt7921u.sys`, `mt7921u.inf`, `mt7921u.cat` and the firmware) is emitted under
`vs\ARM64\Debug\mt7921u\`, signed with a WDK test certificate (`.cer` beside it).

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
Copy the package directory and the `.cer` file to the test machine. In an elevated prompt:
```powershell
certutil -addstore Root .\mt7921u.cer
certutil -addstore TrustedPublisher .\mt7921u.cer
pnputil /add-driver .\mt7921u.inf /install
```
The firmware stays in the driver store, next to `mt7921u.sys`.

To remove the driver again, look up its `oem<N>.inf` name with `pnputil /enum-drivers /class Net`, then run
`pnputil /delete-driver oem<N>.inf /uninstall`. If Windows no longer starts, do this in Safe Mode. Remove the test
certificate from both stores with `certutil -delstore <store> <serial number>`.

Turn on Driver Verifier for the first runs, because this driver is new (`verifier /reset` turns it off):
```powershell
verifier /standard /driver mt7921u.sys
```

Plug in the MT7921U USB adapter and check:
- **Device Manager → Network adapters:** `MediaTek MT7921U Wi-Fi 6/6E USB Adapter (WiFiCx)` starts cleanly (Code 0).
- **WinDbg (`KdPrintEx` `DPFLTR_IHVNETWORK_ID`):** run `ed nt!Kd_IHVNETWORK_Mask 0xf` to see the driver's messages. Errors start with `mt7921u:`.
- **Windows 11 Wi-Fi Settings:** SSIDs appear, associate to WPA2/WPA3 AP, obtain DHCP lease, and pass bidirectional traffic.

## 6. Production Signing (Public Distribution)
For distribution without Test Mode:
1. Obtain an **EV Code Signing Certificate** and register with **Microsoft Partner Center Hardware Dashboard**.
2. Run **Windows Hardware Lab Kit (HLK)** WiFiCx WLAN tests on an ARM64 test device (or submit for Microsoft Attestation Signing for Windows 11 ARM64).
