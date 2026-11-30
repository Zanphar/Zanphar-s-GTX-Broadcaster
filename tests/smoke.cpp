// Headless smoke test: exercises the GTX DSP + image chain with no camera,
// microphone or window, so a build can be validated on any machine.
// Returns 0 when every stage produces sane output.
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h> // the forced-scale layout check launches the real exe

#include "gtx/audio_engine.h"
#include "gtx/media_io.h"
#include "gtx/video_engine.h"

namespace {

int g_failures = 0;

void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "[ ok ]" : "[FAIL]", what);
    if (!ok) ++g_failures;
}

// ---- forced-scale layout check -------------------------------------------
// GTXBroadcast.exe is launched with `--ui-scale=<s> --layout-dump=<file>`: it
// builds the entire UI at that scale, writes every control's class, text, rect
// and font height, then exits before the tray, hotkeys and camera start. The
// key controls are stated below in *design* pixels, exactly as their builders
// write them; a literal that skipped S() stays at its design size at 150%/200%
// and fails here, which is the check a human used to have to do on a 4K screen.
struct UiCtl {
    std::string kind, cls, text, page; // page: mic/spk/cam/set/chrome (9th dump field)
    int x = 0, y = 0, w = 0, h = 0, font = 0;
    bool visible = true; // 10th field: WS_VISIBLE on the window itself
};

int scaled(int design, double s) { return (int)(design * s + 0.5); }

std::wstring exeFolder() {
    wchar_t path[MAX_PATH]{};
    if (!GetModuleFileNameW(nullptr, path, MAX_PATH)) return L".";
    std::wstring s(path);
    size_t slash = s.find_last_of(L'\\');
    return slash == std::wstring::npos ? std::wstring(L".") : s.substr(0, slash);
}

bool layoutAppPresent() {
    const std::wstring exe = exeFolder() + L"\\GTXBroadcast.exe";
    return GetFileAttributesW(exe.c_str()) != INVALID_FILE_ATTRIBUTES;
}

// Runs the real exe with `args` after its path, sharing its own folder so the
// layout check never depends on the caller's current directory.
bool runExe(const std::wstring& args) {
    const std::wstring dir = exeFolder();
    const std::wstring cmd = L"\"" + dir + L"\\GTXBroadcast.exe\" " + args;
    std::vector<wchar_t> line(cmd.begin(), cmd.end());
    line.push_back(0);
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, line.data(), nullptr, nullptr, FALSE, 0, nullptr,
            dir.c_str(), &si, &pi))
        return false;
    const DWORD waited = WaitForSingleObject(pi.hProcess, 60000);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return waited == WAIT_OBJECT_0 && code == 0;
}

bool parseDump(const std::wstring& file, std::vector<UiCtl>& out) {
    FILE* f = _wfopen(file.c_str(), L"rb");
    if (!f) return false;
    char buf[1024];
    while (fgets(buf, sizeof buf, f)) {
        if (buf[0] == '#') continue;
        std::string row(buf);
        while (!row.empty() && (row.back() == '\n' || row.back() == '\r')) row.pop_back();
        std::vector<std::string> fld;
        size_t start = 0;
        for (;;) {
            size_t tab = row.find('\t', start);
            fld.push_back(row.substr(start, tab == std::string::npos ? std::string::npos
                                                                   : tab - start));
            if (tab == std::string::npos) break;
            start = tab + 1;
        }
        if (fld.size() < 8) continue; // metric rows carry no page tag
        UiCtl c;
        c.kind = fld[0];
        c.cls = fld[1];
        c.text = fld[2];
        if (fld.size() > 8) c.page = fld[8];
        if (fld.size() > 9) c.visible = fld[9] != "0";
        c.x = std::atoi(fld[3].c_str());
        c.y = std::atoi(fld[4].c_str());
        c.w = std::atoi(fld[5].c_str());
        c.h = std::atoi(fld[6].c_str());
        c.font = std::atoi(fld[7].c_str());
        out.push_back(c);
    }
    fclose(f);
    return !out.empty();
}

// Runs the real exe at `scale` and parses the dump it leaves behind.
bool dumpLayoutAt(double scale, std::vector<UiCtl>& out) {
    wchar_t temp[MAX_PATH]{};
    if (!GetTempPathW(MAX_PATH, temp)) return false;
    const int pct = (int)(scale * 100 + 0.5);
    const std::wstring file = std::wstring(temp) + L"gtx_layout_" +
        std::to_wstring(pct) + L".txt";
    _wremove(file.c_str());
    const bool ok = runExe(L"--ui-scale=" + std::to_wstring(scale) +
        L" --layout-dump=\"" + file + L"\"") && parseDump(file, out);
    _wremove(file.c_str());
    return ok;
}

