// Regression driver: reliable message-based control of GTXBroadcast.
// Usage: gtx_regdrv.exe <cmd> [args]
//   nav <mic|spk|cam>            - BM_CLICK nav button, print ok
//   gear-open                   - BM_CLICK gear, print menu vis
//   gear-sel <0|1>              - select gear item, print page
//   combo-open <name>           - BM_CLICK combo field, print list vis+rect
//   combo-sel <name> <idx>      - set sel + send LBN_SELCHANGE, print new text
//   combo-count <name>          - print item count
//   check-toggle <name>         - send mouse down/up to check STATIC, print ok
//   gpu-text                    - print GPU status text
//   page                        - print current page via visible EFFECTS set
// Names: mic, sv, spk, camsrc, res, bg, close, inst
#include <windows.h>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

static HWND g_main = nullptr;
struct Cand { HWND h; RECT r; std::string t; std::string cls; };
static std::vector<Cand> g_all;
static BOOL CALLBACK enumCb(HWND hw, LPARAM) {
    char cls[64] = {}; GetClassNameA(hw, cls, 64);
    char t[256] = {}; GetWindowTextA(hw, t, 256);
    RECT r{}; GetWindowRect(hw, &r);
    g_all.push_back({hw, r, t, cls});
    return TRUE;
}
static void refresh() { g_all.clear(); EnumChildWindows(g_main, enumCb, 0); }
// Buttons with identical rects exist across pages (mic/spk/cam source share
// coords); only the visible one is the live control.
static HWND visButtonAt(int x, int y) {
    for (auto& c : g_all) {
        if (c.cls != "Button") continue;
        if (!IsWindowVisible(c.h)) continue;
        if (x >= c.r.left && x < c.r.right && y >= c.r.top && y < c.r.bottom) return c.h;
    }
    return nullptr;
}
static HWND findBtnByText(const char* txt) {
    for (auto& c : g_all)
        if (c.cls == "Button" && c.t == txt && IsWindowVisible(c.h)) return c.h;
    return nullptr;
}
// check STATICs have empty text; identify by visible order among STATICs with
// empty text on the current page is fragile, so match by rect instead.
static HWND visStaticAt(int x, int y) {
    for (auto& c : g_all) {
        if (c.cls != "Static") continue;
        if (!IsWindowVisible(c.h)) continue;
        if (!c.t.empty()) continue;
        if (x >= c.r.left && x < c.r.right && y >= c.r.top && y < c.r.bottom) return c.h;
    }
    return nullptr;
}
static std::string w2s(const wchar_t* w) {
    std::string s; for (; *w; ++w) s.push_back((char)(*w < 128 ? *w : '?'));
    return s;
}
int main(int argc, char** argv) {
    for (int i = 0; i < 50 && !g_main; ++i) {
        g_main = FindWindowW(L"GTXBroadcast", nullptr);
        if (!g_main) Sleep(100);
    }
    if (!g_main) { printf("window not found\n"); return 1; }
    if (argc < 2) { printf("usage: regdrv <cmd>\n"); return 2; }
    refresh();
    std::string cmd = argv[1];
    if (cmd == "nav") {
        if (argc < 3) return 2;
        const char* want = argv[2];
        const char* txt = !strcmp(want, "mic") ? "Microphone" : !strcmp(want, "spk") ? "Speakers" : "Camera";
        HWND b = findBtnByText(txt);
        if (!b) { printf("nav %s not found\n", want); return 1; }
        SendMessage(b, 0x00F5, 0, 0);
        Sleep(500);
        printf("nav %s ok\n", want);
        return 0;
    }
    if (cmd == "gear-open") {
        // Gear opens Settings directly (specs live at its bottom); no popup.
        HWND b = findBtnByText("Settings");
        if (!b) { printf("gear not found\n"); return 1; }
        // Post (not Send): the handler refreshes specs via WMI, which fails
        // with RPC_E_CANTCALLOUT_ININPUTSYNCCALL under input-synchronous
        // cross-process SendMessage. Real clicks use the loop; PostMessage
        // is the faithful path. (WMI itself runs on a worker thread.)
        PostMessage(b, 0x00F5, 0, 0);
        Sleep(2500); // WMI query runs synchronously on the UI thread
        refresh();
        for (auto& c : g_all)
            if (c.cls == "Static" && IsWindowVisible(c.h) && c.t == "SETTINGS") {
                printf("settings open\n"); return 0;
            }
        printf("settings NOT open\n"); return 1;
    }
    if (cmd == "gear-sel") {
        // Compat no-op: the gear menu is gone (single Settings destination).
        // Verify the Settings page is showing.
        refresh();
        for (auto& c : g_all)
            if (c.cls == "Static" && IsWindowVisible(c.h) && c.t == "SETTINGS") {
                printf("gear-sel %s ok (settings)\n", argv[2]); return 0;
            }
        printf("settings NOT open\n"); return 1;
    }
    if (cmd == "combo-open" || cmd == "combo-sel" || cmd == "combo-count") {
        if (argc < 3) return 2;
        std::string name = argv[2];
        // anchor screen points (from probe): which visible button to press
        // Anchors are CLIENT coords (position-independent; the old screen
        // coords went stale whenever the window moved). Converted to screen
        // below before hitting the screen-rect scan.
        struct Anchor { const char* n; int x, y; };
        Anchor anchors[] = {
            {"mic", 962, 123}, {"sv", 952, 399}, {"spk", 962, 123},
            {"camsrc", 952, 121}, {"res", 880, 173}, {"bg", 1023, 173},
            {"filter", 880, 426}, {"lens", 1023, 426},
            {"bgsrc", 952, 527},
            {"close", 512, 125}, {"inst", 512, 191},
        };
        int ax = -1, ay = -1;
        for (auto& a : anchors) if (name == a.n) { ax = a.x; ay = a.y; }
        // settings combos live in center column; locate by order instead:
        HWND target = nullptr;
        if (name == "close" || name == "inst") {
            // Nth visible Button with empty text on settings page
            int want = (name == "close") ? 0 : 1, seen = -1;
            for (auto& c : g_all) {
                if (c.cls != "Button" || !IsWindowVisible(c.h) || !c.t.empty()) continue;
                // skip nav + test + gpu buttons (they have text or known spots)
                if (c.r.left < 300) continue; // center column only
                ++seen;
                if (seen == want) { target = c.h; break; }
            }
        } else {
            POINT o{ax, ay}; ClientToScreen(g_main, &o);
            target = visButtonAt(o.x, o.y);
        }
        if (cmd == "combo-count") {
            // count via listbox pairing is internal; use probe-style: find lists
            refresh();
            printf("combo %s field=%p\n", name.c_str(), target);
            return target ? 0 : 1;
        }
        if (!target) { printf("combo %s not found\n", name.c_str()); return 1; }
        if (cmd == "combo-open") {
            SendMessage(target, 0x00F5, 0, 0);
            Sleep(500);
            refresh();
            for (auto& c : g_all)
                if (c.cls == "ListBox" && IsWindowVisible(c.h)) {
                    int n = (int)SendMessage(c.h, LB_GETCOUNT, 0, 0);
                    RECT wr{}; GetWindowRect(g_main, &wr);
                    printf("list vis=1 items=%d rect=(%ld,%ld)-(%ld,%ld) win=(%ld,%ld)-(%ld,%ld)\n",
                        n, c.r.left, c.r.top, c.r.right, c.r.bottom,
                        wr.left, wr.top, wr.right, wr.bottom);
                    return 0;
                }
            printf("list vis=0\n"); return 0;
        }
        if (cmd == "combo-sel") {
            int idx = atoi(argv[3]);
            SendMessage(target, 0x00F5, 0, 0);
            Sleep(400);
            refresh();
            HWND list = nullptr;
            for (auto& c : g_all)
                if (c.cls == "ListBox" && IsWindowVisible(c.h)) { list = c.h; break; }
            if (!list) { printf("list did not open\n"); return 1; }
            int n = (int)SendMessage(list, LB_GETCOUNT, 0, 0);
            if (idx < 0 || idx >= n) { printf("idx %d out of %d\n", idx, n); return 1; }
            SendMessage(list, LB_SETCURSEL, idx, 0);
            SendMessage(g_main, WM_COMMAND, MAKEWPARAM(0, 1), (LPARAM)list);
            Sleep(500);
            printf("combo %s sel=%d/%d ok\n", name.c_str(), idx, n);
            return 0;
        }
    }
    if (cmd == "check-toggle") {
        if (argc < 4) return 2;
        int x = atoi(argv[2]), y = atoi(argv[3]);
        HWND s = visStaticAt(x, y);
        if (!s) { printf("check at %d,%d not found\n", x, y); return 1; }
        RECT rc{}; GetClientRect(s, &rc);
        LPARAM lp = MAKELPARAM((rc.right - rc.left) / 2, (rc.bottom - rc.top) / 2);
        SendMessage(s, WM_LBUTTONDOWN, 0, lp);
        SendMessage(s, WM_LBUTTONUP, 0, lp);
        Sleep(400);
        printf("toggle %p ok\n", s);
        return 0;
    }
    if (cmd == "slider-set") {
        if (argc < 6) return 2;
        int x0 = atoi(argv[2]), x1 = atoi(argv[3]), sy = atoi(argv[4]);
        double frac = atof(argv[5]);
        int sx = (int)(x0 + (x1 - x0) * frac);
        HWND s = visStaticAt((x0 + x1) / 2, sy);
        if (!s) { printf("slider at %d,%d not found\n", (x0 + x1) / 2, sy); return 1; }
        POINT pt{sx, sy}; ScreenToClient(g_main, &pt);
        LPARAM lp = MAKELPARAM(pt.x, pt.y);
        SendMessage(s, WM_LBUTTONDOWN, MK_LBUTTON, lp);
        SendMessage(s, WM_LBUTTONUP, 0, lp);
        Sleep(300);
        printf("slider %p frac=%.2f ok\n", s, frac);
        return 0;
    }
    if (cmd == "gpu-text") {
        refresh();
        for (auto& c : g_all)
            if (c.cls == "Static" && c.t.find("GPU:") == 0) { printf("gpu '%s'\n", c.t.c_str()); return 0; }
        printf("gpu text not found\n"); return 1;
    }
    if (cmd == "page") {
        refresh();
        // center title tells settings/specs; otherwise which EFFECTS ctrls visible
        for (auto& c : g_all)
            if (c.cls == "Static" && (c.t == "SETTINGS" || c.t == "PREVIEW")) {
                if (c.t != "PREVIEW" && IsWindowVisible(c.h)) { printf("page %s\n", c.t.c_str()); return 0; }
            }
        // find visible test btn (mic) / spk echo / cam res to infer
        for (auto& c : g_all) {
            if (c.cls == "Button" && IsWindowVisible(c.h)) {
                if (c.t == "Test microphone" || c.t == "Stop test" ||
                    c.t == "Stop live feed" || c.t == "Resume live feed") {
                    printf("page mic\n"); return 0;
                }
            }
        }
        for (auto& c : g_all)
            if (c.cls == "Static" && IsWindowVisible(c.h)) {
                if (c.t == "Speaker source") { printf("page spk\n"); return 0; }
                if (c.t == "Camera source") { printf("page cam\n"); return 0; }
                if (c.t == "Microphone source") { printf("page mic\n"); return 0; }
            }
        printf("page unknown\n"); return 0;
    }
    if (cmd == "spec-text") {
        // Specs live in their own dialog now: find its read-only report.
        HWND dlg = FindWindowW(L"GTXSpecDlg", nullptr);
        HWND ed = dlg ? FindWindowExW(dlg, nullptr, L"Edit", nullptr) : nullptr;
        if (ed && IsWindowVisible(ed)) {
            int n = GetWindowTextLengthA(ed);
            std::string s(n + 1, 0);
            GetWindowTextA(ed, s.data(), n + 1);
            s.resize(n);
            printf("specs len=%d\n%s\n", n, s.substr(0, 2000).c_str());
            return 0;
        }
        printf("spec dialog not open (press Show system specs first)\n"); return 1;
    }
    if (cmd == "close-popups") {
        SendMessage(g_main, WM_COMMAND, MAKEWPARAM(0, 0), 0);
        // click-away: focus main to kill list focus
        SetFocus(g_main);
        Sleep(300);
        refresh();
        int open = 0;
        for (auto& c : g_all)
            if (c.cls == "ListBox" && IsWindowVisible(c.h)) ++open;
        printf("popups-open=%d\n", open);
        return 0;
    }
    printf("unknown cmd\n"); return 2;
}
