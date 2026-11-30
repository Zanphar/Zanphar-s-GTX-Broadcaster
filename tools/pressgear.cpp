// pressgear: presses the gear (Settings) button directly, no cursor needed.
// The gear opens the Settings page itself now - there is no gear menu any
// more - so this reports which page the app is showing instead of a menu's
// visibility. The app's own center title reads "SETTINGS" on that page and
// "PREVIEW" on the Microphone/Speakers/Camera pages, which makes the result
// readable from outside the process.
// Usage: gtx_pressgear.exe        -> press the gear, expect page=SETTINGS
//        gtx_pressgear.exe state  -> report the current page only
//        gtx_pressgear.exe mic    -> press the Microphone tab, expect page=PREVIEW
// Exit: 0 as expected, 1 window/button/page not found, 2 bad argument,
//       3 the page did not change (wrong build running, or a blocked click).
#include <windows.h>
#include <cstdio>
#include <cstring>

struct Find {
    const wchar_t* cls;  // exact class name
    const wchar_t* text; // exact window text
    HWND hit;
};

static BOOL CALLBACK findProc(HWND c, LPARAM p) {
    Find* f = (Find*)p;
    wchar_t cls[64] = {}, t[160] = {};
    GetClassNameW(c, cls, 64);
    if (wcscmp(cls, f->cls) != 0) return TRUE;
    GetWindowTextW(c, t, 160);
    if (wcscmp(t, f->text) == 0) { f->hit = c; return FALSE; }
    return TRUE;
}

static HWND findChild(HWND parent, const wchar_t* cls, const wchar_t* text) {
    Find f{cls, text, nullptr};
    EnumChildWindows(parent, findProc, (LPARAM)&f);
    return f.hit;
}

// Page the app is showing, from its center title (see showPage()).
static const char* currentPage(HWND hw) {
    if (findChild(hw, L"Static", L"SETTINGS")) return "SETTINGS";
    if (findChild(hw, L"Static", L"PREVIEW")) return "PREVIEW";
    return nullptr;
}

int main(int argc, char** argv) {
    HWND hw = nullptr;
    for (int i = 0; i < 50 && !hw; ++i) {
        hw = FindWindowW(L"GTXBroadcast", nullptr);
        if (!hw) Sleep(100);
    }
    if (!hw) { printf("window not found\n"); return 1; }

    const bool stateOnly = argc > 1 && !strcmp(argv[1], "state");
    const bool backToMic = argc > 1 && !strcmp(argv[1], "mic");
    if (argc > 1 && !stateOnly && !backToMic) {
        printf("usage: gtx_pressgear.exe [state|mic]\n");
        return 2;
    }
    if (!stateOnly) {
        // "Settings" = the gear in the header, "Microphone" = left-rail tab.
        const wchar_t* want = backToMic ? L"Microphone" : L"Settings";
        HWND btn = findChild(hw, L"Button", want);
        if (!btn) {
            printf("%s button not found\n", backToMic ? "Microphone" : "Settings");
            return 1;
        }
        printf("pressing %s %p\n", backToMic ? "Microphone" : "Settings", (void*)btn);
        SendMessage(btn, BM_CLICK, 0, 0);
        Sleep(800);
    }
    const char* page = currentPage(hw);
    if (!page) { printf("page title not found\n"); return 1; }
    printf("page=%s\n", page);
    const char* want = backToMic ? "PREVIEW" : "SETTINGS";
    if (!stateOnly && strcmp(page, want) != 0) {
        printf("FAIL: expected page=%s after pressing\n", want);
        return 3;
    }
    return 0;
}
