# Tools

## mkfont.py — smooth fonts for TFT_eSPI

The built-in TFT_eSPI fonts are blocky bitmaps. TFT_eSPI can also draw
anti-aliased "smooth" fonts (VLW format), which look far better on this board's
2.8" screen. The usual way to make them is a Processing sketch. This script does
it from any TTF with Python and Pillow instead.

```bash
pip install pillow
python3 mkfont.py /usr/share/fonts/truetype/noto/NotoSans-Bold.ttf 26 F_B26 > font_b26.h
```

Then in the sketch (build with `-DSMOOTH_FONT`):

```cpp
#include "font_b26.h"
spr.loadFont(F_B26);           // works on sprites and the TFT
spr.drawString("43/43", x, y);
spr.unloadFont();
```

Notes:

- Glyphs: printable ASCII plus `°`, `·`, `•`, and a few arrows and triangles.
  A glyph only appears if the TTF has it. Noto Sans has no arrows, for example,
  so draw those as shapes.
- Strings are UTF-8, so `"50°"` works directly.
- Sizes: 13 px ≈ 10 KB, 26 px ≈ 30 KB, 44 px ≈ 80 KB of flash.
- Check the font's license before you ship the output. Noto Sans is SIL Open
  Font License.
