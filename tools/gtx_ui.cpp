// Reads GTX Broadcast's status lines and presses the microphone button, with
// no cursor and no screenshot, so the audio page can be walked from a script.
//
//   gtx_ui status
//       status: the line under the preview (starts with a bullet; "Error:" when red)
//       note:   the dim line under it (starts with an em dash; hidden otherwise)
//       button: the feed control's label (Stop / Resume live feed)
//       test:   the test control's label (Test microphone / Stop test)
//
//   gtx_ui mic [--expect <text>] [--timeout ms] [--settle ms]
//       presses the feed control (Stop / Resume live feed), waits for the
//       status to change, and exits 2 unless --expect appears in the status
//       line within --timeout (default 4000 ms). Without --expect it just
//       waits --settle (900 ms). It never starts a test.
//
//   gtx_ui test [--expect <text>] [--timeout ms] [--settle ms]
//       same, for the test control (Test microphone / Stop test).
//
//   The status line also reports both controls: `button:` for the feed one and
//   `test:` for the test one, each marked (disabled) when it cannot be used.
//
// Exit: 0 ok, 1 window or control not found, 2 --expect never matched.
#define UNICODE
#define _UNICODE
#include <windows.h>
#include <cstdio>
#include <cstring>
#include <string>

namespace {

std::string narrow(const std::wstring& w) {
    if (w.empty()) return std::string();
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s((size_t)n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), &s[0], n, nullptr, nullptr);
    return s;
}

std::wstring wide(const char* s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, nullptr, 0);
    std::wstring w((size_t)(n > 0 ? n - 1 : 0), L'\0');
    if (n > 1) MultiByteToWideChar(CP_UTF8, 0, s, -1, &w[0], n);
    return w;
}

std::wstring textOf(HWND h) {
    wchar_t t[1024] = {};
    if (h) GetWindowTextW(h, t, 1024);
    return t;
}

// The status line always starts with U+25CF ("● ", or "● Error: " when red) and
// the note under it with U+2014 ("— "); setStatusUi in src/app_win32.cpp never
// writes anything else into those two controls, so the two are unambiguous even
// though the controls carry no ids.
struct Ui {
    HWND main = nullptr, status = nullptr, note = nullptr;
    HWND button = nullptr;  // feed control: Stop / Resume live feed
    HWND testBtn = nullptr; // test control: Test microphone / Stop test
};

BOOL CALLBACK scanChild(HWND h, LPARAM lp) {
    Ui* ui = (Ui*)lp;
    char cls[64] = {};
    GetClassNameA(h, cls, 64);
    std::wstring t = textOf(h);
    // GetClassName reports the registered system class, i.e. "Static" / "Button".
    if (!_stricmp(cls, "Static")) {
        if (!t.empty() && t[0] == 0x25CF && !ui->status) ui->status = h;
        else if (!t.empty() && t[0] == 0x2014 && !ui->note) ui->note = h;
    }
    // Fallback for the two buttons if the app's test hooks are missing. The
    // feed control never says "Test microphone", so the labels are disjoint
    // and a match cannot land on the wrong control.
    if (!_stricmp(cls, "Button")) {
        if (!ui->button && (t == L"Stop live feed" || t == L"Resume live feed" ||
                            t == L"Live feed off"))
            ui->button = h;
        if (!ui->testBtn && (t == L"Test microphone" || t == L"Stop test"))
            ui->testBtn = h;
    }
    return TRUE;
}

bool readUi(Ui& ui) {
    for (int i = 0; i < 50 && !ui.main; ++i) {
        ui.main = FindWindowW(L"GTXBroadcast", nullptr);
        if (!ui.main) Sleep(100);
    }
    if (!ui.main) { fprintf(stderr, "main window not found (is GTX Broadcast running?)\n"); return false; }
    HWND hook = (HWND)GetPropW(ui.main, L"testBtnHwnd");
    HWND testHook = (HWND)GetPropW(ui.main, L"testMicBtnHwnd");
    EnumChildWindows(ui.main, scanChild, (LPARAM)&ui);
    if (hook && IsWindow(hook)) ui.button = hook;
    if (testHook && IsWindow(testHook)) ui.testBtn = testHook;
    if (!ui.status) { fprintf(stderr, "status control not found\n"); return false; }
    return true;
}

void printUi(const Ui& ui) {
    char hwnd[32];
    snprintf(hwnd, sizeof hwnd, "%p", (void*)ui.main);
    std::wstring st = textOf(ui.status);
    std::wstring note = textOf(ui.note);
    printf("window: %s\n", hwnd);
    printf("status: %s\n", narrow(st).c_str());
    printf("error: %s\n", st.rfind(L"\u25CF Error:", 0) == 0 ? "yes" : "no");
    printf("note: %s\n", note.empty() ? "(hidden)" : narrow(note).c_str());
    printf("button: %s%s\n", ui.button ? narrow(textOf(ui.button)).c_str() : "(not found)",
        ui.button && !IsWindowEnabled(ui.button) ? " (disabled)" : "");
    printf("test: %s%s\n", ui.testBtn ? narrow(textOf(ui.testBtn)).c_str() : "(not found)",
        ui.testBtn && !IsWindowEnabled(ui.testBtn) ? " (disabled)" : "");
}

} // namespace

int main(int argc, char** argv) {
    const char* cmd = argc > 1 ? argv[1] : "status";
    std::wstring expect;
    int timeoutMs = 4000, settleMs = 900;
    for (int i = 2; i < argc; ++i) {
        if (!strcmp(argv[i], "--expect") && i + 1 < argc) expect = wide(argv[++i]);
        else if (!strcmp(argv[i], "--timeout") && i + 1 < argc) timeoutMs = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--settle") && i + 1 < argc) settleMs = atoi(argv[++i]);
        else { fprintf(stderr, "unknown option %s\n", argv[i]); return 1; }
    }
    Ui ui;
    if (!readUi(ui)) return 1;

    if (!strcmp(cmd, "status")) { printUi(ui); return 0; }
    if (strcmp(cmd, "mic") && strcmp(cmd, "test")) {
        fprintf(stderr, "usage: gtx_ui status | gtx_ui mic|test [--expect text] "
            "[--timeout ms] [--settle ms]\n");
        return 1;
    }
    // mic = the feed control (Stop/Resume live feed), test = the test control.
    HWND target = !strcmp(cmd, "test") ? ui.testBtn : ui.button;
    if (!target) { fprintf(stderr, "%s button not found\n", cmd); return 1; }
    if (!IsWindowEnabled(target)) {
        fprintf(stderr, "%s button is disabled\n", cmd);
        printUi(ui);
        return 1;
    }
    printf("pressing: %s\n", narrow(textOf(target)).c_str());
    SendMessageW(target, BM_CLICK, 0, 0);

    if (expect.empty()) { Sleep(settleMs); printUi(ui); return 0; }
    // The button acts on the UI thread and the session machine reports through
    // a posted status, so poll rather than sleeping one fixed amount.
    std::wstring st;
    for (int waited = 0; waited <= timeoutMs; waited += 150) {
        st = textOf(ui.status);
        if (st.find(expect) != std::wstring::npos) break;
        Sleep(150);
    }
    printUi(ui);
    if (st.find(expect) == std::wstring::npos) {
        fprintf(stderr, "expected \"%s\" in the status line\n", narrow(expect).c_str());
        return 2;
    }
    return 0;
}
