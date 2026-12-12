#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
"""Generate the App Store tile icon (download arrow into a tray).

Same treatment and palette as the tweaks icons: mint-cyan glyph with a soft
glow for the night plate, dim grey for the day plate.
"""
import os
from PIL import Image, ImageDraw

SIZE = 99
OUT = os.path.join(os.path.dirname(__file__), "..", "artifacts", "assets", "launcher")
MINT = (104, 236, 222)
DIM = (120, 140, 140)


def glyph(d, color, width):
    cx = SIZE / 2
    # shaft
    d.rectangle([cx - 8, 16, cx + 8, 56], fill=color)
    # arrow head
    d.polygon([(cx - 22, 50), (cx + 22, 50), (cx, 78)], fill=color)
    # tray: bottom bar with short raised ends
    y = 80
    d.line([cx - 26, y, cx + 26, y], fill=color, width=width + 2)
    d.line([cx - 26, y, cx - 26, y - 12], fill=color, width=width + 2)
    d.line([cx + 26, y, cx + 26, y - 12], fill=color, width=width + 2)


def make(color):
    img = Image.new("RGBA", (SIZE, SIZE), (0, 0, 0, 0))
    for extra, alpha in ((9, 18), (6, 30), (3, 55)):
        layer = Image.new("RGBA", (SIZE, SIZE), (0, 0, 0, 0))
        glyph(ImageDraw.Draw(layer), (color[0], color[1], color[2], alpha), 5 + extra)
        img = Image.alpha_composite(img, layer)
    solid = Image.new("RGBA", (SIZE, SIZE), (0, 0, 0, 0))
    glyph(ImageDraw.Draw(solid), (color[0], color[1], color[2], 255), 5)
    return Image.alpha_composite(img, solid)


def main():
    os.makedirs(OUT, exist_ok=True)
    make(MINT).save(os.path.join(OUT, "store_icon_n.png"))
    make(DIM).save(os.path.join(OUT, "store_icon_d.png"))
    print("wrote", OUT)


if __name__ == "__main__":
    main()
