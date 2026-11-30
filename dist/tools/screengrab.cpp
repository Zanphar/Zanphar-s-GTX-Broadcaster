// Pure screen BitBlt capture (no PrintWindow): ground truth for what the
// user actually sees, including WS_POPUP/owner-drawn quirks PrintWindow misses.
// Usage: screen_grab.exe <x> <y> <w> <h> <out.bmp>
#include <windows.h>
#include <cstdio>
#include <cstdint>
#include <vector>

int main(int argc, char** argv) {
    if (argc < 6) { printf("usage: screen_grab x y w h out.bmp\n"); return 2; }
    int x = atoi(argv[1]), y = atoi(argv[2]), w = atoi(argv[3]), h = atoi(argv[4]);
    HDC scr = GetDC(nullptr), mem = CreateCompatibleDC(scr);
    HBITMAP bmp = CreateCompatibleBitmap(scr, w, h);
    HGDIOBJ old = SelectObject(mem, bmp);
    BitBlt(mem, 0, 0, w, h, scr, x, y, SRCCOPY);
    BITMAPINFO bi{}; bi.bmiHeader.biSize = sizeof bi.bmiHeader;
    bi.bmiHeader.biWidth = w; bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 24;
    int stride = ((w * 24 + 31) / 32) * 4;
    std::vector<uint8_t> tmp((size_t)stride * h);
    GetDIBits(mem, bmp, 0, h, tmp.data(), &bi, DIB_RGB_COLORS);
    FILE* f = fopen(argv[5], "wb");
    if (f) {
        uint32_t rowSz = stride, imgSz = rowSz * h, off = 54, fs = off + imgSz;
        uint8_t fh[14] = {'B','M',0,0,0,0,0,0,0,0,54,0,0,0};
        memcpy(fh + 2, &fs, 4);
        uint8_t ih[40] = {}; uint32_t hs = 40; memcpy(ih, &hs, 4);
        memcpy(ih + 4, &w, 4); int nh = -h; memcpy(ih + 8, &nh, 4);
        ih[12] = 1; ih[14] = 24;
        fwrite(fh, 1, 14, f); fwrite(ih, 1, 40, f); fwrite(tmp.data(), 1, imgSz, f);
        fclose(f);
    }
    SelectObject(mem, old); DeleteObject(bmp); DeleteDC(mem); ReleaseDC(nullptr, scr);
    printf("saved screen (%d,%d) %dx%d\n", x, y, w, h);
    return 0;
}