// One dump per DPI: the exe sends WM_DPICHANGED itself for each value and
// writes `<file>.<dpi>`, so the rescale path is measured, not posted by hand.
bool dumpDpiSteps(const std::vector<int>& dpis, std::vector<std::vector<UiCtl>>& out) {
    wchar_t temp[MAX_PATH]{};
    if (!GetTempPathW(MAX_PATH, temp)) return false;
    const std::wstring file = std::wstring(temp) + L"gtx_layout_dpi.txt";
    std::wstring list;
    for (size_t i = 0; i < dpis.size(); ++i)
        list += (i ? L"," : L"") + std::to_wstring(dpis[i]);
    const bool ran = runExe(L"--layout-dump=\"" + file + L"\" --dpi-step=" + list);
    bool ok = ran;
    for (size_t i = 0; ok && i < dpis.size(); ++i) {
        const std::wstring step = file + L"." + std::to_wstring(dpis[i]);
        std::vector<UiCtl> ui;
        ok = parseDump(step, ui);
        if (ok) out.push_back(std::move(ui));
        _wremove(step.c_str());
    }
    _wremove(file.c_str());
    return ok && out.size() == dpis.size();
}

// The documented automatic rule, from the dump's own monitor numbers (see
// scaleForMonitor): the DPI, except at 100% on a tall panel where there is no
// scale to follow, in quarter steps, never smaller than 1x and never larger
// than the work area allows.
double expectedScaleForDpi(int dpi, int monH, int workW, int workH) {
    double want = dpi / 96.0;
    if (dpi < 110 && monH > 1440) want = monH / 1440.0;
    if (want < 1.0) want = 1.0;
    if (want > 2.0) want = 2.0;
    want = std::floor(want * 4.0 + 0.5) / 4.0;
    double fit = (workW - 32) / 1120.0;
    if (const double fh = (workH - 64) / 680.0; fh < fit) fit = fh;
    return fit > 1.0 && want > fit ? fit : want;
}

const UiCtl* findCtl(const std::vector<UiCtl>& v, const char* kind, const char* text) {
    for (const UiCtl& c : v)
        if (c.kind == kind && c.text == text) return &c;
    return nullptr;
}

// Which columns each page is built on, and the width a control in a half
// column keeps. The dump tags every control with its page, so a control that
// drifts off the grid or collapses into the left column - the bug that made the
// microphone's Rescan button land on its neighbour after a resize - fails here
// instead of needing a screenshot to notice.
int designX(const UiCtl& c, double s) { return (int)(c.x / s + 0.5); }
int designW(const UiCtl& c, double s) { return (int)(c.w / s + 0.5); }

std::string ctlName(const UiCtl& c) {
    std::string n = c.cls.empty() ? "control" : c.cls;
    if (!c.text.empty()) n += " '" + c.text + "'";
    return n;
}

// ---- the three popups ----------------------------------------------------
// Specs, Diagnostics and Virtual device drivers are WS_POPUP owned windows:
// PrintWindow returns a blank image for them, and the main-window dump only
// walks the main window, so nothing had ever measured them. That is how their
// bottom row shipped placed against the window height instead of the client
// (the caption cut ~11 px off it) and how their title text kept 14 px while the
// pages moved to 15. `--dialog-dump` records each one instead.
struct DlgSize { std::string tag; int w = 0; int h = 0; };

bool dumpDialogsAt(double scale, std::vector<UiCtl>& out) {
    wchar_t temp[MAX_PATH]{};
    if (!GetTempPathW(MAX_PATH, temp)) return false;
    const int pct = (int)(scale * 100 + 0.5);
    const std::wstring file = std::wstring(temp) + L"gtx_dialogs_" +
        std::to_wstring(pct) + L".txt";
    _wremove(file.c_str());
    const bool ok = runExe(L"--ui-scale=" + std::to_wstring(scale) +
        L" --dialog-dump=\"" + file + L"\"") && parseDump(file, out);
    _wremove(file.c_str());
    return ok;
}

