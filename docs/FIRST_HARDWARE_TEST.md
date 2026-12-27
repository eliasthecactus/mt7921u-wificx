# First Test with a Real Adapter

The driver has never talked to a real MT7921U. This page is the plan for the first time it does: what to prepare, what
to expect, and what to record when something fails.

## 1. Before the adapter arrives

1. **Choose the test machine.** Use a spare PC or a virtual machine with a snapshot. A mistake in a kernel driver stops
   Windows with a blue screen. If the drive is encrypted, keep the BitLocker recovery key at hand, because turning off
   Secure Boot makes Windows ask for it.
2. **Keep a second network connection** (Ethernet or the built-in Wi-Fi) for downloads.
3. **Get the package:** GitHub → Actions → **Test package** → the latest run → `mt7921u-ARM64-Debug` or
   `mt7921u-x64-Debug`. Packages expire after 30 days; run the workflow again for a new one.
4. **Install it** as described in [DEPLOY_ARM64.md](DEPLOY_ARM64.md), sections 4 and 5. This works without an adapter.

A virtual machine needs USB passthrough: in VMware Fusion, connect the adapter through **Virtual Machine → USB &
Bluetooth**. This has not been tried with this driver yet. If the adapter disappears while the firmware starts, connect
it again there, or use a real PC.

## 2. Check the adapter first

The same product name can hide different chips. The USB ID decides:

| Where | How |
| :--- | :--- |
| Windows | Device Manager → the new device → Details → Hardware IDs |
| macOS | `ioreg -p IOUSB -l -w0 \| grep -E '"USB Product Name"\|"idVendor"\|"idProduct"'` (decimal: 3725 and 31073) |
| Linux | `lsusb` |

`0E8D:7961` is right, and so are the other IDs in the [README](../README.md#supported-hardware-usb-vidpids). Anything
else, for example `0BDA:…` (Realtek), is a different chip: this driver cannot work with it, so return the adapter.

**A second opinion is worth the time:** plug the adapter into any Linux PC or virtual machine with kernel 5.18 or newer
and firmware files. If Wi-Fi works there, the hardware is good, and every later problem is in this driver.

## 3. Record from the first second

Start the recording **before** you plug in the adapter. In an elevated PowerShell, in the package directory:

```powershell
powershell -ExecutionPolicy Bypass -File .\collect-logs.ps1
```

Then plug in the adapter and follow the prompts. The script writes a ZIP file to the desktop. It leaves out network
names, MAC addresses, and user and computer names. `driver.txt` in it shows how far the driver got:

| Line in `driver.txt` | Meaning | If it fails |
| :--- | :--- | :--- |
| `Wi-Fi is USB interface …` | The USB interface was found | See `usb.txt`: another chip or layout |
| `Read the chip ID: ok` | Register access works | The control transfers differ |
| `Wait for power: ok` | The chip is on | Unplug, wait ten seconds, try another port |
| `Set up DMA: ok` | The USB engine is ready | |
| `Download … bytes` | The firmware is being sent | A failed command right after it names the step |
| `Firmware … runs` | The firmware has started | |
| `Query the capabilities: ok` | It answers commands | |
| `Set up the MAC: ok` | The adapter is ready, Code 0 | |

No `driver.txt` lines at all: the driver was not loaded. Look at `usb.txt` (which driver has the device) and
`setupapi.txt`.

## 4. Go up one step at a time

1. The device starts without an error in Device Manager.
2. Networks appear in the Wi-Fi list (2.4 GHz first, then 5 GHz).
3. Connect to an **open** network, for example a guest network or a phone hotspot.
4. Connect with **WPA2**, then WPA3.
5. Get an address (`ipconfig`), then `ping` the router with 32 and with 1400 bytes.
6. Load a web page, then run a speed test for a few minutes.
7. Unplug the adapter while it is connected. Windows must stay up.
8. Sleep and wake.

Record a new report at the first step that fails, and stop there: later steps depend on it.

Where to look first, from what is known to be uncertain:

| Symptom | First suspect |
| :--- | :--- |
| No networks at all, `Set up the MAC` was ok | The scan request or its "done" event (`src/hw/mcu.c`), then the country code |
| Networks appear, but the access point never answers the first frame | Newer Linux versions reserve the channel first (`MCU_UNI_CMD(ROC)`); this driver only switches to it, as Linux 5.18 did |
| Connected, but no address | The frame translation (`mt7921u_80211_to_ethernet`), then the keys |
| The key handshake times out | The fixed rate and the header of EAPOL frames (`mt7921u_finish_usb_data_tx`) |
| Slow, or it stalls after a while | Block ack and reordering (`src/hw/rx_pool.c`) |

## 5. After a blue screen

Windows restarts by itself. Run `collect-logs.ps1` again; `events.txt` has the stop code. The dump files in
`C:\Windows\Minidump` can contain personal data. Do not publish them, but keep them: together with `mt7921u.pdb` from
the package they show the exact line.

If Windows no longer starts, use Safe Mode or the snapshot, and run `uninstall.ps1`.
