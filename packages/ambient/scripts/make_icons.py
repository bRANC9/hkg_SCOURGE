#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
# SPDX-License-Identifier: AGPL-3.0-only
"""Install the Ambience tile icon: luce's own icon (ui/icon_luce.png from
LocalPaperAI/luce, GPL-3.0-or-later, vendored as icon_luce.png next to the
generated names).  Upstream ships a single icon, so it serves both the
night (_n) and day (_d) tile plates."""
import os
from PIL import Image

OUT = os.path.join(os.path.dirname(__file__), "..", "artifacts", "assets", "ambient")


def main():
    os.makedirs(OUT, exist_ok=True)
    src = os.path.join(OUT, "icon_luce.png")
    icon = Image.open(src).convert("RGBA")
    icon.save(os.path.join(OUT, "ambient_icon_n.png"))
    icon.save(os.path.join(OUT, "ambient_icon_d.png"))
    print("wrote", OUT)


if __name__ == "__main__":
    main()
