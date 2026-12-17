# Firmware

Put these four files here before you build an installable package. They come from the `mediatek` directory of
[linux-firmware](https://gitlab.com/kernel-firmware/linux-firmware) and carry MediaTek's own licence
(`LICENCE.mediatek` there), so they are not part of this repository.

- `WIFI_MT7961_patch_mcu_1_2_hdr.bin`
- `WIFI_RAM_CODE_MT7961_1.bin`
- `WIFI_MT7902_patch_mcu_1_1_hdr.bin`
- `WIFI_RAM_CODE_MT7902_1.bin`

The INF installs them in the driver store, next to `mt7921u.sys`. If you only have the MT7961 pair, remove the MT7902
lines from `inf/mt7921u.inf` (device IDs, `[SourceDisksFiles]`, `[MT7921U_Firmware]`) and from `vs/mt7921u.vcxproj`.
