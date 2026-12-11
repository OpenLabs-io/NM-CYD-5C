# ESP32 Marauder — NM-CYD-C5 port

[ESP32 Marauder](https://github.com/justcallmekoko/ESP32Marauder) (Wi-Fi/BLE
analysis firmware) ported to the RockBase NM-CYD-C5, which mainline Marauder does
not support. Display, XPT2046 resistive touch, SD, GPS, and **dual-band 5 GHz**
scanning all work.

Engineering write-up (hardware ID, toolchain, the two build bugs, verification):
[`PORTING.md`](PORTING.md). Board pinout: [`../hardware/`](../hardware/).

## Flash the prebuilt firmware (no building required)

Have this exact board? Flash the ready-made binary in [`firmware/`](firmware/) —
no toolchain, no compiling.

> **This build is for the RockBase NM-CYD-C5 only.** Flashing it to any other
> ESP32/CYD board won't work. Confirm your chip first:
> `esptool --port <PORT> flash-id` must report **ESP32-C5**.

**1. Install esptool** (needs Python): `pip install esptool`

**2. (Optional) verify the download:**
```bash
cd firmware && sha256sum -c SHA256SUMS.txt
```

**3. Flash** — single merged image at offset `0x0`:
```bash
esptool --chip esp32c5 --baud 921600 --before default_reset --after hard_reset \
  write_flash 0x0 firmware/esp32_marauder_v1.21.1_nm_cyd_c5.merged.bin
```
Add `--port /dev/ttyUSB0` (or `--port COMx`) if it isn't auto-detected. The board
programs over its CH340 USB port; on reset it boots straight into Marauder.

**No command line?** The merged image also works with a browser flasher
([esptool-js](https://espressif.github.io/esptool-js/) or the Adafruit WebSerial
ESPTool): connect, add the `.merged.bin` at offset `0x0`, flash.

## Build from source

Needs the ESP32 Arduino core **3.3.4**, a C5-aware TFT_eSPI fork, and the C5 core
patches described in [`PORTING.md`](PORTING.md).

1. Apply the board profile from the Marauder repo root:
   `git apply /path/to/src/nm_cyd_c5_configs.patch`
2. Put [`src/User_Setup_nm_cyd_c5.h`](src/User_Setup_nm_cyd_c5.h) in the TFT_eSPI
   library and select it in `User_Setup_Select.h`.
3. Compile:
   ```bash
   arduino-cli compile \
     --fqbn esp32:esp32:esp32c5:FlashSize=16M,PartitionScheme=default_8MB,PSRAM=enabled \
     --build-property "compiler.cpp.extra_flags=-DNM_CYD_C5" \
     --output-dir build  esp32_marauder
   ```

## GPS (optional)

Enabled on the bottom UART header — GPIO4 = TX, GPIO5 = RX, 9600-baud NMEA
(ATGM336H / NEO-6M / NEO-M8N). Wire module TX → GPIO5, module RX → GPIO4,
VCC → 3.3 V, GND → GND. Swap TX/RX if it powers up but never gets a fix.

## Credit & license

The firmware binary is ESP32 Marauder by Just Call Me Koko, MIT-licensed,
redistributed with an added board profile — see [`firmware/NOTICE`](firmware/NOTICE).
