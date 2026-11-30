// Press the Test microphone / Stop test button directly (no cursor needed).
#include <windows.h>
#include <cstdio>
static HWND g_btn = nullptr;
static BOOL CALLBACK cb(HWND hw, LPARAM) {
    char cls[64] = {};
    GetClassNameA(hw, cls, 64);
    if (strcmp(cls, "Button")) return TRUE;
    char t[64] = {};
    GetWindowTextA(hw, t, 64);
    if (!strncmp(t, "Test microphone", 15) || !strncmp(t, "Stop test", 9) ||
        !strncmp(t, "Stop live feed", 14) || !strncmp(t, "Resume live feed", 16)) g_btn = hw;
    return TRUE;
}
int main() {
    HWND hw = nullptr;
    for (int i = 0; i < 50 && !hw; ++i) { hw = FindWindowW(L"GTXBroadcast", nullptr); if (!hw) Sleep(100); }
    if (!hw) { printf("window not found\n"); return 1; }
    EnumChildWindows(hw, cb, 0);
    if (!g_btn) { printf("test button not found\n"); return 1; }
    char t[64] = {};
    GetWindowTextA(g_btn, t, 64);
    printf("pressing '%s' %p\n", t, g_btn);
    SendMessage(g_btn, BM_CLICK, 0, 0);
    Sleep(800);
    GetWindowTextA(g_btn, t, 64);
    printf("now '%s'\n", t);
    return 0;
}
