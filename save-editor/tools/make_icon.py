#!/usr/bin/env python3
"""Draw the 512x512 Save Editor icon (RGBA PNG) with Pillow.

Usage: python3 make_icon.py [output.png]
"""
import sys
from PIL import Image, ImageDraw

W = H = 512
BG = (10, 14, 24, 255)
PANEL = (21, 28, 43, 255)
RAISED = (32, 41, 60, 255)
LINE = (52, 64, 88, 255)
ACCENT = (232, 180, 90, 255)
TEAL = (92, 200, 190, 255)
TEXT = (233, 237, 245, 255)

FONT = {
    "S": [15, 16, 16, 14, 1, 1, 30],
    "A": [14, 17, 17, 31, 17, 17, 17],
    "V": [17, 17, 17, 17, 17, 10, 4],
    "E": [31, 16, 16, 30, 16, 16, 31],
}


def draw_letter(draw, x, y, letter, scale, color):
    rows = FONT[letter]
    for ry, bits in enumerate(rows):
        for rx in range(5):
            if bits & (1 << (4 - rx)):
                draw.rectangle(
                    [x + rx * scale, y + ry * scale,
                     x + (rx + 1) * scale - 1, y + (ry + 1) * scale - 1],
                    fill=color,
                )


def main():
    out = sys.argv[1] if len(sys.argv) > 1 else "icon0.png"
    img = Image.new("RGBA", (W, H), BG)
    d = ImageDraw.Draw(img)

    # Frame and a memory-card body.
    d.rounded_rectangle([24, 24, W - 25, H - 25], radius=56, fill=PANEL, outline=LINE, width=6)
    d.rectangle([0, 0, W, 12], fill=ACCENT)
    d.rounded_rectangle([96, 104, W - 96, H - 112], radius=28, fill=RAISED, outline=ACCENT, width=10)

    # Contact pads at the top of the card.
    for i in range(4):
        x = 142 + i * 60
        d.rounded_rectangle([x, 132, x + 43, 184], radius=6, fill=ACCENT)
    # Teal band under the pads.
    d.rounded_rectangle([130, 204, W - 130, 216], radius=6, fill=TEAL)

    # SAVE in the block font, scale 13.
    label = "SAVE"
    scale = 13
    total = (len(label) * 6 - 1) * scale
    x = (W - total) // 2
    for letter in label:
        draw_letter(d, x, 266, letter, scale, TEXT)
        x += 6 * scale

    # Teal base line.
    d.rounded_rectangle([120, 384, W - 120, 396], radius=6, fill=TEAL)

    img.save(out, "PNG")
    print(f"wrote {out} ({W}x{H})")


if __name__ == "__main__":
    main()