void checkDialogLayout(const std::vector<UiCtl>& ui, double s,
        std::vector<DlgSize>& base, const char* where) {
    char what[300];
    for (const char* tag : { "specs", "diag", "drv" }) {
        const std::string client = std::string(tag) + "-client";
        const UiCtl* cl = nullptr;
        for (const UiCtl& c : ui)
            if (c.kind == "metric" && c.text == client) cl = &c;
        std::snprintf(what, sizeof what,
            "dialogs %s: the %s dialog opened and reported its client size", where, tag);
        check(cl != nullptr, what);
        if (!cl) continue;

        std::vector<const UiCtl*> kids;
        for (const UiCtl& c : ui)
            if (c.kind == "child" && c.page == tag) kids.push_back(&c);

        // 1. The dialog itself grew with the UI. The design client comes from
        // the 100% run, so this catches a whole dialog left at design pixels.
        DlgSize* d = nullptr;
        for (DlgSize& b : base)
            if (b.tag == tag) d = &b;
        if (!d) { base.push_back(DlgSize{ tag, cl->w, cl->h }); d = &base.back(); }
        const int wantW = scaled(d->w, s), wantH = scaled(d->h, s);
        std::snprintf(what, sizeof what,
            "dialogs %s: the %s dialog client is %dx%d (design %dx%d)", where, tag,
            cl->w, cl->h, d->w, d->h);
        check((cl->w > wantW ? cl->w - wantW : wantW - cl->w) <= 2 &&
              (cl->h > wantH ? cl->h - wantH : wantH - cl->h) <= 2, what);
        if (cl->w != wantW || cl->h != wantH)
            std::printf("       got %dx%d; want %dx%d\n", cl->w, cl->h, wantW, wantH);

        // 2. Nothing hangs off the client: the defect this check was written for.
        const UiCtl* worst = nullptr;
        for (const UiCtl* c : kids)
            if (c->x < 0 || c->y < 0 || c->x + c->w > cl->w || c->y + c->h > cl->h)
                if (!worst) worst = c;
        std::snprintf(what, sizeof what,
            "dialogs %s: every %s control is inside the client", where, tag);
        check(worst == nullptr, what);
        if (worst) std::printf("       '%s' at %d,%d %dx%d vs client %dx%d\n",
            worst->text.c_str(), worst->x, worst->y, worst->w, worst->h, cl->w, cl->h);

        // 3. No two controls on a dialog share a pixel either.
        const UiCtl *a = nullptr, *b = nullptr;
        for (size_t i = 0; i < kids.size() && !a; ++i)
            for (size_t j = i + 1; j < kids.size(); ++j) {
                const UiCtl* p = kids[i];
                const UiCtl* q = kids[j];
                if (p->x < q->x + q->w && q->x < p->x + p->w &&
                    p->y < q->y + q->h && q->y < p->y + p->h) { a = p; b = q; break; }
            }
        std::snprintf(what, sizeof what, "dialogs %s: no two %s controls overlap", where, tag);
        check(a == nullptr, what);
        if (a) std::printf("       '%s' (%d,%d %dx%d) overlaps '%s' (%d,%d %dx%d)\n",
            a->text.c_str(), a->x, a->y, a->w, a->h,
            b->text.c_str(), b->x, b->y, b->w, b->h);

        // 4. Same two text sizes as the pages: 15 px gold headers, 13 px body.
        // Owner-drawn buttons carry no font, so only statics and edits are read.
        const UiCtl* wrong = nullptr;
        int got = 0, want = 0;
        for (const UiCtl* c : kids) {
            if (c->cls != "Static" && c->cls != "Edit") continue;
            const bool head = c->text.rfind("AUDIO DRIVER", 0) == 0 ||
                c->text.rfind("VIDEO DRIVER", 0) == 0;
            const int design = (int)(c->font / s + 0.5);
            if (design != (head ? 15 : 13) && !wrong) { wrong = c; got = design; want = head ? 15 : 13; }
        }
        std::snprintf(what, sizeof what,
            "dialogs %s: %s text is 15 px headers and 13 px body", where, tag);
        check(wrong == nullptr, what);
        if (wrong) std::printf("       '%s' is %d px; want %d\n",
            wrong->text.c_str(), got, want);
    }
}

// ---- chrome: nav, preview, status bar, gear -------------------------------
// Everything not owned by a page was tagged "chrome" and no check looked at it,
// so a nav button could drift into the preview or the status bar off the bottom
// of the window and nothing failed. Hidden controls are skipped: the dropdown
// popups sit at their creation rect until opened, and the Windows-mute note
// exists only when a status carries one - neither is on screen.
void checkChrome(const std::vector<UiCtl>& ui, double s, const char* tag) {
    (void)s;
    const UiCtl* client = findCtl(ui, "metric", "client");
    std::vector<const UiCtl*> v;
    for (const UiCtl& c : ui)
        if (c.kind == "child" && c.page == "chrome" && c.visible) v.push_back(&c);
    if (!client || v.empty()) return;
    const std::string base = std::string(tag) + ": ";

    // 1. Every chrome control is inside the client. The status bar used to hang
    // 7 px below it and 14 px past its right edge, because the window was
    // created at the design size instead of the design client plus frame.
    const UiCtl* out = nullptr;
    for (const UiCtl* c : v)
        if (c->x < 0 || c->y < 0 || c->x + c->w > client->w || c->y + c->h > client->h) {
            out = c;
            break;
        }
    std::string what = out
        ? base + "chrome control '" + out->text.substr(0, 28) + "' at " +
            std::to_string(out->x) + "," + std::to_string(out->y) + " " +
            std::to_string(out->w) + "x" + std::to_string(out->h) +
            " is outside the client " + std::to_string(client->w) + "x" +
            std::to_string(client->h)
        : base + "every chrome control is inside the client (" +
            std::to_string(v.size()) + " controls)";
    check(!out, what.c_str());

    // 2. No two visible chrome controls share pixels.
    const UiCtl* oa = nullptr; const UiCtl* ob = nullptr;
    for (size_t i = 0; i < v.size() && !oa; ++i)
        for (size_t j = i + 1; j < v.size(); ++j) {
            const UiCtl& a = *v[i]; const UiCtl& b = *v[j];
            if (a.x < b.x + b.w && b.x < a.x + a.w &&
                a.y < b.y + b.h && b.y < a.y + a.h) { oa = &a; ob = &b; break; }
        }
    std::string over = base + "no two chrome controls overlap";
    if (oa)
        over = base + "chrome '" + oa->text.substr(0, 24) + "' (" +
            std::to_string(oa->x) + "," + std::to_string(oa->y) + " " +
            std::to_string(oa->w) + "x" + std::to_string(oa->h) + ") overlaps '" +
            ob->text.substr(0, 24) + "' (" + std::to_string(ob->x) + "," +
            std::to_string(ob->y) + " " + std::to_string(ob->w) + "x" +
            std::to_string(ob->h) + ")";
    check(!oa, over.c_str());
}

