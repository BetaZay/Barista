#!/usr/bin/env python3
"""Regenerate the Windows Installer (WiX) banner and dialog bitmaps.

They follow the Barista app's companion theme: paper ground, white surface,
the cup logo and the three-step connection path in the accent blue.
Usage: python3 scripts/make-installer-art.py   (needs Pillow)
"""
from pathlib import Path
from PIL import Image, ImageDraw

ROOT = Path(__file__).resolve().parent.parent
GROUND, ACCENT, LINE, WHITE = (0xED, 0xEF, 0xEA), (0x0A, 0x6F, 0xB3), (0xCB, 0xD2, 0xCA), (255, 255, 255)
SCALE = 4  # draw large, then downsample for smooth edges


def logo(size):
    image = Image.open(ROOT / "barista-logo.png").convert("RGBA")
    image.thumbnail((size, size), Image.LANCZOS)
    return image


def path_motif(draw, x, y, gap, lit):
    """Three connected dots: This PC → Wi-Fi adapter → GamePad."""
    r = 7 * SCALE
    for i in range(3):
        cx = x + i * gap
        if i < 2:
            draw.line([(cx + r, y), (cx + gap - r, y)], fill=ACCENT if i + 1 < lit else LINE, width=3 * SCALE)
        filled = i < lit
        draw.ellipse([cx - r, y - r, cx + r, y + r], fill=ACCENT if filled else WHITE,
                     outline=ACCENT if filled else LINE, width=3 * SCALE)


def dialog():
    # WixUI draws its text on the right; the left 164 px are ours.
    width, height = 493 * SCALE, 312 * SCALE
    image = Image.new("RGB", (width, height), WHITE)
    draw = ImageDraw.Draw(image)
    draw.rectangle([0, 0, 164 * SCALE, height], fill=GROUND)
    path_motif(draw, 42 * SCALE, 236 * SCALE, 40 * SCALE, 3)
    image = image.resize((493, 312), Image.LANCZOS)
    mark = logo(104)
    image.paste(mark, ((164 - mark.width) // 2, 70), mark)
    return image


def banner():
    width, height = 493, 58
    image = Image.new("RGB", (width, height), WHITE)
    mark = logo(40)
    image.paste(mark, (width - mark.width - 14, (height - mark.height) // 2), mark)
    return image


if __name__ == "__main__":
    out = ROOT / "packaging" / "windows"
    dialog().save(out / "wix-dialog.bmp")
    banner().save(out / "wix-banner.bmp")
    print("Wrote", out / "wix-dialog.bmp", "and", out / "wix-banner.bmp")
