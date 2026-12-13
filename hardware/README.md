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

## Gotchas found while porting

Things that cost time on this board, so you don't lose it too:

- **Touch axes are swapped.** With the display in landscape (TFT_eSPI rotation 1),
  the XPT2046's raw X tracks the screen's *vertical* axis. Calibrate with three
  points (top-left, top-right, bottom-left) and detect the swap from which raw
  axis moves between the first two, rather than assuming.
- **Touch shares the display's SPI bus.** Use TFT_eSPI's built-in touch
  (`TOUCH_CS 1`, `getTouchRaw()` / `getTouchRawZ()`) so the library handles the
  chip-select juggling. A pressure (Z) threshold around 400 works.
- **Red and blue can come out swapped** with a stock ST7789 setup. If your reds
  look blue, add `TFT_RGB_ORDER=TFT_BGR`.
- **PSRAM makes a full frame buffer easy.** A 16-bit 320×240 sprite (~150 KB)
  fits, so you can draw the whole screen off-screen and push it once with no
  flicker.
- **The native USB-C port resets the board when a serial monitor opens it.**
  It's the ESP32-C5's USB-Serial-JTAG. Tools that toggle DTR/RTS on open reboot
  the chip, so a logger that reconnects in a loop becomes a reboot loop. Use the
  CH340 side for long serial sessions.
- **Bootloader offset is `0x2000`** on the C5, not `0x1000` as on classic ESP32.
  Merged images flashed at `0x0` already account for this.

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
