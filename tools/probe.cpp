// Probe: dumps child windows + listbox contents of GTX Broadcast.
#include <windows.h>
#include <cstdio>

static void dumpList(HWND lb) {
    LRESULT n = SendMessage(lb, LB_GETCOUNT, 0, 0);
    printf("  LISTBOX items=%lld\n", (long long)n);
    for (long long i = 0; i < n && i < 24; ++i) {
        wchar_t t[256] = {};
        SendMessage(lb, LB_GETTEXT, (WPARAM)i, (LPARAM)t);
        char narrow[256] = {};
        WideCharToMultiByte(CP_UTF8, 0, t, -1, narrow, 256, nullptr, nullptr);
        LRESULT sel = SendMessage(lb, LB_GETCURSEL, 0, 0);
        printf("    [%lld]%s %s\n", i, (long long)i == sel ? "*" : " ", narrow);
    }
}

static BOOL CALLBACK cb(HWND hw, LPARAM) {
    char cls[64] = {};
    GetClassNameA(hw, cls, 64);
    RECT r{}; GetWindowRect(hw, &r);
    LONG st = GetWindowLong(hw, GWL_STYLE);
    bool vis = (st & WS_VISIBLE) != 0;
    char txt[128] = {};
    GetWindowTextA(hw, txt, 128);
    printf("%p class=%s vis=%d rect=(%ld,%ld)-(%ld,%ld) text='%s'\n",
        hw, cls, vis, r.left, r.top, r.right, r.bottom, txt);
    if (strcmp(cls, "ListBox") == 0) dumpList(hw);
    return TRUE;
}

static HWND g_firstVisList = nullptr;
static BOOL CALLBACK findCb(HWND hw, LPARAM) {
    char cls[64] = {};
    GetClassNameA(hw, cls, 64);
    if (!strcmp(cls, "ListBox") && (GetWindowLong(hw, GWL_STYLE) & WS_VISIBLE) && !g_firstVisList)
        g_firstVisList = hw;
    return TRUE;
}

int main(int argc, char** argv) {
    HWND hw = nullptr;
    for (int i = 0; i < 50 && !hw; ++i) {
        hw = FindWindowW(L"GTXBroadcast", nullptr);
        if (!hw) Sleep(100);
    }
    if (!hw) { printf("window not found\n"); return 1; }
    if (argc > 1) {
        // probe action on the first VISIBLE listbox (the open popup)
        EnumChildWindows(hw, findCb, 0);
        if (!g_firstVisList) { printf("no visible list\n"); return 1; }
        if (!strcmp(argv[1], "repaint")) {
            InvalidateRect(g_firstVisList, nullptr, TRUE);
            UpdateWindow(g_firstVisList);
            printf("repainted %p\n", g_firstVisList);
            return 0;
        }
        if (!strcmp(argv[1], "sel") && argc > 2) {
            int i = atoi(argv[2]);
            SendMessage(g_firstVisList, LB_SETCURSEL, (WPARAM)i, 0);
            printf("cursel=%d\n", i);
            return 0;
        }
        if (!strcmp(argv[1], "count")) {
            printf("count=%lld cur=%lld\n",
                (long long)SendMessage(g_firstVisList, LB_GETCOUNT, 0, 0),
                (long long)SendMessage(g_firstVisList, LB_GETCURSEL, 0, 0));
            return 0;
        }
    }
    printf("main %p\n", hw);
    EnumChildWindows(hw, cb, 0);
    return 0;
}
