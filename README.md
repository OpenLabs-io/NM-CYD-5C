# NM-CYD-5C

Ports, firmware, and reference material for the **RockBase / NMTech NM-CYD-C5** —
a "Cheap Yellow Display" built on the **ESP32-C5**, Espressif's first dual-band
part (2.4 **and** 5 GHz Wi-Fi, BLE 5, 802.15.4).

Most "CYD" boards are plain 2.4 GHz ESP32s. This one is the 5 GHz-capable C5, so
firmware that assumes a classic ESP32 — or even a classic CYD — does not just
work on it. This repo collects what I get running on the board.

## The board

| | |
|---|---|
| SoC | ESP32-C5 (RISC-V, Wi-Fi 6 dual-band 2.4/5 GHz, BLE 5, 802.15.4) |
| Flash / PSRAM | 16 MB / 8 MB |
| Display | 2.8" 320×240 ST7789 |
| Touch | XPT2046 resistive (shared SPI bus) |
| USB | CH340 UART bridge + native USB-C |
| Vendor | RockBase IoT / NMTech · [board repo](https://github.com/Yverr0y/NM-CYD-C5) |

Full pinout and specs: [`hardware/`](hardware/).

## Projects

| Project | What it is | Status |
|---|---|---|
| [**marauder/**](marauder/) | ESP32 Marauder (Wi-Fi/BLE analysis) ported to this board — display, resistive touch, and dual-band 5 GHz scanning all working | ✅ working, prebuilt binary available |
| [**labdeck/**](labdeck/) | Homelab status panel: 12 touch pages (services, server, storage, GPU box, network, Pi-hole, torrents, Jellyfin, Home Assistant, domains, alerts, weather) fed by a small Docker service | ✅ working, daily use |
| [**launcher/**](launcher/) | Run several firmwares on one board with bmorcelli's Launcher: setup, which C5 firmwares work, flash budget, and the self-update gotcha | ✅ tested with Marauder, Bruce, SquachWatch |
| [**tools/**](tools/) | `mkfont.py`: make anti-aliased TFT_eSPI fonts from any TTF | ✅ |

More ports/projects for this board will land here over time.

## Quick start — flash Marauder

Owners of this exact board can flash the prebuilt firmware with no toolchain:

```bash
pip install esptool
esptool --chip esp32c5 --baud 921600 --before default_reset --after hard_reset \
  write_flash 0x0 marauder/firmware/esp32_marauder_v1.21.1_nm_cyd_c5.merged.bin
```

Details, build-from-source, and the porting write-up are in
[`marauder/`](marauder/).

## Responsible use

The firmware here includes Wi-Fi/BLE **security-research and education** tooling.
Only use it on networks and devices you own or have explicit permission to test.
You are responsible for complying with local law.

## License

MIT — see [`LICENSE`](LICENSE). Bundled upstream firmware (ESP32 Marauder by
Just Call Me Koko) is MIT; its notice travels with the binary in
[`marauder/firmware/NOTICE`](marauder/firmware/NOTICE).

---

*Built and documented with heavy AI assistance; the hardware work, testing, and
the decision to port are mine.*
