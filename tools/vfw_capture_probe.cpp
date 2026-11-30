// vfw_capture_probe: can this camera deliver frames through Video for Windows?
//
// AVICap (msvfw32) on WDM devices goes through vfwwdm32.dll, which talks to
// the KSCATEGORY_CAPTURE pins directly. It never touches the Windows Camera
// Frame Server, so it is the one capture path that still works when that
// service cannot start - which is what this probe checks, and what the app
// falls back to.
//
// Usage: vfw_capture_probe.exe [name-substring] [seconds]
// Exit: 0 = frames arrived, 4 = no VFW driver matched, 8 = driver connected but
//       no frames, 9 = the driver refused the connect


#define WIN32_LEAN_AND_MEAN
#define WINVER 0x0A00
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <vfw.h>
#include <cstdio>
#include <string>

static volatile LONG g_frames = 0;
static int g_w = 0, g_h = 0, g_bits = 0;
static LRESULT CALLBACK capProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    return DefWindowProcW(h, m, w, l);
}
static LRESULT CALLBACK frameCb(HWND, LPVIDEOHDR vh) {
    if (vh && vh->dwBytesUsed) {
        if (InterlockedIncrement(&g_frames) == 1)
            printf("first frame: %lu bytes, flags=0x%lx\n",
                   (unsigned long)vh->dwBytesUsed, (unsigned long)vh->dwFlags);
    }
    return TRUE;
}

int main(int argc, char** argv) {
    const char* match = argc > 1 ? argv[1] : "USB Webcam";
    int seconds = argc > 2 ? atoi(argv[2]) : 3;

    wchar_t wmatch[128] = {};
    MultiByteToWideChar(CP_UTF8, 0, match, -1, wmatch, 127);
    printf("VFW drivers:\n");
    int nmatch = -1, count = 0;
    for (int i = 0; i < 10; ++i) {
        wchar_t name[128] = {}, ver[128] = {};
        if (!capGetDriverDescriptionW(i, name, 128, ver, 128)) break;
        ++count;
        printf("  [%d] %ls  (%ls)\n", i, name, ver);
        if (nmatch < 0 && wcsstr(name, wmatch)) nmatch = i;
    }
    printf("drivers: %d, match '%s' -> %d\n", count, match, nmatch);
    if (nmatch < 0 && count == 1) {
        // VfW publishes USB cameras under one generic entry ("Microsoft WDM
        // Image Capture (Win32)"), so a name match cannot be required: with a
        // single driver, that driver is the camera.
        nmatch = 0;
        printf("no name match; using the only driver 0\n");
    }
    if (nmatch < 0) { printf("RESULT: FAIL - camera not exposed to VFW\n"); return 4; }

    // A bare window class is enough: the capture window is never shown, frames
    // arrive through the stream callback.
    WNDCLASSW wc{};
    wc.lpfnWndProc = capProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"vfwprobe";
    RegisterClassW(&wc);
    HWND cap = capCreateCaptureWindowW(L"cap", WS_POPUP, 0, 0, 32, 32, nullptr, 0);
    if (!cap) { printf("RESULT: FAIL - capCreateCaptureWindow failed\n"); return 8; }

    if (!SendMessageW(cap, WM_CAP_DRIVER_CONNECT, nmatch, 0)) {
        printf("RESULT: FAIL - driver %d refused the connect\n", nmatch);
        DestroyWindow(cap);
        return 9;
    }
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    if (SendMessageW(cap, WM_CAP_GET_VIDEOFORMAT, sizeof(bi), (LPARAM)&bi)) {
        g_w = bi.bmiHeader.biWidth;
        g_h = bi.bmiHeader.biHeight;
        g_bits = bi.bmiHeader.biBitCount;
        printf("format: %dx%d %d bpp compression=%lu\n", g_w, g_h, g_bits,
               (unsigned long)bi.bmiHeader.biCompression);
    }
    SendMessageW(cap, WM_CAP_SET_CALLBACK_FRAME, 0, (LPARAM)frameCb);
    SendMessageW(cap, WM_CAP_SET_PREVIEW, FALSE, 0);
    if (!SendMessageW(cap, WM_CAP_SEQUENCE_NOFILE, 0, 0)) {
        // Streaming to file is refused for some drivers; the callback still
        // fires with WM_CAP_SET_CALLBACK_FRAME + preview when preview is on.
        printf("note: capture sequence refused, trying preview\n");
        SendMessageW(cap, WM_CAP_SET_PREVIEW, TRUE, 0);
    }
    printf("capturing for %d s...\n", seconds);
    for (int i = 0; i < seconds * 10; ++i) { Sleep(100); if (g_frames) break; }
    if (g_frames) Sleep(500);
    SendMessageW(cap, WM_CAP_STOP, 0, 0);
    SendMessageW(cap, WM_CAP_SET_CALLBACK_FRAME, 0, 0);
    SendMessageW(cap, WM_CAP_DRIVER_DISCONNECT, 0, 0);
    DestroyWindow(cap);

    printf("frames: %ld\n", (long)g_frames);
    if (g_frames > 0) {
        printf("RESULT: PASS - VFW delivers frames without the Frame Server\n");
        return 0;
    }
    printf("RESULT: FAIL - connected but no frames\n");
    return 8;
}
