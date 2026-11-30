#!/usr/bin/env python3
"""Generates assets/gtxbroadcaster.ico for Zanphar's GTX Broadcaster.

Original design (no third-party artwork): NVIDIA-green broadcast microphone
with radiating signal waves on the app's near-black (#191919) rounded tile.
Bold shapes keep it legible down to 16x16 (tray/title bar).
"""
from PIL import Image, ImageDraw

GREEN = (118, 185, 0)        # #76b900 accent
LIGHT = (132, 209, 0)        # #84d100 highlight
DARK_GREEN = (93, 147, 0)    # #5d9300 active/shadow
BG_TOP = (37, 37, 37)
BG_BOT = (17, 17, 17)
S = 1024


def rounded_bg(draw, size):
    r = int(size * 0.225)
    # vertical gradient tile
    grad = Image.new("RGB", (size, size))
    gd = ImageDraw.Draw(grad)
    for y in range(size):
        t = y / (size - 1)
        c = tuple(int(BG_TOP[i] + (BG_BOT[i] - BG_TOP[i]) * t) for i in range(3))
        gd.line([(0, y), (size, y)], fill=c)
    mask = Image.new("L", (size, size), 0)
    md = ImageDraw.Draw(mask)
    md.rounded_rectangle([0, 0, size - 1, size - 1], radius=r, fill=255)
    tile = Image.new("RGBA", (size, size), (0, 0, 0, 0))
    tile.paste(grad, (0, 0), mask)
    draw_tile = ImageDraw.Draw(tile)
    # thin green inner ring so the tile reads on dark taskbars
    w = max(6, size // 90)
    draw_tile.rounded_rectangle([w, w, size - 1 - w, size - 1 - w],
                                radius=r - w, outline=GREEN + (255,), width=w)
    return tile


def _arc(draw, bbox, s0, s1, fill, width):
    # PIL arc() will not sweep past 360: split wrap-around ranges in two.
    if s1 < s0:
        draw.arc(bbox, start=s0, end=359, fill=fill, width=width)
        draw.arc(bbox, start=0, end=s1, fill=fill, width=width)
    else:
        draw.arc(bbox, start=s0, end=s1, fill=fill, width=width)


def draw_mic(tile, size):
    draw = ImageDraw.Draw(tile)
    cx = size / 2
    # --- signal waves: 3 arcs left + right, radiating from the mic head ---
    # (classic broadcast mark; vertical room is reserved for mic + stand).
    head_cy = size * 0.40
    for k in range(3):
        rad = size * (0.125 + 0.070 * k)
        lw = int(size * (0.030 - 0.005 * k))
        col = GREEN if k < 2 else LIGHT
        bbox = [cx - rad, head_cy - rad, cx + rad, head_cy + rad]
        _arc(draw, bbox, 295, 65, col + (255,), lw)    # right
        _arc(draw, bbox, 115, 245, col + (255,), lw)   # left
    # --- mic capsule head with vertical green gradient ---
    hw, hy0, hy1 = size * 0.075, size * 0.235, size * 0.475
    cap = Image.new("RGBA", (size, size), (0, 0, 0, 0))
    cd = ImageDraw.Draw(cap)
    cd.rounded_rectangle([cx - hw, hy0, cx + hw, hy1],
                         radius=int(hw), fill=GREEN + (255,))
    # highlight: lighter left half fading out
    for i in range(int(hw)):
        t = 1 - i / hw
        a = int(90 * t)
        cd.line([cx - hw + i, hy0 + hw * 0.3, cx - hw + i, hy1 - hw * 0.3],
                fill=LIGHT + (a,))
    # grille slots (dark) so it reads as a mic, not a pill
    for gy in (0.30, 0.345, 0.39):
        y = size * gy
        cd.line([cx - hw * 0.55, y, cx + hw * 0.55, y],
                fill=(17, 17, 17, 220), width=int(size * 0.016))
    tile.alpha_composite(cap)
    draw = ImageDraw.Draw(tile)
    # --- cradle U + stand + base (dark green, bold) ---
    sw = int(size * 0.034)
    y_cup = hy1 + size * 0.005
    draw.arc([cx - hw * 1.45, y_cup - hw * 1.45, cx + hw * 1.45, y_cup + hw * 1.45],
             start=15, end=165, fill=DARK_GREEN + (255,), width=sw)
    # cradle arms up to the capsule sides
    draw.line([cx - hw * 1.40, y_cup - size * 0.02, cx - hw * 1.40, hy1 - size * 0.06],
              fill=DARK_GREEN + (255,), width=sw)
    draw.line([cx + hw * 1.40, y_cup - size * 0.02, cx + hw * 1.40, hy1 - size * 0.06],
              fill=DARK_GREEN + (255,), width=sw)
    stem_y = y_cup + hw * 1.35
    draw.line([cx, y_cup + hw * 0.9, cx, stem_y], fill=DARK_GREEN + (255,), width=sw)
    bw = size * 0.11
    draw.line([cx - bw, stem_y, cx + bw, stem_y], fill=DARK_GREEN + (255,), width=sw)


def main():
    tile = rounded_bg(None, S)
    draw_mic(tile, S)
    import os
    os.makedirs("assets", exist_ok=True)
    tile.save("assets/gtxbroadcaster.ico",
               sizes=[(16, 16), (24, 24), (32, 32), (48, 48),
                      (64, 64), (128, 128), (256, 256)])
    print("wrote assets/gtxbroadcaster.ico")
    # legibility previews
    prev = Image.new("RGB", (16 + 32 + 48 + 8 * 4, 48 + 16), (40, 40, 40))
    x = 8
    for s in (16, 32, 48):
        prev.paste(tile.resize((s, s), Image.LANCZOS).convert("RGB"),
                   (x, 8 + (48 - s) // 2))
        x += s + 8
    prev = prev.resize((prev.width * 4, prev.height * 4), Image.NEAREST)
    prev.save("docs/icon-preview.png")
    print("wrote docs/icon-preview.png (16/32/48 upscaled 4x)")


if __name__ == "__main__":
    main()
