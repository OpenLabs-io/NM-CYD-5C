#!/bin/sh
# Build LabDeck for the NM-CYD-C5 with arduino-cli.
#   needs: esp32 Arduino core 3.3.x, and these libraries (see ../README.md):
#     TFT_eSPI  - H4W9 fork, branch ESP32-C5 (stock TFT_eSPI has no C5 support)
#     ArduinoJson 6.x, WiFiManager 2.0.17
#   usage: sh build.sh            -> build/labdeck.ino.bin (app) + .merged.bin (flash at 0x0)
set -e
D=$(cd "$(dirname "$0")" && pwd)
[ -f "$D/labdeck/config.h" ] || { echo "copy labdeck/config.h.example to labdeck/config.h first"; exit 1; }
FONTS="-DLOAD_GLCD=1 -DLOAD_FONT2=1 -DLOAD_FONT4=1 -DLOAD_FONT6=1 -DLOAD_FONT7=1"
FLAGS="-DBOARD_NMC5=1 -DSMOOTH_FONT=1 -DUSER_SETUP_LOADED=1 -DST7789_DRIVER=1 -DTFT_INVERSION_OFF=1 -DTFT_RGB_ORDER=TFT_BGR \
 -DTFT_WIDTH=240 -DTFT_HEIGHT=320 -DTFT_MISO=2 -DTFT_MOSI=7 -DTFT_SCLK=6 \
 -DTFT_CS=23 -DTFT_DC=24 -DTFT_RST=-1 -DTOUCH_CS=1 $FONTS \
 -DSPI_FREQUENCY=40000000 -DSPI_READ_FREQUENCY=20000000 -DSPI_TOUCH_FREQUENCY=2500000"
arduino-cli compile \
  --fqbn "esp32:esp32:esp32c5:FlashSize=16M,PartitionScheme=default_8MB,PSRAM=enabled,CDCOnBoot=cdc" \
  --build-property "compiler.cpp.extra_flags=$FLAGS" \
  --build-property "compiler.c.extra_flags=$FLAGS" \
  --output-dir "$D/build" "$D/labdeck"
ls -la "$D/build"/*.bin
