// traycheck: verifies the app's notification icon is actually registered
// (Shell_NotifyIconGetRect fails when the icon is absent) and reports the
// main window's visibility/state. Usage: traycheck.exe
#include <windows.h>
#include <shellapi.h>
#include <cstdio>

int main(int argc, char** argv) {
    HWND hw = nullptr;
    for (int i = 0; i < 50 && !hw; ++i) {
        hw = FindWindowW(L"GTXBroadcast", nullptr);
        if (!hw) Sleep(100);
    }
    if (!hw) { printf("window not found\n"); return 1; }
    if (argc > 1 && !strcmp(argv[1], "click")) {
        // Simulate Explorer delivering an icon click (v4: NIN_SELECT).
        PostMessage(hw, WM_APP + 42, 0, NIN_SELECT);
        printf("click posted\n");
        return 0;
    }
    if (argc > 1 && !strcmp(argv[1], "close")) {
        PostMessage(hw, WM_CLOSE, 0, 0);
        printf("close posted\n");
        return 0;
    }
    if (argc > 1 && !strcmp(argv[1], "rclick")) {
        PostMessage(hw, WM_APP + 42, 0, WM_CONTEXTMENU);
        printf("rclick posted\n");
        return 0;
    }
    printf("visible=%d iconic=%d\n", IsWindowVisible(hw) ? 1 : 0, IsIconic(hw) ? 1 : 0);
    NOTIFYICONIDENTIFIER id{};
    id.cbSize = sizeof id;
    id.hWnd = hw; id.uID = 1;
    RECT rc{};
    HRESULT hr = Shell_NotifyIconGetRect(&id, &rc);
    printf("trayicon hr=0x%08lx %s rect=(%ld,%ld)-(%ld,%ld)\n", hr,
        SUCCEEDED(hr) ? "PRESENT" : "ABSENT", rc.left, rc.top, rc.right, rc.bottom);
    return SUCCEEDED(hr) ? 0 : 2;
}