// Per-page geometry comes from the dump's own `page` rows: the builder states
// the grid it used (`x` or `x:width`, in design px), the box the page has to
// fill, and the height its controls actually use. Nothing here duplicates those
// numbers - a column that moves in the app moves in the check.
struct PageSpec {
    std::string tag;
    std::vector<std::pair<int, int>> cols; // design x, design width (0 = any)
    int areaX = 0, areaY = 0, areaW = 0, areaH = 0, contentH = 0;
};

void checkPageLayout(const std::vector<UiCtl>& ui, double s, const char* tag) {
    // Floor, not equality: the pages hold different amounts (the camera carries
    // the whole effect stack), so each has to *use* most of its column rather
    // than end in mid-air - a page that stopped at half height used to pass
    // every other check.
    const int kMinFillPct = 70;
    for (const UiCtl& row : ui) {
        if (row.kind != "page") continue;
        PageSpec p;
        p.tag = row.page;
        p.areaX = row.x; p.areaY = row.y; p.areaW = row.w;
        p.areaH = row.h; p.contentH = row.font;
        for (size_t i = 0; i < row.text.size();) {
            const size_t comma = row.text.find(',', i);
            const std::string item = row.text.substr(i,
                comma == std::string::npos ? std::string::npos : comma - i);
            const size_t colon = item.find(':');
            p.cols.push_back({ std::atoi(item.c_str()),
                colon == std::string::npos ? 0 : std::atoi(item.c_str() + colon + 1) });
            if (comma == std::string::npos) break;
            i = comma + 1;
        }

        std::vector<const UiCtl*> v;
        // child rows only: a named row is the same window under a stable name
        // (the meter has both), which would otherwise overlap itself.
        for (const UiCtl& c : ui)
            if (c.page == p.tag && c.kind == "child") v.push_back(&c);
        if (v.empty()) continue;
        const std::string base = std::string(tag) + ": ";

        // 1. Every control of the page starts on one of the declared columns.
        const UiCtl* off = nullptr;
        for (const UiCtl* c : v) {
            bool on = false;
            for (const auto& col : p.cols) if (designX(*c, s) == col.first) on = true;
            if (!on) { off = c; break; }
        }
        std::string what = off
            ? base + ctlName(*off) + " starts at design x=" + std::to_string(designX(*off, s)) +
                ", off the " + p.tag + " grid"
            : base + "every " + p.tag + " control starts on a page column (" +
                std::to_string(v.size()) + " controls)";
        check(!off, what.c_str());

        // 2. A column the builder gave a fixed width keeps it.
        const UiCtl* badW = nullptr;
        for (const UiCtl* c : v) {
            for (const auto& col : p.cols) {
                if (col.second && designX(*c, s) == col.first && designW(*c, s) != col.second) {
                    badW = c;
                    break;
                }
            }
            if (badW) break;
        }
        std::string wide = badW
            ? base + ctlName(*badW) + " at design x=" + std::to_string(designX(*badW, s)) +
                " is " + std::to_string(designW(*badW, s)) + " wide, not the " + p.tag +
                " column width"
            : base + p.tag + " fixed-width columns keep their width";
        check(!badW, wide.c_str());

        // 3. No two controls of a page may share pixels.
        const UiCtl* oa = nullptr; const UiCtl* ob = nullptr;
        for (size_t i = 0; i < v.size() && !oa; ++i)
            for (size_t j = i + 1; j < v.size(); ++j) {
                const UiCtl& a = *v[i]; const UiCtl& b = *v[j];
                if (a.x < b.x + b.w && b.x < a.x + a.w &&
                    a.y < b.y + b.h && b.y < a.y + a.h) { oa = &a; ob = &b; break; }
            }
        std::string over = base + "no two " + p.tag + " controls overlap";
        if (oa)
            over = base + ctlName(*oa) + " (" + std::to_string(oa->x) + "," +
                std::to_string(oa->y) + " " + std::to_string(oa->w) + "x" +
                std::to_string(oa->h) + ") overlaps " + ctlName(*ob) + " (" +
                std::to_string(ob->x) + "," + std::to_string(ob->y) + " " +
                std::to_string(ob->w) + "x" + std::to_string(ob->h) + ") on the " + p.tag +
                " page";
        check(!oa, over.c_str());

        // 4. The page fills its column: no large hole above the status bar. The
        // page row carries the box (h) and the content height (font), both in
        // pixels, so the fill is a division rather than a guess - and a page
        // whose rows stop early fails instead of needing someone to notice it.
        const int pct = p.areaH > 0 ? (p.contentH * 100) / p.areaH : 0;
        std::string fill = base + p.tag + " fills " + std::to_string(pct) +
            "% of its column (at least " + std::to_string(kMinFillPct) + "%)";
        check(pct >= kMinFillPct && p.contentH <= p.areaH, fill.c_str());
    }
}

