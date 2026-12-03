#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
"""CAN bus glyph: the same mint + soft glow as the Ambience/WiFi/Fake-engine set.

The hub tile shows this PNG when the CAN app's manifest names it, so the icon
travels with the package that owns the app - the launcher only renders it.
"""
from PIL import Image, ImageDraw, ImageFilter
import os

OUT = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))),
                   "artifacts", "assets", "cand")
MINT = (104, 236, 222)
DIM = (120, 140, 140)


def glow(img, color, blur=5, alpha=110):
    a = img.split()[3].filter(ImageFilter.GaussianBlur(blur)).point(lambda v: v * alpha // 255)
    layer = Image.new("RGBA", img.size, (color[0], color[1], color[2], 0))
    layer.putalpha(a)
    return Image.alpha_composite(layer, img)


def make(color):
    im = Image.new("RGBA", (99, 99), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    # two bus lines with three nodes: the same motif the CAN tile draws.
    d.line((14, 40, 85, 40), fill=color, width=7)
    d.line((14, 62, 85, 62), fill=color, width=4)
    for x in (22, 46, 70):
        d.ellipse((x, 31, x + 18, 49), fill=color)
    return im


os.makedirs(OUT, exist_ok=True)
glow(make((*MINT, 255)), MINT).save(os.path.join(OUT, "can_icon_n.png"))
glow(make((*DIM, 255)), DIM, alpha=60).save(os.path.join(OUT, "can_icon_d.png"))
print("wrote", OUT)
