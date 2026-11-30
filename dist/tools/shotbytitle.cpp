// Captures any visible window whose title contains a substring.
// Usage: shotbytitle.exe <title-substring> <out.bmp>
#include <windows.h>
#include <cstdio>
#include <cstdint>
#include <string>
#include <vector>

static std::string g_needle;
static HWND g_found = nullptr;

static BOOL CALLBACK enumCb(HWND hw, LPARAM) {
    if (!IsWindowVisible(hw)) return TRUE;
    char t[512] = {};
    GetWindowTextA(hw, t, 512);
    std::string s(t);
    if (s.find(g_needle) != std::string::npos && s.size() > 0) {
        // prefer the largest matching window (main app, not tooltips)
        RECT r{}; GetWindowRect(hw, &r);
        LONG area = (r.right - r.left) * (r.bottom - r.top);
        RECT fr{}; LONG farea = 0;
        if (g_found) { GetWindowRect(g_found, &fr); farea = (fr.right - fr.left) * (fr.bottom - fr.top); }
        if (!g_found || area > farea) g_found = hw;
    }
    return TRUE;
}

int main(int argc, char** argv) {
    if (argc < 3) { printf("usage: shotbytitle <title-sub> <out.bmp>\n"); return 2; }
    g_needle = argv[1];
    std::string out(argv[2]);
    for (int i = 0; i < 50 && !g_found; ++i) { EnumWindows(enumCb, 0); if (!g_found) Sleep(200); }
    if (!g_found) { printf("window not found: %s\n", argv[1]); return 1; }
    char title[512] = {};
    GetWindowTextA(g_found, title, 512);
    printf("found: %s\n", title);
    SetForegroundWindow(g_found);
    Sleep(700);
    RECT rc{}; GetWindowRect(g_found, &rc);
    int w = rc.right - rc.left, h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0) { printf("bad rect\n"); return 1; }
    HDC scr = GetDC(nullptr), mem = CreateCompatibleDC(scr);
    HBITMAP bmp = CreateCompatibleBitmap(scr, w, h);
    HGDIOBJ old = SelectObject(mem, bmp);
    if (!PrintWindow(g_found, mem, 2)) BitBlt(mem, 0, 0, w, h, scr, rc.left, rc.top, SRCCOPY);
    BITMAPINFO bi{}; bi.bmiHeader.biSize = sizeof bi.bmiHeader;
    bi.bmiHeader.biWidth = w; bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 24;
    int stride = ((w * 24 + 31) / 32) * 4;
    std::vector<uint8_t> tmp((size_t)stride * h);
    if (!GetDIBits(mem, bmp, 0, h, tmp.data(), &bi, DIB_RGB_COLORS)) { printf("GetDIBits failed\n"); return 1; }
    // write BMP directly
    FILE* f = fopen(out.c_str(), "wb");
    if (!f) { printf("cannot write %s\n", out.c_str()); return 1; }
    uint32_t rowSz = stride, imgSz = rowSz * h, off = 14 + 40;
    uint8_t fh[14] = {'B','M',0,0,0,0,0,0,0,0,0,0,0,0};
    uint32_t fs = off + imgSz;
    memcpy(fh + 2, &fs, 4); memcpy(fh + 10, &off, 4);
    uint8_t ih[40] = {}; uint32_t hs = 40; memcpy(ih, &hs, 4);
    memcpy(ih + 4, &w, 4); int nh = -h; memcpy(ih + 8, &nh, 4);
    ih[12] = 1; ih[14] = 24;
    fwrite(fh, 1, 14, f); fwrite(ih, 1, 40, f); fwrite(tmp.data(), 1, imgSz, f);
    fclose(f);
    SelectObject(mem, old); DeleteObject(bmp); DeleteDC(mem); ReleaseDC(nullptr, scr);
    printf("saved %dx%d\n", w, h);
    return 0;
}
