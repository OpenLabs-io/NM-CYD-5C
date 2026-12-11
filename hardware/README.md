# NM-CYD-C5 — hardware reference

Shared pin/hardware reference for the RockBase/NMTech NM-CYD-C5, pulled from the
vendor's published schematic and pinout. Projects in this repo build against this.

## Specs

- **SoC:** ESP32-C5-WROOM-1 (RISC-V, 240 MHz)
- **Wireless:** Wi-Fi 6 dual-band 2.4/5 GHz (802.11ax), BLE 5, 802.15.4 (Zigbee/Thread)
- **Flash / PSRAM:** 16 MB / 8 MB
- **Display:** 2.8" 320×240, ST7789 (ILI9341-switchable per vendor)
- **Touch:** XPT2046 resistive
- **Storage:** microSD slot
- **USB:** CH340 USB-UART bridge (programming) + native ESP32-C5 USB-C
- **Extras:** WS2812 RGB LED, LP-UART / GPIO headers, 12-pin FPC

## Pinout (as used by the projects here)

Display, touch, and SD share one FSPI bus:

| Signal | GPIO |
|---|---|
| SPI SCLK | 6 |
| SPI MISO | 2 |
| SPI MOSI | 7 |
| Display CS | 23 |
| Display DC | 24 |
| Display RST | tied to chip reset (−1) |
| Display backlight | 25 |
| Touch CS (XPT2046) | 1 |
| SD CS | 10 |
| RGB LED (WS2812) | 27 |

Bottom UART header (UART0 lines broken out, e.g. for GPS):

| Signal | GPIO |
|---|---|
| TX | 4 |
| RX | 5 |

I2C (CN1): SDA = 9, SCL = 8.

## Confirming the chip

A board is only an NM-CYD-C5 if the SoC reports **ESP32-C5**. Verify before
flashing anything:

```bash
esptool --port <PORT> flash-id
# expect: Chip type: ESP32-C5 ... Flash: 16MB
```

The USB side enumerates through the CH340 bridge (`/dev/ttyUSB*`, or a `COM` port
on Windows).

## Source

Vendor hardware repo (schematic, datasheet, demos):
<https://github.com/Yverr0y/NM-CYD-C5>
