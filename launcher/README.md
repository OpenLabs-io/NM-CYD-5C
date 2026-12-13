# Multi-firmware with Launcher

Run several firmwares on one NM-CYD-C5 and pick one at boot. This uses
[bmorcelli's Launcher](https://github.com/bmorcelli/Launcher), which has had an
official NM-CYD-C5 port since 2.6.9. Tested here with **Launcher 3.1.0**.

Launcher lives in its own app slot. Firmwares are stored on the SD card and
installed into the remaining flash. Several can be installed at once; tap one on
Launcher's menu and it boots. Do nothing at boot and the last app runs.

## What you need

- An NM-CYD-C5 (confirm the chip first, see [`hardware/`](../hardware/)).
- A microSD card: **SDHC, 32 GB or smaller, FAT32, MBR** (not GPT, not exFAT).
  This is Launcher's requirement.
- `esptool` for the one-time Launcher flash.

## 1. Back up, then flash Launcher

Flashing Launcher replaces the whole flash layout. Take a full backup first so
you can put the board back exactly as it was. The backup includes saved settings
such as Wi-Fi passwords, so keep it private.

```bash
pip install esptool
# full 16 MB backup
esptool --chip esp32c5 read-flash 0 0x1000000 nm-cyd-c5-backup.bin
# clean slate, then Launcher (merged image, flash at 0x0)
esptool --chip esp32c5 erase-flash
esptool --chip esp32c5 --baud 460800 write-flash 0x0 Launcher-NM-CYD-C5.bin
```

`Launcher-NM-CYD-C5.bin` is on the
[Launcher releases page](https://github.com/bmorcelli/Launcher/releases).
Get the latest release. Launcher installs itself into a 1.5 MB "test" app slot
at `0x10000`.

To restore the backup later: `esptool --chip esp32c5 write-flash 0x0 nm-cyd-c5-backup.bin`.

## 2. Get firmware onto the SD card

Two ways:

- **Card reader:** copy the `.bin` files onto the card and put it in the board.
- **Over Wi-Fi:** open **WUI** on Launcher, join your network, and browse to the
  IP it shows. Upload files there and install from the browser. The default login
  is `admin` / `launcher`. **Change it** in Launcher's config, especially if you
  carry the board onto other networks.

Launcher accepts both app-only images (they start with byte `0xE9`) and merged
images (bootloader + partition table + app). It pulls the app out of a merged
image itself.

## 3. Install

From Launcher's **SD** menu, pick a `.bin` and install it. Launcher creates a slot
for it and boots into it when done. To get back, reset the board and stay on the
Launcher boot screen. See the
[Launcher wiki](https://github.com/bmorcelli/Launcher/wiki) for the controls.

## Firmware that runs on this board

**Classic CYD firmware does not run here.** The ESP32-2432S028 family is a
classic ESP32; this board is an ESP32-C5 (RISC-V). Use builds made for the C5,
ideally for this exact board.

| Firmware | Build to use | App size | Status here |
|---|---|---|---|
| **Marauder** (this repo) | [`marauder/`](../marauder/) merged bin | 2.0 MB | Installed and booted |
| **Bruce** | `Bruce-nm-cyd-c5.bin` from [Bruce releases](https://github.com/BruceDevices/firmware/releases) (tested 1.17) | 4.3 MB | Installed and booted |
| **SquachWatch** | `nm-cyd-c5-firmware.bin` from [SquachWatch releases](https://github.com/skizzophrenic/SquachWatch-CYD/releases) (tested v1.53.0; BETA upstream on this board) | 2.4 MB | Installed and booted |
| **CYM** ("Cheap Yellow Monster") | `CYM-NM28C5.bin` from [CYM releases](https://github.com/JimGat/CYM/releases) (v3.0.37 release) | 3.2 MB + ~1 MB storage | Not yet tested here |
| **GhostESP (Revival)** | `NM-CYD-C5.zip` from [GhostESP releases](https://github.com/GhostESP-Revival/GhostESP/releases) (v2.2.2) | — | Not yet tested here |

Get these from their own release pages. This repo only ships the Marauder port.

## Flash budget

16 MB goes fast. Measured slot layout after installing Marauder and Bruce:

| Slot | Size |
|---|---|
| Launcher (test app) | 1.50 MB |
| coredump | 0.06 MB |
| Marauder | 2.06 MB |
| Bruce | 4.31 MB |
| Bruce storage (SPIFFS) | 0.44 MB |
| **Free after these** | **~7.5 MB** |

That leaves room for about two more mid-size apps (SquachWatch fits). You won't
fit everything installed at once. That's fine: the SD card holds the rest, and
swapping one in takes about a minute. Delete an app in Launcher to free its slot.

## Gotcha: apps that update themselves

Some firmware has a built-in "update over Wi-Fi" option (SquachWatch does, for
example). Those updaters write to "the next app slot". Under Launcher, that slot
can belong to **another installed firmware**, which then gets overwritten.

Under Launcher, update firmware through Launcher: put the new `.bin` on the SD
card and install it again. Launcher replaces the existing entry.

---

*Built and documented with heavy AI assistance; the hardware work and testing are mine.*
