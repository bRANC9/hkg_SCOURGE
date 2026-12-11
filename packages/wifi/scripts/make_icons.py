#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
"""Mint-gradient Wi-Fi and phone-projection launcher glyphs."""
from PIL import Image, ImageDraw, ImageFilter
import os

OUT = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))),
                    "artifacts", "assets", "wifi")
MINT_TOP = (196, 255, 242)
MINT_BOTTOM = (28, 166, 146)
MINT_GLOW = (96, 230, 210)
DIM_TOP = (150, 178, 174)
DIM_BOTTOM = (64, 92, 92)
DIM_GLOW = (80, 110, 108)
SIZE = (198, 198)


def glow(img, color, blur=5, alpha=110):
    a = img.split()[3].filter(ImageFilter.GaussianBlur(blur)).point(lambda v: v * alpha // 255)
    layer = Image.new("RGBA", img.size, (color[0], color[1], color[2], 0))
    layer.putalpha(a)
    return Image.alpha_composite(layer, img)


def gradient(top, bottom):
    im = Image.new("RGBA", SIZE, (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    for y in range(SIZE[1]):
        t = y / (SIZE[1] - 1)
        color = tuple(int(top[i] + (bottom[i] - top[i]) * t) for i in range(3))
        d.line((0, y, SIZE[0], y), fill=(*color, 255))
    return im


def wifi_mask():
    mask = Image.new("L", SIZE, 0)
    d = ImageDraw.Draw(mask)
    d.ellipse((87, 139, 111, 163), fill=255)
    d.arc((59, 102, 139, 182), 220, 320, fill=255, width=12)
    d.arc((34, 76, 164, 206), 220, 320, fill=255, width=12)
    d.arc((9, 50, 189, 230), 220, 320, fill=255, width=12)
    return mask


def projection_mask():
    mask = Image.new("L", SIZE, 0)
    d = ImageDraw.Draw(mask)
    d.rounded_rectangle((48, 12, 150, 186), radius=22, outline=255, width=10)
    d.rounded_rectangle((62, 34, 136, 145), radius=6, outline=255, width=6)
    d.polygon((83, 66, 121, 89, 83, 112), fill=255)
    d.rounded_rectangle((88, 158, 110, 164), radius=3, fill=255)
    return mask


def glyph(mask, top, bottom):
    im = Image.new("RGBA", SIZE, (0, 0, 0, 0))
    im.paste(gradient(top, bottom), (0, 0), mask)
    return im


os.makedirs(OUT, exist_ok=True)
glow(glyph(wifi_mask(), MINT_TOP, MINT_BOTTOM), MINT_GLOW).save(
    os.path.join(OUT, "wifi_icon_n.png"))
glow(glyph(wifi_mask(), DIM_TOP, DIM_BOTTOM), DIM_GLOW, alpha=60).save(
    os.path.join(OUT, "wifi_icon_d.png"))
glow(glyph(projection_mask(), MINT_TOP, MINT_BOTTOM), MINT_GLOW).save(
    os.path.join(OUT, "projection_icon_n.png"))
glow(glyph(projection_mask(), DIM_TOP, DIM_BOTTOM), DIM_GLOW, alpha=60).save(
    os.path.join(OUT, "projection_icon_d.png"))
print("wrote", OUT)