// One control: rect (and font when fontDesign != 0) must equal design x scale.
void checkCtl(const std::vector<UiCtl>& v, const char* kind, const char* text,
              int dx, int dy, int dw, int dh, int fontDesign, double s, const char* what) {
    const UiCtl* c = findCtl(v, kind, text);
    const bool ok = c && c->x == scaled(dx, s) && c->y == scaled(dy, s) &&
        c->w == scaled(dw, s) && c->h == scaled(dh, s) &&
        (fontDesign == 0 || c->font == scaled(fontDesign, s));
    if (!ok && c) {
        std::printf("       got %d,%d %dx%d font %d; want %d,%d %dx%d font %d\n",
            c->x, c->y, c->w, c->h, c->font, scaled(dx, s), scaled(dy, s),
            scaled(dw, s), scaled(dh, s), fontDesign ? scaled(fontDesign, s) : 0);
    } else if (!ok) {
        std::printf("       control '%s' (%s) is not in the dump\n", text, kind);
    }
    check(ok, what);
}

} // namespace

int main() {
    // ---- audio: rumble/echo/studio-voice chain ------------------------------
    {
        gtx::AudioConfig ac;
        ac.noiseStrength = 0.8f;
        ac.echoRemoval = true;
        ac.studioVoice = "bright";
        ac.sampleRate = 48000;
        gtx::AudioProcessor ap(ac);

        std::vector<float> buf(480);
        for (size_t i = 0; i < buf.size(); ++i)
            buf[i] = 0.4f * std::sin(6.2831853f * 440.0f * (float)i / 48000.0f);

        bool finite = true, inRange = true;
        for (int block = 0; block < 8; ++block) {
            std::vector<float> out = ap.process(buf.data(), buf.size());
            if (out.size() != buf.size()) finite = false;
            for (float s : out) {
                if (!std::isfinite(s)) finite = false;
                if (s < -8.0f || s > 8.0f) inRange = false;
            }
        }
        check(finite, "audio: 8 blocks processed, same length, all finite");
        check(inRange, "audio: output stays in a sane amplitude range");

        gtx::StudioPreset p = gtx::studioPresetFor("warm");
        check(p.presenceDb != 0.0 || p.bassDb != 0.0 || p.airDb != 0.0,
              "audio: studio preset 'warm' resolved to non-neutral values");

        gtx::Biquad bq;
        bq.setHighpass(80.0, 48000.0);
        float y = 0.f;
        for (int i = 0; i < 256; ++i) y = bq.process(0.1f);
        check(std::isfinite(y), "audio: biquad stable on DC input");
    }

    // ---- video: 1280x720 synthetic frame through blur + filters ------------
    {
        gtx::Image frame;
        frame.w = 1280;
        frame.h = 720;
        frame.px.resize((size_t)frame.w * frame.h * 3);
        for (int y = 0; y < frame.h; ++y) {
            for (int x = 0; x < frame.w; ++x) {
                uint8_t* p = frame.at(x, y);
                p[0] = (uint8_t)(x * 255 / (frame.w - 1));
                p[1] = (uint8_t)(y * 255 / (frame.h - 1));
                p[2] = 96;
            }
        }

        gtx::VideoConfig vc;
        vc.width = frame.w;
        vc.height = frame.h;
        vc.backgroundMode = "blur";
        vc.blurRadius = 7;
        vc.colorFilter = "warm";
        vc.filterStrength = 0.6f;
        gtx::VideoProcessor vp(vc);

        gtx::Image out = vp.process(frame);
        check(out.w == frame.w && out.h == frame.h,
              "video: blur+filter keeps frame size at 1280x720");
        check(out.px.size() == (size_t)out.w * out.h * 3,
              "video: output RGB24 buffer fully populated");

        gtx::Image scaled = gtx::resizeBilinear(frame, 640, 360);
        check(scaled.w == 640 && scaled.h == 360, "video: bilinear resize to 640x360");

        gtx::Image blurred = gtx::boxBlur(frame, 5);
        check(blurred.w == frame.w && blurred.h == frame.h, "video: standalone box blur");

        gtx::RectI r = gtx::wmRectFor(frame.w, frame.h, vc);
        check(r.w == 0, "video: watermark rect empty when no watermark image set");

        // Corner placement: a new mark starts in the lower-right, flush to
        // the edges, and the same helper mirrors it into the other corners.
        // 320x90 = a wide wordmark, the shape that exposes aspect mistakes.
        gtx::Image mark;
        mark.w = 320;
        mark.h = 90;
        mark.px.assign((size_t)mark.w * mark.h * 3, 200);
        vc.watermark = mark;
        // The margin is 3% of the frame width (38.4 px at 1280): the rect is
        // built from whole pixels, so allow the one-pixel truncation.
        const float margin = 0.03f * frame.w;
        gtx::wmCornerFractions(mark, vc.wmScale, 3, frame.w, frame.h, 0.03f, &vc.wmX, &vc.wmY);
        gtx::RectI br = gtx::wmRectFor(frame.w, frame.h, vc);
        check(br.w > 0 && std::fabs((br.x + br.w) - (frame.w - margin)) <= 1.f,
              "video: default watermark sits flush to the right edge");
        check(std::fabs((br.y + br.h) - (frame.h - margin)) <= 1.f,
              "video: default watermark sits flush to the bottom edge");
        check(br.x >= 0 && br.y >= 0 && br.x + br.w <= frame.w && br.y + br.h <= frame.h,
              "video: default watermark stays fully on-frame");
        gtx::wmCornerFractions(mark, vc.wmScale, 0, frame.w, frame.h, 0.03f, &vc.wmX, &vc.wmY);
        gtx::RectI tlc = gtx::wmRectFor(frame.w, frame.h, vc);
        check(std::fabs(tlc.x - margin) <= 1.f && std::fabs(tlc.y - margin) <= 1.f,
              "video: top-left placement mirrors the lower right");
        check(tlc.w == br.w && tlc.h == br.h,
              "video: corner placement keeps the mark's size and aspect");

        // Text overlay: sized by height (a longer string gets wider, not
        // taller), its own lower-left default, and it draws with no image mark.
        gtx::Image text;
        text.w = 400;
        text.h = 100;
        text.px.assign((size_t)text.w * text.h * 3, 255);
        vc.watermark = gtx::Image{};
        vc.wmText = text;
        gtx::wmTextCornerFractions(text, vc.wmTextHeight, 2, frame.w, frame.h, 0.03f,
                                   &vc.wmTextX, &vc.wmTextY);
        gtx::RectI tr = gtx::wmTextRectFor(frame.w, frame.h, vc);
        check(tr.w > 0 && tr.h > 0,
              "video: text watermark has a rect with no image mark set");
        check(std::fabs(tr.x - margin) <= 1.f,
              "video: text default sits flush to the left edge");
        check(std::fabs((tr.y + tr.h) - (frame.h - margin)) <= 1.f,
              "video: text default sits flush to the bottom edge");
        check(tr.h == (int)(frame.h * vc.wmTextHeight),
              "video: text height follows the frame-height fraction");
        gtx::Image longText = text;
        longText.w = 800;
        longText.px.assign((size_t)longText.w * longText.h * 3, 255);
        vc.wmText = longText;
        gtx::RectI lr = gtx::wmTextRectFor(frame.w, frame.h, vc);
        check(lr.h == tr.h && lr.w == tr.w * 2,
              "video: a longer string gets wider, not taller");
        gtx::VideoProcessor vpt(vc);
        gtx::Image outText = vpt.process(frame);
        check(outText.w == frame.w && outText.h == frame.h,
              "video: text-only overlay still returns the full frame");
        check(outText.at(lr.x + lr.w / 2, lr.y + lr.h / 2)[0] > 200,
              "video: text overlay is composited into the frame");
    }

    // ---- media io: BMP + WAV round trips -----------------------------------
    {
        gtx::Image img;
        img.w = 64;
        img.h = 48;
        img.px.resize((size_t)img.w * img.h * 3);
        for (int y = 0; y < img.h; ++y)
            for (int x = 0; x < img.w; ++x) {
                uint8_t* p = img.at(x, y);
                p[0] = (uint8_t)(x * 4);
                p[1] = (uint8_t)(y * 5);
                p[2] = (uint8_t)(x + y);
            }

        const char* bmpPath = "gtx_smoke_tmp.bmp";
        check(gtx::saveBmp(bmpPath, img), "media: saveBmp wrote the frame");
        gtx::Image back = gtx::loadBmp(bmpPath);
        bool sameDims = back.w == img.w && back.h == img.h;
        check(sameDims, "media: loadBmp read back 64x48");
        bool samePx = sameDims && back.px.size() == img.px.size();
        if (samePx)
            for (size_t i = 0; i < img.px.size(); ++i)
                if (back.px[i] != img.px[i]) { samePx = false; break; }
        check(samePx, "media: BMP pixels survive the round trip");
        std::remove(bmpPath);

        const char* wavPath = "gtx_smoke_tmp.wav";
        std::vector<float> tone(4800);
        for (size_t i = 0; i < tone.size(); ++i)
            tone[i] = 0.25f * std::sin(6.2831853f * 220.0f * (float)i / 48000.0f);
        check(gtx::saveWavMono(wavPath, tone.data(), tone.size(), 48000),
              "media: saveWavMono wrote 100ms of 48kHz audio");
        gtx::WavData wd = gtx::loadWavMono(wavPath);
        check(wd.ok && wd.sampleRate == 48000 && wd.samples.size() == tone.size(),
              "media: WAV round trip keeps rate and sample count");
        std::remove(wavPath);
    }

    // ---- UI layout: geometry at forced scales ------------------------------
    // 100% proves the identity path, 150% and 200% prove the scale math. Each
    // number below is the design literal from the control's builder.
    for (double s : { 1.0, 1.5, 2.0 }) {
        const int pct = (int)(s * 100 + 0.5);
        std::printf("\n-- layout at %d%% --\n", pct);
        if (!layoutAppPresent()) { // gtx_smoke can be built without the GUI
            std::printf("[skip] layout: GTXBroadcast.exe is not next to gtx_smoke\n");
            break;
        }
        std::vector<UiCtl> ui;
        char what[220];
        std::snprintf(what, sizeof what, "layout %d%%: the app built its UI and dumped it", pct);
        const bool ran = dumpLayoutAt(s, ui);
        check(ran, what);
        if (!ran) continue;

        // The design box is the client: 1120x680 of layout, with the frame on
        // top of it, and the minimum tracking size equal to that window.
        const UiCtl* frame = findCtl(ui, "named", "outer");
        const UiCtl* client = findCtl(ui, "metric", "client");
        std::snprintf(what, sizeof what,
            "layout %d%%: the client is the %dx%d design box", pct,
            scaled(1120, s), scaled(680, s));
        check(client && client->w == scaled(1120, s) && client->h == scaled(680, s), what);
        if (client && (client->w != scaled(1120, s) || client->h != scaled(680, s)))
            std::printf("       got %dx%d; want %dx%d\n", client->w, client->h,
                scaled(1120, s), scaled(680, s));

        std::snprintf(what, sizeof what,
            "layout %d%%: the window is the client plus its frame", pct);
        check(frame && client && frame->w > client->w && frame->h > client->h, what);

        std::snprintf(what, sizeof what,
            "layout %d%%: title at 12,8 is 600x26 with a 15 px font", pct);
        checkCtl(ui, "child", "ZANPHAR'S GTX BROADCASTER", 12, 8, 600, 26, 15, s, what);

        std::snprintf(what, sizeof what, "layout %d%%: Microphone tab is 200x30 at 12,90", pct);
        checkCtl(ui, "child", "Microphone", 12, 90, 200, 30, 0, s, what);

        std::snprintf(what, sizeof what,
            "layout %d%%: Interface size row is 272x18 at 232,158 with 13 px text", pct);
        checkCtl(ui, "child", "Interface size (applies on restart)", 232, 158, 272, 18, 13, s, what);

        std::snprintf(what, sizeof what, "layout %d%%: settings gear is 32x32 at 1060,10", pct);
        checkCtl(ui, "named", "gear", 1060, 10, 32, 32, 0, s, what);

        std::snprintf(what, sizeof what, "layout %d%%: preview is 560x470 at 232,90", pct);
        checkCtl(ui, "named", "preview", 232, 90, 560, 470, 0, s, what);

        std::snprintf(what, sizeof what,
            "layout %d%%: status line is 1096x32 at 12,584 with a 16 px font", pct);
        checkCtl(ui, "named", "status", 12, 584, 1096, 32, 16, s, what);

        const UiCtl* meter = findCtl(ui, "named", "meter");
        std::snprintf(what, sizeof what, "layout %d%%: level meter host is 280x16", pct);
        check(meter && meter->w == scaled(280, s) && meter->h == scaled(16, s), what);

        // Metrics the child-rect pass cannot touch: these are the literals that
        // clipped at 200% before (22 px rows under a 30 px face).
        const UiCtl* rowH = findCtl(ui, "metric", "combo-row-height");
        std::snprintf(what, sizeof what,
            "layout %d%%: dropdown row height is %d (design 22)", pct, scaled(22, s));
        check(rowH && rowH->w == scaled(22, s), what);
        if (rowH && rowH->w != scaled(22, s))
            std::printf("       got %d; want %d\n", rowH->w, scaled(22, s));

        const UiCtl* track = findCtl(ui, "metric", "min-track");
        std::snprintf(what, sizeof what,
            "layout %d%%: minimum tracking size is the design window", pct);
        check(track && frame && track->w == frame->w && track->h == frame->h, what);
        if (track && frame && (track->w != frame->w || track->h != frame->h))
            std::printf("       got %dx%d; want %dx%d (the window)\n", track->w, track->h,
                frame->w, frame->h);

        // The pages as a grid: columns, half-column widths, and no overlap.
        char tag[40];
        std::snprintf(tag, sizeof tag, "layout %d%%", pct);
        checkPageLayout(ui, s, tag);
        checkChrome(ui, s, tag);
    }

    // ---- the three popups --------------------------------------------------
    // Same forced scales, but the dialogs: they must grow with the UI, keep
    // every control inside the client, not overlap, and use the page text sizes.
    if (layoutAppPresent()) {
        std::printf("\n-- dialogs (specs, diagnostics, drivers) --\n");
        std::vector<DlgSize> base;
        for (double s : { 1.0, 1.5, 2.0 }) {
            const int pct = (int)(s * 100 + 0.5);
            char where[16];
            std::snprintf(where, sizeof where, "%d%%", pct);
            std::vector<UiCtl> ui;
            char what[220];
            std::snprintf(what, sizeof what,
                "dialogs %d%%: the app opened all three and dumped them", pct);
            const bool ran = dumpDialogsAt(s, ui);
            check(ran, what);
            if (!ran) continue;
            checkDialogLayout(ui, s, base, where);
        }
    }

    // ---- UI layout: the WM_DPICHANGED path --------------------------------
    // The dump run is handed a list of DPIs: it sends WM_DPICHANGED for each and
    // dumps again, so the per-monitor rescale has to satisfy the same geometry
    // and font checks a real monitor move would. A handler that ignored the
    // message, kept the old fonts or forgot to reset the reflow baseline fails
    // here instead of needing somebody to post the message by hand.
    if (layoutAppPresent()) {
        const std::vector<int> dpis{ 96, 144, 192 };
        std::printf("\n-- layout across a DPI move --\n");
        std::vector<std::vector<UiCtl>> steps;
        char what[240];
        const bool ran = dumpDpiSteps(dpis, steps);
        check(ran, "dpi move: the app rescaled and dumped a layout for every step");
        for (size_t i = 0; ran && i < dpis.size(); ++i) {
            const int dpi = dpis[i];
            const std::vector<UiCtl>& ui = steps[i];

            std::snprintf(what, sizeof what,
                "dpi move %d: WM_DPICHANGED reached the rescale path", dpi);
            const UiCtl* applied = findCtl(ui, "metric", "dpi-applied");
            check(applied && applied->w == dpi, what);

            const UiCtl* scale = findCtl(ui, "metric", "ui-scale");
            const UiCtl* mon = findCtl(ui, "metric", "monitor");
            const UiCtl* work = findCtl(ui, "metric", "work-area");
            std::snprintf(what, sizeof what,
                "dpi move %d: the dump states its scale, monitor and work area", dpi);
            const bool stated = scale && mon && work && mon->w > 0 && mon->h > 0 && work->w > 0;
            check(stated, what);
            if (!stated) continue;

            // The rule, applied to the monitor numbers the dump reported: the
            // scale the app chose has to be the one those numbers ask for.
            const double s = expectedScaleForDpi(dpi, mon->h, work->w, work->h);
            const int wantPct = (int)(s * 100.0 + 0.5);
            std::snprintf(what, sizeof what,
                "dpi move %d: scale is %d%% (dpi %d on a %dx%d panel)", dpi, wantPct,
                dpi, mon->w, mon->h);
            check(scale->w == wantPct, what);
            if (scale->w != wantPct)
                std::printf("       got %d%%; want %d%%\n", scale->w, wantPct);

            const UiCtl* frame = findCtl(ui, "named", "outer");
            const UiCtl* box = findCtl(ui, "metric", "client");
            std::snprintf(what, sizeof what,
                "dpi move %d: the client is the %dx%d design box", dpi,
                scaled(1120, s), scaled(680, s));
            check(box && box->w == scaled(1120, s) && box->h == scaled(680, s), what);
            if (box && (box->w != scaled(1120, s) || box->h != scaled(680, s)))
                std::printf("       got %dx%d; want %dx%d\n", box->w, box->h,
                    scaled(1120, s), scaled(680, s));

            std::snprintf(what, sizeof what,
                "dpi move %d: title is 600x26 with a %d px font", dpi, scaled(15, s));
            checkCtl(ui, "child", "ZANPHAR'S GTX BROADCASTER", 12, 8, 600, 26, 15, s, what);

            std::snprintf(what, sizeof what,
                "dpi move %d: Microphone tab is 200x30 at 12,90", dpi);
            checkCtl(ui, "child", "Microphone", 12, 90, 200, 30, 0, s, what);

            std::snprintf(what, sizeof what,
                "dpi move %d: preview is 560x470 at 232,90", dpi);
            checkCtl(ui, "named", "preview", 232, 90, 560, 470, 0, s, what);

            // A moved window reflows the status against the client area
            // (layoutWindow: client - 24), which is a frame width narrower than
            // the design literal the startup check uses, so it is checked
            // against the dumped client, not against 1096 x scale.
            const UiCtl* client = findCtl(ui, "metric", "client");
            const UiCtl* status = findCtl(ui, "named", "status");
            const int wantW = client ? client->w - scaled(24, s) : -1;
            std::snprintf(what, sizeof what,
                "dpi move %d: status line at 12,584 spans the client minus 24 with a %d px font",
                dpi, scaled(16, s));
            const bool statusOk = status && client && status->x == scaled(12, s) &&
                status->y == scaled(584, s) && status->h == scaled(32, s) &&
                status->font == scaled(16, s) && status->w == wantW;
            check(statusOk, what);
            if (!statusOk && status)
                std::printf("       got %d,%d %dx%d font %d; want %d,%d %dx%d font %d\n",
                    status->x, status->y, status->w, status->h, status->font,
                    scaled(12, s), scaled(584, s), wantW, scaled(32, s), scaled(16, s));

            const UiCtl* rowH = findCtl(ui, "metric", "combo-row-height");
            std::snprintf(what, sizeof what,
                "dpi move %d: dropdown row height is %d (design 22)", dpi, scaled(22, s));
            check(rowH && rowH->w == scaled(22, s), what);

            const UiCtl* track = findCtl(ui, "metric", "min-track");
            std::snprintf(what, sizeof what,
                "dpi move %d: minimum tracking size is the design window", dpi);
            check(track && frame && track->w == frame->w && track->h == frame->h, what);
            if (track && frame && (track->w != frame->w || track->h != frame->h))
                std::printf("       got %dx%d; want %dx%d (the window)\n", track->w,
                    track->h, frame->w, frame->h);

            // The rescale has to keep the pages on their grid too.
            char tag[40];
            std::snprintf(tag, sizeof tag, "dpi move %d", dpi);
            checkPageLayout(ui, s, tag);
            checkChrome(ui, s, tag);
        }
    } else {
        std::printf("[skip] dpi move: GTXBroadcast.exe is not next to gtx_smoke\n");
    }

    if (g_failures == 0) {
        std::printf("\nSMOKE PASS: audio, video and media chains all healthy\n");
        return 0;
    }
    std::printf("\nSMOKE FAIL: %d check(s) failed\n", g_failures);
    return 1;
}
