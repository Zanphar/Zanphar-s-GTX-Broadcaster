// gtx_shot: captures the GTX Broadcast window to BMP (for the screenshot request).
// Usage: gtx_shot.exe [out.bmp]  (waits up to ~10s for the window to appear)
#define UNICODE
#define _UNICODE
#include <windows.h>
#ifndef PW_RENDERFULLCONTENT
#define PW_RENDERFULLCONTENT 2
#endif
#include <cstdio>
#include <string>
#include "gtx/video_engine.h"

int main(int argc, char** argv) {
    std::wstring out = L"screenshot.bmp";
    if (argc > 1) { std::string a(argv[1]); out.assign(a.begin(), a.end()); }
    HWND hw = nullptr;
    for (int i = 0; i < 100 && !hw; ++i) {
        hw = FindWindow(L"GTXBroadcast", nullptr);
        if (!hw) Sleep(100);
    }
    if (!hw) { printf("window not found\n"); return 1; }
    // bring to front so PrintWindow gets the themed frame
    SetForegroundWindow(hw);
    Sleep(600);
    RECT rc{}; GetWindowRect(hw, &rc);
    int w = rc.right - rc.left, h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0) { printf("bad rect\n"); return 1; }
    HDC scr = GetDC(nullptr), mem = CreateCompatibleDC(scr);
    HBITMAP bmp = CreateCompatibleBitmap(scr, w, h);
    HGDIOBJ old = SelectObject(mem, bmp);
    // PrintWindow captures the themed window even if overlapped
    BOOL ok = PrintWindow(hw, mem, PW_RENDERFULLCONTENT);
    if (!ok) BitBlt(mem, 0, 0, w, h, scr, rc.left, rc.top, SRCCOPY);
    // read back as 24-bit
    BITMAPINFO bi{}; bi.bmiHeader.biSize = sizeof bi.bmiHeader;
    bi.bmiHeader.biWidth = w; bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 24;
    gtx::Image img; img.w = w; img.h = h; img.px.resize((size_t)w * h * 3);
    std::vector<uint8_t> bgr((size_t)w * h * 3);
    // stride DWORD-aligned
    int stride = ((w * 24 + 31) / 32) * 4;
    std::vector<uint8_t> tmp((size_t)stride * h);
    if (!GetDIBits(mem, bmp, 0, h, tmp.data(), &bi, DIB_RGB_COLORS)) {
        printf("GetDIBits failed\n");
        return 1;
    }
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            uint8_t b = tmp[(size_t)y * stride + x * 3 + 0];
            uint8_t g = tmp[(size_t)y * stride + x * 3 + 1];
            uint8_t r = tmp[(size_t)y * stride + x * 3 + 2];
            auto* p = img.at(x, y);
            p[0] = r; p[1] = g; p[2] = b;
        }
    SelectObject(mem, old);
    DeleteObject(bmp); DeleteDC(mem); ReleaseDC(nullptr, scr);
    std::string narrow(out.begin(), out.end());
    if (!gtx::saveBmp(narrow, img)) { printf("save failed\n"); return 1; }
    printf("saved %dx%d\n", w, h);
    return 0;
}
