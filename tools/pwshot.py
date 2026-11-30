"""Oclusion-proof preview capture harness: PrintWindow (PW_RENDERFULLCONTENT)
straight into memory - unaffected by windows covering the app on screen.

Usage: python tools/pwshot.py <prefix> [count] [interval_s]
Prints per-capture preview mean/uniq + diff-vs-previous, then a summary.
Saves the last preview crop to docs/<prefix>_last.png.
"""
import ctypes
import struct
import sys
import time

from PIL import Image

u = ctypes.windll.user32
g = ctypes.windll.gdi32

PW_RENDERFULLCONTENT = 2


def capture_window(hw, w, h):
    hdc = u.GetDC(0)
    mdc = g.CreateCompatibleDC(hdc)
    bmp = g.CreateCompatibleBitmap(hdc, w, h)
    g.SelectObject(mdc, bmp)
    ok = u.PrintWindow(hw, mdc, PW_RENDERFULLCONTENT)
    buf = ctypes.create_string_buffer(w * h * 4)
    bi = ctypes.create_string_buffer(40)
    struct.pack_into("<l", bi, 0, 40)
    struct.pack_into("<l", bi, 4, w)
    struct.pack_into("<l", bi, 8, -h)
    struct.pack_into("<h", bi, 12, 1)
    struct.pack_into("<h", bi, 14, 32)
    g.GetDIBits(mdc, bmp, 0, h, buf, bi, 0)
    g.SelectObject(mdc, 0)
    g.DeleteObject(bmp)
    g.DeleteDC(mdc)
    u.ReleaseDC(0, hdc)
    if not ok:
        raise RuntimeError("PrintWindow failed")
    return Image.frombuffer("RGB", (w, h), buf.raw, "raw", "BGRX", 0, 1)


def main():
    prefix = sys.argv[1] if len(sys.argv) > 1 else "pw"
    count = int(sys.argv[2]) if len(sys.argv) > 2 else 10
    interval = float(sys.argv[3]) if len(sys.argv) > 3 else 0.2

    hw = u.FindWindowW("GTXBroadcast", None)
    if not hw:
        print("window not found")
        return 1
    wr = ctypes.create_string_buffer(16)
    u.GetWindowRect(hw, wr)
    wl, wt, wrr, wb = struct.unpack("llll", wr.raw)
    ww, wh = wrr - wl, wb - wt
    if ww <= 0 or wh <= 0:
        print("bad window rect")
        return 1

    # window-bmp offset of the client origin (PrintWindow bitmap starts at
    # the window rect, not the client rect)
    pt = ctypes.create_string_buffer(8)
    struct.pack_into("ll", pt, 0, 0, 0)
    u.ClientToScreen(hw, pt)
    cox, coy = struct.unpack("ll", pt.raw)
    ox, oy = cox - wl, coy - wt

    # preview: client (232,90) 560x470
    cx, cy, cw, ch = ox + 232, oy + 90, 560, 470

    prev = None
    means, diffs = [], []
    last_crop = None
    for i in range(count):
        img = capture_window(hw, ww, wh)
        crop = img.crop((cx, cy, cx + cw, cy + ch)).convert("L").resize((140, 118))
        px = list(crop.getdata())
        m = sum(px) / len(px)
        d = None
        if prev is not None:
            d = sum(abs(a - b) for a, b in zip(px, prev)) / len(px)
        means.append(m)
        if d is not None:
            diffs.append(d)
        last_crop = img
        print("%s_%02d mean %6.1f uniq %3d%s" % (
            prefix, i + 1, m, len(set(px)),
            " diff %5.1f" % d if d is not None else ""))
        prev = px
        time.sleep(interval)

    black = sum(1 for m in means if m < 40)
    mx = max(diffs) if diffs else 0.0
    print("SUMMARY %s: n=%d black=%d maxdiff=%.1f mean=%.1f" % (
        prefix, count, black, mx, sum(means) / len(means)))
    if last_crop:
        last_crop.save("docs/%s_last.png" % prefix)
        print("saved docs/%s_last.png" % prefix)
    return 0


if __name__ == "__main__":
    sys.exit(main())
