#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
"""High-contrast blue Wi-Fi and phone-projection launcher glyphs."""
from PIL import Image, ImageDraw, ImageFilter
import os

OUT = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))),
                    "artifacts", "assets", "wifi")
MINT = (78, 162, 255)
DIM = (106, 122, 145)


def glow(img, color, blur=5, alpha=110):
    a = img.split()[3].filter(ImageFilter.GaussianBlur(blur)).point(lambda v: v * alpha // 255)
    layer = Image.new("RGBA", img.size, (color[0], color[1], color[2], 0))
    layer.putalpha(a)
    return Image.alpha_composite(layer, img)


def make(color):
    """A bold three-wave Wi-Fi mark, sized for the launcher tile artwork."""
    im = Image.new("RGBA", (198, 198), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    d.ellipse((87, 139, 111, 163), fill=color)
    d.arc((59, 102, 139, 182), 220, 320, fill=color, width=12)
    d.arc((34, 76, 164, 206), 220, 320, fill=color, width=12)
    d.arc((9, 50, 189, 230), 220, 320, fill=color, width=12)
    return im


def make_projection(color):
    """Portrait phone and cast/play glyph for Android Auto and CarPlay."""
    im = Image.new("RGBA", (198, 198), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    d.rounded_rectangle((48, 12, 150, 186), radius=22, outline=color, width=10)
    d.rounded_rectangle((62, 34, 136, 145), radius=6, outline=color, width=6)
    d.polygon((83, 66, 121, 89, 83, 112), fill=color)
    d.rounded_rectangle((88, 158, 110, 164), radius=3, fill=color)
    return im


os.makedirs(OUT, exist_ok=True)
glow(make((*MINT, 255)), MINT).save(os.path.join(OUT, "wifi_icon_n.png"))
glow(make((*DIM, 255)), DIM, alpha=60).save(os.path.join(OUT, "wifi_icon_d.png"))
glow(make_projection((*MINT, 255)), MINT).save(os.path.join(OUT, "projection_icon_n.png"))
glow(make_projection((*DIM, 255)), DIM, alpha=60).save(os.path.join(OUT, "projection_icon_d.png"))
print("wrote", OUT)
