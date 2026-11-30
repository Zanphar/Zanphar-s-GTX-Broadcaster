// Clicks a client-area point of the GTX Broadcast window (real mouse input).
// Usage: gtx_click.exe <clientX> <clientY>
#include <windows.h>
#include <cstdio>

int main(int argc, char** argv) {
    if (argc < 3) { printf("usage: gtx_click <clientX> <clientY>\n"); return 2; }
    int cx = atoi(argv[1]), cy = atoi(argv[2]);
    HWND hw = nullptr;
    for (int i = 0; i < 50 && !hw; ++i) { hw = FindWindowW(L"GTXBroadcast", nullptr); if (!hw) Sleep(100); }
    if (!hw) { printf("window not found\n"); return 1; }
    POINT p{cx, cy};
    if (!ClientToScreen(hw, &p)) { printf("cts failed\n"); return 1; }
    SetForegroundWindow(hw);
    Sleep(300);
    SetCursorPos(p.x, p.y);
    Sleep(120);
    mouse_event(MOUSEEVENTF_LEFTDOWN, 0, 0, 0, 0);
    Sleep(60);
    mouse_event(MOUSEEVENTF_LEFTUP, 0, 0, 0, 0);
    Sleep(400);
    printf("clicked screen %ld,%ld\n", p.x, p.y);
    return 0;
}
