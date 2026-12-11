// Zanphar's GTX Broadcaster - NVIDIA Broadcast-style Win32 UI (C++17, no Python).
// Mirrors Broadcast 1.4/2.x: top header + left device tabs (Microphone /
// Speakers / Camera), per-page source dropdown, effect rows with toggle +
// strength slider, mic test meter, large camera preview, GPU meter.
// Palette (per user): black bg, gold headers/accents, yellow active,
// red = error, green = healthy.
#define UNICODE
#define _UNICODE
#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <dbghelp.h> // MiniDumpWriteDump (crash handler: one local .dmp per fatal exception)
#include <mmsystem.h>
#include <commdlg.h> // GetOpenFileName (background / watermark image pick)
#include <dbt.h> // WM_DEVICECHANGE / DBT_DEVNODES_CHANGED (audio rescan)
#include <vfw.h>
#include <dshow.h>
#include <qedit.h>   // ISampleGrabber / ISampleGrabberCB
#include <uuids.h>   // MEDIATYPE_Video / MEDIASUBTYPE_RGB24 / FORMAT_VideoInfo
#include <mfapi.h>       // Media Foundation enumeration + source reader
#include <mfidl.h>
#include <mfreadwrite.h>
#include <winsvc.h>    // SCM query: camera preflight (Frame Server state)
#include <cfgmgr32.h>  // CM_*: camera names and hardware IDs from PnP metadata
#include <devpkey.h>   // DEVPKEY_Device_FriendlyName
#include <mmdeviceapi.h>  // WASAPI endpoint enumeration (all mics/speakers)
#include "mic_session.h"  // the mic session state machine (headless-tested)
#include <audioclient.h>   // WASAPI capture client (exact-device mic input)
#include <endpointvolume.h> // IAudioEndpointVolume: is this endpoint muted?
#include <propsys.h>
#include <propidl.h>
#include <functiondiscoverykeys_devpkey.h>
// CLSID_NullRenderer lives in strmiids (linked) but MinGW ships no header decl.
extern "C" const CLSID CLSID_NullRenderer;
// MinGW declares these MMDevice GUIDs but libuuid.a lacks their storage.
extern "C" {
const CLSID CLSID_MMDeviceEnumerator = {0xbcde0395, 0xe52f, 0x467c, {0x8e, 0x3d, 0xc4, 0x57, 0x92, 0x91, 0x69, 0x2e}};
const IID IID_IMMDeviceEnumerator = {0xa95664d2, 0x9614, 0x4f35, {0xa7, 0x46, 0xde, 0x8d, 0xb6, 0x36, 0x17, 0xe6}};
const IID IID_IAudioEndpointVolume = {0x5cdf2c82, 0x841e, 0x4546, {0x97, 0x22, 0x0c, 0xf7, 0x40, 0x78, 0x22, 0x9a}};
}
#include <algorithm>
#include <chrono>
#include <set>
#include <cmath>
#include <cstdio>
#include <exception> // std::set_terminate (crash handler)
#include <functional>
#include <future>
#include <memory>
#include <string>
#include <thread>
#include <atomic>
#include <memory>
#include <mutex>
#include <mutex>
#include <condition_variable>
#include <vector>
#include <shlobj.h>
#include <shellapi.h> // ShellExecuteW / SHELLEXECUTEINFOW (VB-CABLE setup)
#include <cstdarg> // actLog (last-action trail for silent-exit diagnosis)
#include <urlmon.h>   // URLDownloadToFileW (VB-CABLE one-click download)
#include <bcrypt.h>   // SHA-256 of that download before it runs elevated
#include <wincrypt.h> // Authenticode: who signed that download
#include <wintrust.h>
#include <softpub.h>
#include <cwctype>    // towlower for the signer-name compare
#include <iterator>   // std::size for the name buffer
#include <dxgi.h>
#include <wbemidl.h>
#include "gtx/ai_vision.h"
#include "gtx/audio_engine.h"
#include "gtx/video_engine.h"
#include "resource.h" // IDI_APPICON (title bar, taskbar, tray, Explorer)

#pragma comment(lib, "comctl32.lib")

// Official NVIDIA Broadcast dark-theme tokens, read from the shipped app's own
// stylesheet (resources/app.asar > build/static/css/main.*.css :root block).
// bg app #191919, panels #292929/#363636/#424242, text white 90% / #ddd / #acadad,
// titles #e1e1e1, section titles #76b900, accent #76b900, active #5d9300,
// light #84d100, danger text #d90007, slider track #acadad, thumb/track #5d9300.
static constexpr COLORREF COL_BG     = RGB(0x19, 0x19, 0x19); // app background
static constexpr COLORREF COL_PANEL  = RGB(0x29, 0x29, 0x29); // tertiary panel
static constexpr COLORREF COL_CARD   = RGB(0x36, 0x36, 0x36); // cards / inputs
static constexpr COLORREF COL_GOLD   = RGB(118, 185, 0);      // NVIDIA Green accent
static constexpr COLORREF COL_ACTIVE = RGB(0x5d, 0x93, 0x00); // pressed/active green
static constexpr COLORREF COL_YELLOW = RGB(0x84, 0xd1, 0x00); // light highlight
static constexpr COLORREF COL_TEXT   = RGB(0xdd, 0xdd, 0xdd); // secondary text
static constexpr COLORREF COL_BRIGHT = RGB(230, 230, 230);    // primary text (~white 90%)
static constexpr COLORREF COL_DIM    = RGB(0xac, 0xad, 0xad);  // tertiary muted
static constexpr COLORREF COL_TITLE  = RGB(0xe1, 0xe1, 0xe1);
static constexpr COLORREF COL_TRACK  = RGB(0xac, 0xad, 0xad); // slider/track gray
static constexpr COLORREF COL_TICK   = RGB(0x42, 0x42, 0x42);
static constexpr COLORREF COL_RED    = RGB(0xd9, 0x00, 0x07); // danger text
static constexpr COLORREF COL_GREEN  = RGB(118, 185, 0);

static HBRUSH g_bgBrush = nullptr;
static gtx::VideoProcessor* g_video = nullptr;
static gtx::AiVision g_vision; // person segmentation + face tracking (optional models)
static gtx::AudioProcessor* g_audio = nullptr;
static gtx::Image g_frame;
#include "vcam_shm.h"
// Virtual-camera bus: publishes the processed output frame to shared memory
// so the ZanpharVcam DirectShow filter can serve it to OBS / Streamlabs /
// Messenger / browsers as a plain webcam. Published only when the pixels
// change (the filter repeats the last frame at 30fps on its own).
static HANDLE g_vcamMap = nullptr;
static void* g_vcamView = nullptr;
static HANDLE g_vcamMtx = nullptr;
static uint32_t g_vcamSeq = 0;
static bool g_vcamGlobal = false;   // attached to the Frame Server-visible bus
static DWORD g_vcamProbeAt = 0;     // next time to look for the global bus
static void vcamDetachBus() {
    if (g_vcamView) { UnmapViewOfFile(g_vcamView); g_vcamView = nullptr; }
    if (g_vcamMap) { CloseHandle(g_vcamMap); g_vcamMap = nullptr; }
    if (g_vcamMtx) { CloseHandle(g_vcamMtx); g_vcamMtx = nullptr; }
}
static bool vcamAttachBus(const wchar_t* mapName, const wchar_t* mtxName, bool allowCreate) {
    HANDLE m = OpenFileMapping(FILE_MAP_WRITE, FALSE, mapName);
    if (!m && allowCreate)
        m = CreateFileMappingW(INVALID_HANDLE_VALUE, vcam_shm::secAttrs(),
            PAGE_READWRITE, 0, (DWORD)vcam_shm::kMapSize, mapName);
    if (!m) return false;
    void* v = MapViewOfFile(m, FILE_MAP_WRITE, 0, 0, vcam_shm::kMapSize);
    if (!v) { CloseHandle(m); return false; }
    HANDLE mu = CreateMutexW(vcam_shm::secAttrs(), FALSE, mtxName);
    if (!mu) { UnmapViewOfFile(v); CloseHandle(m); return false; }
    g_vcamMap = m; g_vcamView = v; g_vcamMtx = mu;
    return true;
}
static void publishVcamFrame() {
    if (g_frame.empty() || g_frame.w <= 0 || g_frame.h <= 0) return;
    if ((size_t)g_frame.w * g_frame.h * 3 > vcam_shm::kMaxPx) return;
    if (!g_vcamView) {
        // The bus Frame Server reads lives in the global namespace: it hosts
        // the camera in session 0, so a session-local section would never be
        // seen there (the camera would enumerate and stay black). A standard
        // user cannot create global objects, so normally we attach to the one
        // the camera DLL created inside Frame Server; only an elevated run can
        // create it here. Session-local is the DirectShow fallback.
        if (vcamAttachBus(vcam_shm::kMapNameGlobal, vcam_shm::kMutexNameGlobal, true)) {
            g_vcamGlobal = true;
        } else if (vcamAttachBus(vcam_shm::kMapName, vcam_shm::kMutexName, true)) {
            g_vcamGlobal = false;
        } else {
            return;
        }
        g_vcamProbeAt = GetTickCount() + 2000;
    } else if (!g_vcamGlobal && (int)(GetTickCount() - g_vcamProbeAt) >= 0) {
        // Started before any consumer existed, so we are on the session-local
        // bus. Move onto the global one as soon as Frame Server has created it,
        // otherwise the Camera app keeps serving the idle frame forever.
        g_vcamProbeAt = GetTickCount() + 2000;
        HANDLE probe = OpenFileMapping(FILE_MAP_WRITE, FALSE, vcam_shm::kMapNameGlobal);
        if (probe) {
            CloseHandle(probe);
            vcamDetachBus();
            if (vcamAttachBus(vcam_shm::kMapNameGlobal, vcam_shm::kMutexNameGlobal, false)) {
                g_vcamGlobal = true;
            } else if (!vcamAttachBus(vcam_shm::kMapName, vcam_shm::kMutexName, true)) {
                return;
            }
        }
    }
    if (WaitForSingleObject(g_vcamMtx, 10) != WAIT_OBJECT_0) return;
    auto* hdr = (vcam_shm::Header*)g_vcamView;
    hdr->magic = vcam_shm::kMagic; hdr->version = vcam_shm::kVersion;
    hdr->w = g_frame.w; hdr->h = g_frame.h;
    hdr->seq = ++g_vcamSeq; hdr->tick = GetTickCount();
    memcpy((uint8_t*)g_vcamView + sizeof(vcam_shm::Header),
        g_frame.px.data(), (size_t)g_frame.w * g_frame.h * 3);
    ReleaseMutex(g_vcamMtx);
}
// Liveness: the camera DLLs treat a bus frame older than a couple of seconds as
// dead and serve black, but pixels legitimately stop changing on a static
// scene (and while the app is minimized). Refresh the timestamp, no pixel copy.
static void publishVcamTick() {
    if (!g_vcamView || g_frame.empty() || !g_vcamMtx) return;
    if (WaitForSingleObject(g_vcamMtx, 10) != WAIT_OBJECT_0) return;
    auto* hdr = (vcam_shm::Header*)g_vcamView;
    if (hdr->magic == vcam_shm::kMagic && hdr->w > 0 && hdr->h > 0) hdr->tick = GetTickCount();
    ReleaseMutex(g_vcamMtx);
}
static int g_page = 0; // 0=mic 1=speakers 2=camera
static int g_tick = 0;
static bool g_hasError = false;
static float g_level = 0.f;   // mic test meter 0..1
static float g_levelFwd() { return g_level; }
// One explicit session state (mode + feed pause + reopen guard + Windows-mute
// latch) instead of a handful of booleans spread across the button handler,
// the UI timer, the source dropdowns and the tray - which is where the mic
// regressions came from. See src/mic_session.h and tests/mic_session.cpp.
static gtx::MicSession g_sess;

// main regions
static HWND g_preview = nullptr, g_status = nullptr, g_statusNote = nullptr,
    g_gpu = nullptr, g_meter = nullptr;
static HWND g_outCam = nullptr, g_outMic = nullptr, g_outSpk = nullptr; // left-rail output status
static HWND g_centerTitle = nullptr;
// nav
static HWND g_navMic = nullptr, g_navSpk = nullptr, g_navCam = nullptr, g_navSet = nullptr, g_navSpecs = nullptr;
static HWND g_compareHint = nullptr;
static std::vector<HWND> g_micCtrls, g_spkCtrls, g_camCtrls; // page control lists (see showPage)
static HWND g_mainWnd = nullptr;
static HINSTANCE g_inst = nullptr;
static int g_trayBehavior = 0; // 0=taskbar, 1=min->tray, 2=close->tray
static int g_confirmQuit = 1;  // Settings checkbox: confirm before quitting
static HWND g_confirmQuitChk = nullptr;
static bool g_inTray = false;  static constexpr UINT WM_TRAY = WM_APP + 42;
static UINT s_taskbarMsg = 0;  // RegisterWindowMessage("TaskbarCreated")
static bool s_trayBalloonShown = false; // one-time "running in tray" hint
static constexpr UINT WM_RESTOREAPP = WM_APP + 43; // 2nd instance -> 1st: leave tray, show up
  static constexpr UINT ID_TRAY_OPEN = 1001, ID_TRAY_QUIT = 1002;
  static constexpr UINT ID_TRAY_MIC = 1003, ID_TRAY_SPK = 1004, ID_TRAY_CAM = 1005,
      ID_TRAY_SHARE = 1006;
// Per-device master switches, flipped from the tray menu. Default on: the
// app behaves exactly as before until the user disables something.
static bool g_micOn = true, g_spkOn = true, g_camOn = true;
// Camera sharing (prefs v8). The physical webcam takes exactly ONE streaming
// client - the driver refuses a second - so the app holds it only while
// something needs frames and lets it go otherwise; the virtual camera has no
// such limit and serves everybody. g_camReleased = the device is deliberately
// closed right now (set and cleared on the UI thread only).
static bool g_camShareIdle = true;
// Keep mic & camera powered (prefs v12, default on). Letting a device go the
// moment nothing needs it is what lets Windows power it down - the mic LED
// goes out, the webcam takes a second to wake on the next call. With this on
// the mic capture stays open for the whole session and the physical camera is
// held instead of freed, so neither is powered down between calls; off
// restores the release-on-idle behaviour.
static bool g_keepPowered = true;
static bool g_camReleased = false;
static DWORD g_camIdleSince = 0;    // first tick nothing needed the camera
static DWORD g_camLastAcquireAt = 0; // reacquire throttle while another app
                                    // holds the device
// Global mute hotkeys (mic default Ctrl+Alt+F9, speaker Ctrl+Alt+F2,
// both user-configurable in Settings). MOD_* mask + virtual-key code,
// persisted in settings.bin. F9, not the old F3: Ctrl+Alt+F3 is registered
// by another app on this machine, so the default never registered and every
// launch fell back to a different chord.
#define HOT_MIC_ID 1
#define HOT_SPK_ID 2
static UINT g_hotMod = MOD_CONTROL | MOD_ALT;
static UINT g_hotVk = VK_F9;
static UINT g_spkHotMod = MOD_CONTROL | MOD_ALT;
static UINT g_spkHotVk = VK_F2;
// The stored choice vs the chord registered this session. When another app
// owns the stored chord a free neighbour is registered AND stored, so the
// same mute key keeps working every launch instead of drifting each session.
static UINT g_hotWantMod = MOD_CONTROL | MOD_ALT, g_hotWantVk = VK_F9;
static UINT g_spkHotWantMod = MOD_CONTROL | MOD_ALT, g_spkHotWantVk = VK_F2;
static bool g_hotCapture = false;   // Change... armed: next chord wins
static int g_hotTarget = 0;         // capture/commit target: 0=mic, 1=speaker
static HHOOK g_hotHook = nullptr;   // low-level hook, live only while armed
static HWND g_hotHwnd = nullptr;    // main window owning the registration
static HWND g_hotCur = nullptr, g_btnHotChange = nullptr, g_btnHotReset = nullptr;
static HWND g_spkHotCur = nullptr, g_btnSpkHotChange = nullptr, g_btnSpkHotReset = nullptr;
static HWND g_hotLbl = nullptr, g_spkHotLbl = nullptr; // section labels above them
// Tray attention flash: NIF_ICON swapped for ~3s after hiding so the icon
// is easy to find (position-independent: follow the blinking icon).
static HICON g_trayIconMain = nullptr, g_trayIconFlash = nullptr;
static int g_flashLeft = 0;         // icon swaps remaining (timer 2)
  static constexpr UINT ID_GEAR_SETTINGS = 2001, ID_GEAR_SPECS = 2002;
static std::vector<HWND> g_setCtrls;
static HWND g_closeBehav = nullptr, g_btnGpuRestart = nullptr, g_instMode = nullptr;
static HWND g_uiSize = nullptr; // Settings > Interface size (0/100/125/150/200)
static HWND g_btnDrvDlg = nullptr; // opens the audio + video driver dialog
static HWND g_btnFsReset = nullptr; // Settings: restart the Windows camera service
static bool g_fsResetBusy = false;  // elevated restart in flight
static HWND g_btnSpecShow = nullptr; // fixed-width: skipped by the settings stretch pass
static HWND g_btnDiagShow = nullptr;  // diagnostics dialog button (also fixed-width)
static HWND g_setMicChk = nullptr, g_setSpkChk = nullptr, g_setCamChk = nullptr;
static HWND g_setKeepPowerChk = nullptr;
// Start with Windows: the HKCU Run value IS the setting (no settings.bin copy),
// so the checkbox always shows what Windows will actually launch at sign-in.
static HWND g_startWinChk = nullptr;
// Start minimized in the system tray (prefs v14): a launch builds the UI but
// never shows the window - no flash, no taskbar button, no focus stolen from
// whatever the user opened the app for. The tray icon is the way in.
static HWND g_startTrayChk = nullptr;
// On by default: a broadcast tool is meant to sit in the tray, and a launch
// that steals the screen for a window nobody asked to see is the complaint this
// option exists to answer. Unticking it restores the plain visible launch.
static int g_startTray = 1; // 0=window on screen, 1=start hidden in the tray
static void syncDeviceChecks();
static void setCamOn(HWND hw, bool on);
static int g_instanceMode = 0; // 0=single instance, 1=multiple instances
static HANDLE g_instMutex = nullptr;
// mic page
static HWND g_micSrc = nullptr, g_nr = nullptr, g_nrStr = nullptr;
static HWND g_echo = nullptr, g_echoStr = nullptr, g_sv = nullptr, g_svMode = nullptr;
static HWND g_testBtn = nullptr;     // virtual-mic feed control (stop / resume)
static HWND g_micTestBtn = nullptr;  // the test control: the only way a test starts
static HWND g_micProps = nullptr;   // "Windows input: muted / volume 49%"
static HWND g_btnUnmute = nullptr;  // shown only while the endpoint is muted
// speakers page
static HWND g_spkSrc = nullptr; // monitor output for the processed mic
static HWND g_monChk = nullptr; // "hear myself" opt-in for that monitor
// Monitoring the processed mic through the speakers is OFF by default (prefs
// v9). Most people do not want to hear themselves, and pressing Test used to
// play their voice into the room through whatever the Speaker source was.
static bool g_monitorMic = false;
static HWND g_btnCableInstall = nullptr, g_btnRescanSpk = nullptr, g_btnRescanMic = nullptr;
static bool g_audioRescanReq = false; // device node changed: timer re-enumerates
static DWORD g_audioRescanAt = 0;     // last auto-rescan (debounce bursts)
static bool g_camRescanReq = false;  // same, for the camera list
static DWORD g_camRescanAt = 0;
static std::wstring g_audioSig;       // serialized device lists (change detect)
// camera page
static HWND g_camSrc = nullptr, g_camRes = nullptr, g_bgMode = nullptr, g_blurStr = nullptr;
static HWND g_btnCamRetry = nullptr; // re-probe + reopen after a dead camera stack
static HWND g_bgSrc = nullptr, g_af = nullptr, g_dn = nullptr, g_ec = nullptr;
static HWND g_vg = nullptr, g_kl = nullptr, g_klLbl = nullptr, g_klStr = nullptr, g_compare = nullptr;
// Color filter + lens effect (side-by-side pairs with independent strengths).
static HWND g_filterMode = nullptr, g_lensMode = nullptr;
static HWND g_filterStr = nullptr, g_lensStr = nullptr;
static HWND g_resLbl = nullptr, g_bgModeLbl = nullptr;
static HWND g_filterLbl = nullptr, g_lensLbl = nullptr;
static HWND g_filtStrLbl = nullptr, g_lensStrLbl = nullptr;
// Replace-background + watermark images (BMP; loaded via gtx::loadBmp).
static HWND g_wmBtn = nullptr, g_wmClearBtn = nullptr, g_wmOp = nullptr, g_wmSz = nullptr, g_wmSzLbl = nullptr;
static gtx::Image g_bgImage; static std::wstring g_bgPath;
static gtx::Image g_builtinBg[3]; // compiled-in backdrops (no files to lose)
static int g_bgSel = 0;           // 0-2 built-in, 3 custom file, 4 none (blur)
static gtx::Image g_wmImage; static std::wstring g_wmPath;
static float g_wmX = 0.85f, g_wmY = 0.85f; // overlay center, frame fractions
static bool g_wmDrag = false;              // preview drag in progress
static int g_wmDragKind = 0;               // what that drag holds: 1 image, 2 text
static bool g_wmMoved = false;             // ...and it actually moved (click vs drag)
static POINT g_wmDownPt{};                 // press point in preview client pixels
static DWORD g_wmClickAt = 0;              // last click on the mark (double-click reset)
static gtx::RectI g_lastWm;               // image overlay rect (video px) behind g_frame
// Watermark text: the string, its GDI-rendered image (white glyphs + a black
// shadow, alpha from the glyph coverage) and its own spot on the frame. It is
// a second overlay, so text and image work together or one at a time.
static HWND g_wmTextEdit = nullptr;
static std::wstring g_wmText;
static gtx::Image g_wmTextImage;
static constexpr float kWatermarkTextHeight = 0.04f; // text height, frame fraction
static float g_wmTextX = 0.15f, g_wmTextY = 0.90f;   // centre, frame fractions
static gtx::RectI g_lastWmText;            // text rect (video px) behind g_frame
static bool g_wmTextLoading = false;       // startup SetWindowText is not an edit
// Last painted video geometry (preview client coords) for the drag hit-test.
static int g_prevDx = 0, g_prevDy = 0, g_prevDw = 0, g_prevDh = 0;
static int g_prevVw = 0, g_prevVh = 0;
static HWND g_cap = nullptr;  static HWND g_gear = nullptr; // opens Settings
// Client size the window opened at (design size x g_uiScale). layoutWindow()
// measures every later resize against it, so it is real pixels, not design ones.
static int g_designCW = 0, g_designCH = 0;
// The UI is written in 96-DPI design pixels. g_uiScale converts them to real
// pixels once at startup (S), so the layout, the control builders and the
// owner-drawn glyphs keep their tuned geometry and only the unit changes: 1.0
// at 100% on a normal display (nothing moves), 1.5 on a 4K panel running at
// 100% - where Windows has no DPI change to scale for and the design size would
// be a box in the corner with 15 px text - and the display DPI elsewhere.
static float g_uiScale = 1.0f;
static int S(int v) { return (int)(v * g_uiScale + 0.5f); }
// The design box is the *client*: 1120x680 of usable content. The window has to
// be created, minimum-tracked and re-scaled at that plus its frame, or the grid
// sits 26 px and 71 px inside a smaller client - which is exactly what pushed
// the status bar and the Windows-mute note under it outside the client at every
// scale (invisible only because both are drawn from their top-left corner).
static void clientToWindow(LONG* w, LONG* h) {
    RECT r{ 0, 0, *w, *h };
    if (AdjustWindowRectEx(&r, WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, FALSE, 0)) {
        *w = r.right - r.left;
        *h = r.bottom - r.top;
    }
}
// The page column, in design px, declared once: the page's left edge and width,
// the second (half) column, and the right edge a full-width toggle sits on. The
// builders place controls with these and layoutWindow re-anchors by them; they
// used to be two copies of the same three numbers, so a column moved in the
// builder was snapped back to the old x by the first resize or DPI move.
static constexpr int kPageX = 812, kPageW = 280;
static constexpr int kPageCol2 = kPageX + 145;
static constexpr int kPageToggle = kPageX + kPageW - 36;
// Text sizes, decided once for the whole UI: 15 px gold section headers, 13 px
// for all other text - page labels, toggle text, notes and the dialog bodies.
// 13 and not 15 is forced by the camera page: its six toggles only fit above
// the status bar by pairing inside 135 px cells, and at 15 px "Video Noise
// Removal" / "Side-by-side compare" need more than the ~93 px a cell leaves
// beside the pill, while un-pairing them costs 84 px the page does not have.
static constexpr int kHeadSz = 15, kTextSz = 13;
// Settings > Interface size: 0 = automatic (DPI / screen height), otherwise
// 100/125/150/200. Loaded by loadPrefs before chooseUiScale runs, so an
// explicit choice replaces the heuristic on the very first window.
static int g_uiScalePct = 0;
static HMONITOR g_openMonitor = nullptr; // monitor the first window opens on
// Layout check, never a normal run: `--ui-scale=<factor>` forces the scale and
// `--layout-dump=<file>` writes every control's rect and font height, then
// exits before the tray, hotkeys or camera start (see dumpLayout). The smoke
// test runs the real exe through it, so a design-pixel literal that skipped S()
// fails a check instead of needing somebody to inspect a 4K screen.
static float g_uiScaleOverride = 0.0f;
static std::wstring g_layoutDumpPath;
// Layout check for the three popups: `--dialog-dump=<file>` writes their
// geometry and `--dialog-shot=<dir>` writes one BMP per dialog.
static std::wstring g_dialogDumpPath, g_dialogShotDir;
static std::vector<int> g_dpiSteps;      // --dpi-step=96,144: dump once per move
// The grid each page is built on, registered by its builder from the builder's
// own constants (see pageGrid below). The dump prints it so the layout check
// holds the pages to the app's grid instead of carrying a second copy that goes
// stale the first time a column moves.
struct PageCol { int x; int w; }; // w == 0: controls here may be any width
struct PageGrid { const char* tag; int top; std::vector<PageCol> cols; };
static std::vector<PageGrid> g_pageGrids;
static void pageGrid(const char* tag, int top, std::initializer_list<PageCol> cols) {
    g_pageGrids.push_back(PageGrid{ tag, top, std::vector<PageCol>(cols) });
}
static int g_movedToDpi = 0;            // last DPI the WM_DPICHANGED path handled
static HMONITOR g_movedMonitor = nullptr; // monitor that DPI and scale came from
static HWND g_probeComboList = nullptr; // layout check: first dropdown listbox
static void actLog(const wchar_t* fmt, ...);
static void layoutWindow(HWND hw); // defined after all control globals
// Live re-scale when the window lands on a monitor with a different DPI.
static void rescaleForDpi(HWND hw, int dpi, const RECT* suggested);
// Reflow for resize/maximize: left column is fixed, right column anchors
// right (dx), center column stretches (dx/dy), bottom-left status anchors
// bottom (dy). Min track size == the scaled design size, so nothing ever
// shrinks and Y positions from creation stay valid (only X/width/height change).
static void goldComboCloseAll();
// Grow the design-space UI to g_uiScale, once. Every child keeps the design
// rect its builder gave it and this pass converts all of them at once, which is
// why the hundred CreateWindow calls did not have to change.
static BOOL CALLBACK scaleChildProc(HWND c, LPARAM) {
    HWND p = GetParent(c);
    if (!p) return TRUE;
    RECT r{}; GetWindowRect(c, &r);
    MapWindowPoints(HWND_DESKTOP, p, (POINT*)&r, 2);
    SetWindowPos(c, nullptr, S(r.left), S(r.top), S(r.right - r.left),
        S(r.bottom - r.top), SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
    return TRUE;
}
// Scale every descendant of hw. A scaled child's own children are scaled
// relative to it, so nesting (dialog controls) stays proportional.
static void scaleChildren(HWND hw) {
    if (hw && g_uiScale != 1.0f) EnumChildWindows(hw, scaleChildProc, 0);
}
// Dialogs are created in design pixels, so one has to grow as a whole: scale
// its controls, size it from its scaled client, then re-centre it, because its
// design placement was computed for the old size. The main window does not come
// through here: it is created at the scaled size already (a design-size creation
// would be bumped up to its own scaled minimum tracking size and then doubled).
static void scaleDialog(HWND dlg) {
    if (!dlg || g_uiScale == 1.0f) return;
    RECT cr{}; GetClientRect(dlg, &cr);
    RECT wr{}; GetWindowRect(dlg, &wr);
    const int bw = (wr.right - wr.left) - cr.right; // caption + border
    const int bh = (wr.bottom - wr.top) - cr.bottom;
    const int nw = S(cr.right) + bw, nh = S(cr.bottom) + bh;
    scaleChildren(dlg);
    RECT ref{};
    HWND owner = GetWindow(dlg, GW_OWNER);
    if (!owner || !GetWindowRect(owner, &ref))
        SystemParametersInfo(SPI_GETWORKAREA, 0, &ref, 0);
    int x = ref.left + ((ref.right - ref.left) - nw) / 2;
    int y = ref.top + ((ref.bottom - ref.top) - nh) / 2;
    if (x < ref.left) x = ref.left;
    if (y < ref.top) y = ref.top;
    SetWindowPos(dlg, nullptr, x, y, nw, nh, SWP_NOZORDER | SWP_NOACTIVATE);
}
// Claim DPI awareness and decide g_uiScale, once, before the first window:
// Windows caches the process DPI mode when that window is created, so this
// cannot be corrected afterwards. See the comment on g_uiScale for why the app
// scales itself instead of leaving it to the OS.
// DPI of one monitor. shcore's GetDpiForMonitor answers for that monitor; a
// screen DC would answer for the primary display, which is what a docked laptop
// with its 4K panel as a secondary monitor does not want.
static UINT dpiForMonitor(HMONITOR mon) {
    typedef HRESULT (WINAPI *PFN)(HMONITOR, int, UINT*, UINT*);
    if (HMODULE sh = LoadLibraryW(L"shcore.dll")) {
        PFN f = (PFN)GetProcAddress(sh, "GetDpiForMonitor");
        UINT dx = 96, dy = 96;
        const HRESULT hr = f ? f(mon, 0 /* MDT_EFFECTIVE_DPI */, &dx, &dy) : E_FAIL;
        FreeLibrary(sh);
        if (SUCCEEDED(hr) && dx) return dx;
    }
    HDC dc = GetDC(nullptr); // pre-8.1 fallback: primary display's DPI
    UINT d = dc ? (UINT)GetDeviceCaps(dc, LOGPIXELSY) : 96;
    if (dc) ReleaseDC(nullptr, dc);
    return d ? d : 96;
}
// Scale for one monitor: an explicit Settings choice, else its DPI, else (at
// 100% on a big panel) its height, then capped so the window always fits its
// work area. Shared by startup and by WM_DPICHANGED so a move recalculates
// exactly the way a launch would.
static float scaleForMonitor(HMONITOR mon, int dpi) {
    MONITORINFO mi{}; mi.cbSize = sizeof mi;
    if (!GetMonitorInfoW(mon, &mi)) { mi.rcWork = RECT{ 0, 0, 1920, 1080 }; mi.rcMonitor = mi.rcWork; }
    const int monH = mi.rcMonitor.bottom - mi.rcMonitor.top;
    const int workW = mi.rcWork.right - mi.rcWork.left;
    const int workH = mi.rcWork.bottom - mi.rcWork.top;
    const bool chosen = g_uiScalePct >= 100;
    float want = chosen ? g_uiScalePct / 100.0f : dpi / 96.0f;
    if (!chosen) {
        // At 100% on a big panel there is no DPI to follow: use the height
        // (2160 px -> 1.5x) rather than leaving the design size to occupy a
        // quarter of the screen. Only at 100% - a Windows scale the user picked
        // (125%, 150%) is their choice and is taken as-is.
        if (dpi < 110 && monH > 1440) want = monH / 1440.0f;
        if (want < 1.0f) want = 1.0f;
        if (want > 2.0f) want = 2.0f;
        want = (float)(int)(want * 4.0f + 0.5f) / 4.0f; // quarter steps
    }
    // Never larger than the work area: a 1080p laptop at 200% has less room than
    // its DPI asks for. An explicit choice is capped too; the caller logs it.
    float fit = (workW - 32) / 1120.0f;
    if (float fh = (workH - 64) / 680.0f; fh < fit) fit = fh;
    if (fit > 1.0f && want > fit) want = fit;
    return want;
}
static void chooseUiScale() {
    // Per-monitor v2: the window is told when it lands on a monitor with another
    // DPI (WM_DPICHANGED) instead of being pinned to one scale for the session.
    // Fall back one step at a time on systems that predate v2.
    if (HMODULE u32 = LoadLibraryW(L"user32.dll")) {
        typedef BOOL (WINAPI *PFN)(DPI_AWARENESS_CONTEXT);
        if (PFN f = (PFN)GetProcAddress(u32, "SetProcessDpiAwarenessContext")) {
            if (!f((DPI_AWARENESS_CONTEXT)-4))     // PER_MONITOR_AWARE_V2
                if (!f((DPI_AWARENESS_CONTEXT)-3)) // PER_MONITOR_AWARE
                    f((DPI_AWARENESS_CONTEXT)-2);  // SYSTEM_AWARE
        }
        FreeLibrary(u32);
    }
    // The scale belongs to the primary display, because that is where the
    // window opens: it has always appeared there, and following the cursor
    // meant launching it from a shortcut while working on a second screen moved
    // it to a display nobody was looking for it on. A deliberate move to
    // another monitor still rescales (WM_DPICHANGED).
    HMONITOR mon = MonitorFromPoint(POINT{ 0, 0 }, MONITOR_DEFAULTTOPRIMARY);
    g_openMonitor = mon; // WinMain centres the window in this monitor's work area
    MONITORINFO mi{}; mi.cbSize = sizeof mi;
    GetMonitorInfoW(mon, &mi);
    const int dpi = (int)dpiForMonitor(mon);
    const int monW = mi.rcMonitor.right - mi.rcMonitor.left;
    const int monH = mi.rcMonitor.bottom - mi.rcMonitor.top;
    if (g_uiScaleOverride > 0.0f) { // layout check: the value is the whole answer
        g_uiScale = g_uiScaleOverride;
        actLog(L"ui scale: %d%% (forced, dpi %d, monitor %dx%d)",
            (int)(g_uiScale * 100 + 0.5f), dpi, monW, monH);
        return;
    }
    g_uiScale = scaleForMonitor(mon, dpi);
    if (g_uiScalePct >= 100)
        actLog(L"ui scale: %d%% (interface size %d%%, dpi %d, monitor %dx%d)",
            (int)(g_uiScale * 100 + 0.5f), g_uiScalePct, dpi, monW, monH);
    else
        actLog(L"ui scale: %d%% (dpi %d, monitor %dx%d)",
            (int)(g_uiScale * 100 + 0.5f), dpi, monW, monH);
}
// ---- layout check (smoke test only, see g_uiScaleOverride) ----------------
static void putUtf8(FILE* f, const wchar_t* w) {
    char buf[1024];
    int n = w ? WideCharToMultiByte(CP_UTF8, 0, w, -1, buf, sizeof buf, nullptr, nullptr) : 0;
    fputs(n > 0 ? buf : "", f);
}
// kind, class, text, x, y, w, h, font height: tab separated, UTF-8, client
// relative, so the test can compare each field against design x forced scale.
// Which page a control was built for (its builder pushed it onto one of these
// lists). The dump states it so the smoke test can hold each page to its own
// columns and catch a control that drifted off the grid or collapsed into the
// left column without anyone taking a screenshot.
static const std::vector<HWND>* pageCtrls(const char* tag) {
    if (!strcmp(tag, "mic")) return &g_micCtrls;
    if (!strcmp(tag, "spk")) return &g_spkCtrls;
    if (!strcmp(tag, "cam")) return &g_camCtrls;
    if (!strcmp(tag, "set")) return &g_setCtrls;
    return nullptr;
}
static const char* pageOf(HWND c) {
    for (HWND h : g_micCtrls) if (h == c) return "mic";
    for (HWND h : g_spkCtrls) if (h == c) return "spk";
    for (HWND h : g_camCtrls) if (h == c) return "cam";
    for (HWND h : g_setCtrls) if (h == c) return "set";
    return "chrome"; // window chrome: nav, preview, status, popups
}
static void dumpControl(FILE* f, HWND parent, const char* kind, const wchar_t* name,
        HWND c, const char* page = nullptr) {
    RECT r{}; GetWindowRect(c, &r);
    MapWindowPoints(HWND_DESKTOP, parent, (POINT*)&r, 2);
    wchar_t cls[64] = {}, txt[256] = {};
    GetClassNameW(c, cls, 64);
    if (name) wcscpy(txt, name);
    else GetWindowTextW(c, txt, 256);
    for (wchar_t* p = txt; *p; ++p)
        if (*p == L'\t' || *p == L'\r' || *p == L'\n') *p = L' '; // separators
    int fh = 0;
    if (HFONT fnt = (HFONT)SendMessageW(c, WM_GETFONT, 0, 0)) {
        LOGFONTW lf{};
        if (GetObjectW(fnt, sizeof lf, &lf)) fh = lf.lfHeight;
    }
    fputs(kind, f); fputc('\t', f);
    putUtf8(f, cls); fputc('\t', f);
    putUtf8(f, txt); fputc('\t', f);
    // Visible, from the window's own style bit (not IsWindowVisible: the parent
    // is still hidden during a dump run). The chrome check uses it to skip the
    // dropdown popups, which sit at their creation rect until opened.
    fprintf(f, "%ld\t%ld\t%ld\t%ld\t%d\t%s\t%d\n", (long)r.left, (long)r.top,
        (long)(r.right - r.left), (long)(r.bottom - r.top), fh,
        page ? page : pageOf(c), (GetWindowLongA(c, GWL_STYLE) & WS_VISIBLE) ? 1 : 0);
}
static BOOL CALLBACK dumpChildProc(HWND c, LPARAM p) {
    dumpControl((FILE*)p, GetParent(c), "child", nullptr, c); // page tag inside
    return TRUE;
}
static void dumpLayout(HWND hw, const std::wstring& path) {
    FILE* f = _wfopen(path.c_str(), L"wb");
    if (!f) { actLog(L"layout dump: cannot open %ls", path.c_str()); return; }
    RECT cr{}, wr{};
    GetClientRect(hw, &cr);
    GetWindowRect(hw, &wr);
    fprintf(f, "# ui-scale\t%.4f\n# client\t%ld\t%ld\n", g_uiScale,
        (long)cr.right, (long)cr.bottom);
    // The outer frame rides as a named row so the test can check the window
    // itself with the same parser.
    fprintf(f, "named\tWINDOW\touter\t0\t0\t%ld\t%ld\t0\n",
        (long)(wr.right - wr.left), (long)(wr.bottom - wr.top));
    // Untitled controls (preview, meter, gear) are named here: those are the
    // ones a scale regression would leave behind with no text to find them by.
    const struct { const wchar_t* name; HWND h; } named[] = {
        { L"preview", g_preview }, { L"meter", g_meter }, { L"gear", g_gear },
        { L"status", g_status }, { L"statusNote", g_statusNote }, { L"gpu", g_gpu },
        { L"centerTitle", g_centerTitle }, { L"compareHint", g_compareHint },
    };
    for (const auto& n : named)
        if (n.h) dumpControl(f, hw, "named", n.name, n.h);
    // Metrics that are NOT child rects, so the scaling pass cannot normalise
    // them: they are exactly where a missed S() used to hide (a 22 px dropdown
    // row under 30 px text, a design-size minimum window).
    if (g_probeComboList) {
        int rowH = (int)SendMessageW(g_probeComboList, LB_GETITEMHEIGHT, 0, 0);
        fprintf(f, "metric\tCOMBOBOX\tcombo-row-height\t0\t0\t%d\t0\t0\n", rowH);
    }
    MINMAXINFO mmi{};
    SendMessageW(hw, WM_GETMINMAXINFO, 0, (LPARAM)&mmi);
    fprintf(f, "metric\tWINDOW\tclient\t0\t0\t%ld\t%ld\t0\n",
        (long)cr.right, (long)cr.bottom);
    fprintf(f, "metric\tWINDOW\tmin-track\t0\t0\t%ld\t%ld\t0\n",
        (long)mmi.ptMinTrackSize.x, (long)mmi.ptMinTrackSize.y);
    // The scale itself and, after a DPI move, which DPI was handled and the
    // monitor it was measured against: the step dump can then be checked
    // against the rule rather than against this machine by hand.
    fprintf(f, "metric\tWINDOW\tui-scale\t0\t0\t%d\t0\t0\n",
        (int)(g_uiScale * 100 + 0.5f));
    if (g_movedToDpi) {
        fprintf(f, "metric\tWINDOW\tdpi-applied\t0\t0\t%d\t0\t0\n", g_movedToDpi);
        MONITORINFO mi{}; mi.cbSize = sizeof mi;
        if (g_movedMonitor && GetMonitorInfoW(g_movedMonitor, &mi))
            fprintf(f, "metric\tSCREEN\tmonitor\t0\t0\t%ld\t%ld\t0\n"
                "metric\tSCREEN\twork-area\t0\t0\t%ld\t%ld\t0\n",
                (long)(mi.rcMonitor.right - mi.rcMonitor.left),
                (long)(mi.rcMonitor.bottom - mi.rcMonitor.top),
                (long)(mi.rcWork.right - mi.rcWork.left),
                (long)(mi.rcWork.bottom - mi.rcWork.top));
    }
    EnumChildWindows(hw, dumpChildProc, (LPARAM)f);
    // One row per page: the box the page has to fill (its column, from the top
    // of the section down to the status bar), the height its controls actually
    // use, and the columns its builder declared - as `x` or `x:width` pairs, so
    // the widths live here too. h - font is the empty space above the status
    // bar, which is the one thing a column-membership check cannot see.
    {
        int statusTop = S(584);
        if (g_status) {
            RECT sr{}; GetWindowRect(g_status, &sr);
            MapWindowPoints(HWND_DESKTOP, hw, (POINT*)&sr, 2);
            statusTop = (int)sr.top;
        }
        for (const PageGrid& g : g_pageGrids) {
            const std::vector<HWND>* v = pageCtrls(g.tag);
            if (!v || v->empty()) continue;
            int minX = 0, maxX = 0, minY = 0, maxY = 0;
            bool first = true;
            for (HWND c : *v) {
                RECT r{}; GetWindowRect(c, &r);
                MapWindowPoints(HWND_DESKTOP, hw, (POINT*)&r, 2);
                if (first) {
                    minX = r.left; maxX = r.right; minY = r.top; maxY = r.bottom;
                    first = false;
                } else {
                    if (r.left < minX) minX = r.left;
                    if (r.right > maxX) maxX = r.right;
                    if (r.top < minY) minY = r.top;
                    if (r.bottom > maxY) maxY = r.bottom;
                }
            }
            char cols[160] = {};
            for (size_t i = 0; i < g.cols.size(); ++i) {
                char one[40];
                if (g.cols[i].w)
                    std::snprintf(one, sizeof one, "%s%d:%d", i ? "," : "",
                        g.cols[i].x, g.cols[i].w);
                else
                    std::snprintf(one, sizeof one, "%s%d", i ? "," : "", g.cols[i].x);
                strncat(cols, one, sizeof cols - strlen(cols) - 1);
            }
            const int areaX = S(g.cols.empty() ? minX : g.cols.front().x);
            const int areaY = S(g.top);
            fprintf(f, "page\t%s\t%s\t%d\t%d\t%d\t%d\t%d\t%s\n", g.tag, cols,
                areaX, areaY, maxX - areaX, statusTop - areaY, maxY - minY, g.tag);
        }
    }
    fclose(f);
    actLog(L"layout dump: %ls at %d%%", path.c_str(),
        (int)(g_uiScale * 100 + 0.5f));
}
// A child only clips against its siblings when it says so: without
// WS_CLIPSIBLINGS a label/button that repaints (status text, meter, page
// switch) draws straight over an open dropdown, and the dropdown's own
// redraw can smear across the card behind it. Set it on every control,
// including ones created after startup.
static BOOL CALLBACK clipChildProc(HWND c, LPARAM) {
    LONG st = GetWindowLong(c, GWL_STYLE);
    if (!(st & WS_CLIPSIBLINGS)) SetWindowLong(c, GWL_STYLE, st | WS_CLIPSIBLINGS);
    return TRUE;
}
static void clipAllChildren(HWND parent) {
    if (parent) EnumChildWindows(parent, clipChildProc, 0);
}
static void layoutWindow(HWND hw) {
    if (!hw || !g_designCW || !g_designCH) return;
    // A reflow moves controls out from under an open list, leaving it floating
    // over whatever now lives there: dismiss first.
    goldComboCloseAll();
    RECT rc{}; GetClientRect(hw, &rc);
    int dx = rc.right - g_designCW; if (dx < 0) dx = 0;
    int dy = rc.bottom - g_designCH; if (dy < 0) dy = 0;
    HDWP dp = BeginDeferWindowPos(96);
    auto place = [&](HWND c, int x, int y, int w, int h) {
        if (c && dp) dp = DeferWindowPos(dp, c, nullptr, x, y, w, h,
            SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
    };
    auto moveX = [&](HWND c, int designX) {
        if (!c) return;
        RECT r{}; GetWindowRect(c, &r); MapWindowPoints(HWND_DESKTOP, hw, (POINT*)&r, 2);
        place(c, designX + dx, r.top, r.right - r.left, r.bottom - r.top);
    };
    auto stretchW = [&](HWND c, int designW) {
        if (!c) return;
        RECT r{}; GetWindowRect(c, &r); MapWindowPoints(HWND_DESKTOP, hw, (POINT*)&r, 2);
        place(c, r.left, r.top, designW + dx, r.bottom - r.top);
    };
    // Right column pages (design X=812). The watermark Size slider sits at
    // X+150 and keeps its own offset so the side-by-side pair survives resize.
    // Mic effect switches are the one control on that page flush with the
    // page edge (design x=1056), so they keep their own X through a resize.
    // Column anchors per page: the switch/toggle edge at 1056, the second
    // half of the two-column rows at 957, everything else at 812. A control
    // missing from these lists snaps back to 812 on the first resize and lands
    // on top of its neighbour, which is exactly what the two secondary buttons
    // did before they joined the grid.
    for (HWND c : g_micCtrls)
        moveX(c, (c == g_nr || c == g_echo || c == g_sv) ? S(kPageToggle) :
            (c == g_btnRescanMic ? S(kPageCol2) : S(kPageX)));
    for (HWND c : g_spkCtrls)
        moveX(c, c == g_monChk ? S(kPageToggle) :
            (c == g_btnRescanSpk || c == g_micTestBtn || c == g_btnSpkHotChange ||
                c == g_btnSpkHotReset) ? S(kPageCol2) : S(kPageX));
    // Every control built in the second half of the page column (design
    // x = 957) anchors to that half through a resize; the rest stay at 812.
    for (HWND c : g_camCtrls) moveX(c, (c == g_wmSz || c == g_wmSzLbl ||
        c == g_klStr || c == g_klLbl || c == g_wmClearBtn || c == g_bgMode ||
        c == g_bgModeLbl || c == g_lensMode || c == g_lensLbl ||
        c == g_lensStr || c == g_lensStrLbl || c == g_vg || c == g_ec ||
        c == g_compare || c == g_btnCamRetry) ? S(kPageCol2) : S(kPageX));
    // Center column: title + preview + hint stretch.
    stretchW(g_centerTitle, S(300));
    place(g_preview, S(232), S(90), S(560) + dx, S(470) + dy);
            place(g_compareHint, S(232), S(566) + dy, S(560) + dx, S(18)); // 18, not 20: it would reach into the status bar at 584
    // Settings page: a fixed 560 px grid (label column | control column) that
    // keeps its design geometry. Reflowing it was what painted the hotkey
    // value labels across their buttons (every row was stretched to full
    // width here), and stretching the columns apart on a wide window left the
    // labels a screen away from the controls they describe.
    // Header gear anchors top-right; bottom-left status anchors bottom.
    moveX(g_gear, S(1060));
    if (g_gpu) {
        RECT r{}; GetWindowRect(g_gpu, &r); MapWindowPoints(HWND_DESKTOP, hw, (POINT*)&r, 2);
        place(g_gpu, r.left, S(560) + dy, r.right - r.left, r.bottom - r.top);
    }
    if (g_status)
        place(g_status, S(12), S(584) + dy, g_designCW + dx - S(24), S(32)); // two lines
    if (g_statusNote)
        place(g_statusNote, S(12), S(616) + dy, g_designCW + dx - S(24), S(16));
    if (dp) EndDeferWindowPos(dp);
    clipAllChildren(hw);
    InvalidateRect(hw, nullptr, TRUE);
}
// Custom control helpers (defined with the builders below WndProc).
struct GoldCombo;
static GoldCombo* findCombo(HWND h);
struct GoldCheck;
static GoldCheck* findCheck(HWND h);
struct GoldSlider;
static GoldSlider* findSlider(HWND h);
// Real microphone capture (waveIn) for the Test button: input -> DSP -> meter.
static void startMicTest();
static void stopMicTest();
static void micOutCloseAll();
// WASAPI-health fallback: some USB mics deliver digital zeros over
// WASAPI shared mode while MME captures them fine. Exact 0.0 for seconds
// (a live room never reads exactly zero) triggers one MME retry for the
// endpoint; if MME hears audio we stay on it for the session, otherwise we
// unflag (inconclusive — probably just a quiet room) and move on silently.
static int g_feedPath = 0; // 0 = WASAPI, 1 = MME (set by the feeding caller)
static DWORD g_wZeroSince = 0, g_mZeroSince = 0;
static bool g_mConfirming = false, g_mConfirmed = false;
static bool g_noSigShown = false; // muted-mic notice already shown this episode
static bool g_noSigMuted = false; // ...and it blamed Windows mute specifically
static bool g_stallShown = false; // capture-stall notice already shown this episode
// A capture start clears Windows' mute so the user can hear themselves (see
// micStartUnmuted). What it cleared is latched in g_sess so the capture ending
// puts the mute back: a test must not leave the microphone live once it is over.
static DWORD g_camNoSigWarnAt = 0; // throttle for the no-camera-signal notice
static std::wstring g_auEpKey;
static std::set<std::wstring> g_badWasapi;
static void stopWasapi();
static void micTestFailed(const std::wstring& why);
static void micFeedFloat(const float* src, size_t n);
static bool startWasapiCapture(const std::wstring& selName);
static void pollWasapiCapture();
static int micMuteState(const std::wstring& name, float* volOut);
static bool micNameIsDefault(const std::wstring& name);
static bool micSetMuteState(const std::wstring& name, bool mute);
static bool micSetUnmuted(const std::wstring& name);
static void micStartUnmuted(const std::wstring& dev);
static void micRestoreClearedMute();
static void warnIfCableDefault();
struct IMMDevice;
static std::wstring devFriendly(IMMDevice* dev);
static bool g_auRunning = false;
static std::wstring g_mmeDevName; // MME fallback device (for stall reports)
static std::wstring g_auDevName;  // WASAPI endpoint actually capturing
// Name of the endpoint that last actually served audio. The picker's
// "Default Microphone" is an alias for the Windows default, which here is
// CABLE Output (this app's own output): a reopen must not follow it.
static std::wstring g_micLastServed;
static DWORD g_stallWarnAt = 0;
static DWORD g_wasapiRetryAt = 0;         // next WASAPI retry while MME is serving
static DWORD g_wasapiRetryGap = 0;        // backoff between those retries
static bool g_micMuteBust = false;        // invalidate the cached endpoint state
static std::wstring g_micRecoverName;     // endpoint that was working before it died
// Meter-only capture (g_sess.meterOnly()) exists just to drive the level meter
// while the Microphone page is on screen and no test or live feed owns the mic.
// It feeds no output and never changes the Windows mute.
static DWORD g_meterFailAt = 0;           // backoff after a failed meter-only open
static bool g_auInvalid = false;     // WASAPI client died (device swapped / service restart)
static DWORD g_micRestartAt = 0;     // last automatic capture restart
static int g_micRestartTries = 0;    // bounded per stall run, reset when audio returns
static uint64_t g_outSessionNo = 0;
static uint64_t g_outOpenWarnSent = 0;
static bool refreshAudioDevs();
static bool micCaptureOn();
static void goldComboCloseAll();
static void goldComboFieldText(HWND btn, wchar_t* buf, int n);
static bool goldComboCommand(HWND src, WORD code);
static std::wstring goldComboTextW(HWND b);
static void goldComboSetSel(HWND b, int i);

static std::wstring sysSpecs();
static void openSpecDlg(HWND owner);
static void openDiagDlg(HWND owner);
static void openDrvDlg(HWND owner);
static void drvDialogRefresh();
// Defined with the control builders further down; the drivers dialog (which
// sits with the other dialogs) needs it before that point.
static HWND label(HINSTANCE h, HWND p, const wchar_t* t, int x, int y, int w, int hh, bool gold, int sz);
static std::wstring actLogPath();
static std::wstring statusLogPath();
static std::wstring readLogTail(const std::wstring& path, size_t maxBytes, size_t maxLines);
static bool trayAdd(HWND hw);
static void trayRemove();
static bool trayEnsure(HWND hw);
static void startTrayTick(HWND hw); // start-minimized icon retry (timer 4)
static void trayBalloon();
static void trayHiddenNote(HWND hw, const wchar_t* why);
static void trayFlashTick(HWND hw);
// "Previous run did not finish" marker (see checkRunMarker).
static void checkRunMarker();
static void clearRunMarker();
// Start with Windows (HKCU Run value), read/written where the Settings
// checkbox lives far above the definitions.
static bool autostartOn();
static bool setAutostart(bool on, DWORD* err);
// Crash restart: the same Start with Windows choice also registers the process
// for Windows Error Reporting's relaunch (see setCrashRestart). The crash filter
// reads the flag, because only a process that hands its exception back to
// Windows can be restarted at all.
static bool g_restartOnCrash;
static void setCrashRestart(bool on);
static bool confirmQuitAllowed(HWND hw);
static void savePrefs();
static void loadPrefs();
static float slider01(HWND s); // gold slider position 0..100 -> 0..1
static void restartGpuDriver();

static std::wstring g_stickyWarn; // persists until rescan/startup clears it
// Launch-time hotkey fallback notice: the camera open reports through the same
// status bar a moment later, so this holds the bar for a few seconds instead of
// being read by nobody (timer 3 releases it).
static std::wstring g_hotLatch;
static bool g_hotLatchOn = false;
// Flat-green episode note: set by the camera tick while the guard is holding,
// cleared by the first clean frame, and honoured by setStatusUi so routine
// status chatter cannot overwrite it mid-episode.
static std::wstring g_greenNote;
static bool g_greenNoteOn = false;
// A Windows mute put back when a test ends is announced in the status line that
// ends it (g_sess.muteNote): appended, never substituted, so an error keeps its
// words and its red dot, then spent, so no later message inherits it.
// Name of the real microphone used instead of the cable. Set when the Windows
// default recording device is CABLE Output (VB-CABLE's setup makes it the
// default), which would otherwise make the app capture its own output.
static std::wstring g_micAutoAvoid;
static std::vector<std::pair<std::wstring, std::wstring>> enumMmEndpoints(EDataFlow flow);
// ---- status history (written to status.log, shown in the Diagnostics dialog) ----
// The status line holds one message and the next one replaces it, so guidance
// that arrives while nobody is looking - the CABLE-default warning, a capture
// failure - would be gone within seconds. Every distinct message is appended to
// status.log beside action.log, with the same rotation and the same
// MM/DD HH:MM:SS prefix, so it survives the message being replaced, a restart
// and a silent exit; the Diagnostics dialog lists the file's tail, which is how
// a message from the previous run is still readable. Only the UI thread writes
// this (setStatus posts worker calls through WM_STATUS).
static void diagStatusChanged(); // rebuilds the dialog body when it is open
static void statusLogAppend(const std::wstring& text, const std::wstring& note);
static void statusNoteAdd(const std::wstring& text, const std::wstring& note) {
    // The idle tick re-posts the same line: one entry per distinct message, so
    // the log is messages rather than tick chatter.
    static std::wstring last;
    std::wstring key = text + L'\n' + note;
    if (key == last) return;
    last = key;
    statusLogAppend(text, note);
    diagStatusChanged();
}

static std::wstring devFriendly(IMMDevice* dev);
static void setStatusUi(bool ok, const std::wstring& msg) {
    // A sticky system-level warning (e.g. Windows default on CABLE) must
    // survive unrelated success chatter like "Camera: USB Webcam".
    std::wstring show = msg; bool showOk = ok;
    // A flat-green episode owns the line while it lasts. The hotkey latch and
    // the idle "Ready - no errors" chatter both used to bury the guard's note
    // within a second of it appearing, i.e. at the one moment it mattered.
    // Real failures still get through: only ok=true chatter is overridden.
    if (ok && g_greenNoteOn) { show = g_greenNote; showOk = true; }
    else if (ok && !g_stickyWarn.empty()) { show = g_stickyWarn; showOk = false; }
    else if (ok && g_hotLatchOn) { show = g_hotLatch; showOk = true; }
    if (!ok) g_hotLatchOn = false; // real news outranks the notice for good
    // The mute the stop put back rides the message that ends the test - on its
    // own line under it (see g_statusNote), not glued to the end: the message
    // was getting long enough to run out of the status control, and the note is
    // the part a reader needs to see whole. It is still spent with this
    // message, so no later status inherits it.
    std::wstring note;
    if (!g_sess.muteNote.empty()) {
        note = g_sess.muteNote;
        g_sess.muteNote.clear();
    }
    g_hasError = !showOk;
    std::wstring t = (showOk ? L"\u25CF " : L"\u25CF Error: ") + show;
    std::wstring noteLine = note.empty() ? std::wstring() : (L"\u2014 " + note);
    if (g_status) {
        SetWindowText(g_status, t.c_str());
        InvalidateRect(g_status, nullptr, TRUE);
    }
    if (g_statusNote) {
        SetWindowText(g_statusNote, noteLine.c_str());
        ShowWindow(g_statusNote, noteLine.empty() ? SW_HIDE : SW_SHOW);
        InvalidateRect(g_statusNote, nullptr, TRUE);
    }
    statusNoteAdd(t, noteLine);
}
// Status text can be produced by a worker (the camera open). Window work must
// happen on the thread that owns the window, so a call from any other thread
// is posted and applied by WndProc - never written to the control directly.
struct StatusPost { bool ok; std::wstring msg; };
static constexpr UINT WM_STATUS = WM_APP + 48; // lParam = StatusPost*
// A normal launch is not elevated, so the machine-wide half of the camera
// registration cannot be written by it. That used to be a single action.log
// line nobody reads; the window offers it instead, once, as a visible action.
static constexpr UINT WM_SETUPOFFER = WM_APP + 50;
static int g_setupAskDismissed = 0; // persisted (prefs v7): "don't ask again"
// True while the offer has not been shown yet. A launch that starts hidden or
// minimized to the tray sets it and leaves it set: the prompt must appear on a
// window the user can see, so it waits for WM_SHOWWINDOW.
static bool g_setupOfferPending = false;
static void cameraAllAppsThread(HWND hw);
static bool machineSetupMissing();
static bool isProcessElevated();
static bool isVfwEntry(const std::wstring& e);
static DWORD g_uiThread = 0; // set at the top of WinMain
static void setStatus(bool ok, const std::wstring& msg) {
    if (g_uiThread && GetCurrentThreadId() != g_uiThread) {
        if (!g_mainWnd) return; // no window yet: nothing to show
        auto* p = new StatusPost{ok, msg};
        if (!PostMessage(g_mainWnd, WM_STATUS, 0, (LPARAM)p)) delete p;
        return;
    }
    setStatusUi(ok, msg);
}

// ---- Real microphone input (waveIn) for the Test button ----
// The meter used to animate from a synthetic sine: the mic "worked" without
// ever opening a device. Now Test opens the selected input, runs the real
// capture through the real DSP chain, and the meter follows the real level.
static std::vector<std::pair<std::wstring, UINT>> g_micWaveIds; // (MME name, waveIn id)
static std::vector<std::pair<std::wstring, UINT>> g_spkWaveIds; // (MME name, waveOut id)
static std::vector<std::pair<std::wstring, std::wstring>> g_micEp; // (friendly, endpointId)
static std::vector<std::pair<std::wstring, std::wstring>> g_spkEp; // (friendly, endpointId)
static HWAVEIN g_hWaveIn = nullptr;
static bool g_capOn = false;
static constexpr int kMicBufs = 8;
static WAVEHDR g_whdr[8];
static std::vector<short> g_wbuf[8];
static const size_t kMicSamp = 2400; // 50 ms @ 48 kHz mono 16-bit: 20 updates/s
// Meter ballistics: instant attack on audio thread, exponential release on
// the 33 ms UI timer so the bar feels live instead of laggy. Peak-hold tick
// decays separately so transients stay visible.
static float g_instPeak = 0.f;
static DWORD g_lastAudioAt = 0;
static float g_peakHold = 0.f;
static DWORD g_peakHoldAt = 0;
static float g_peakFwd() { return g_peakHold; }
static bool micCaptureOn() { return g_capOn && (g_hWaveIn || g_auRunning); }
// Selection -> MME id. Exact first, then either-direction substring (MME
// caps names at 31 chars, so the listed WASAPI name is usually the longer
// one). Falls back to the Windows default rather than failing.
static UINT waveIdForMic(const std::wstring& name, bool* matched = nullptr) {
    if (matched) *matched = false;
    for (auto& p : g_micWaveIds) if (p.first == name) { if (matched) *matched = true; return p.second; }
    for (auto& p : g_micWaveIds) {
        if ((!name.empty() && name.find(p.first) != std::wstring::npos) ||
                p.first.find(name) != std::wstring::npos) {
            if (matched) *matched = true;
            return p.second;
        }
    }
    return WAVE_MAPPER; // "Default Microphone" or no MME twin: system default
}
// Selection -> WASAPI endpoint id. Empty = use the Windows default capture
// device (follows replugs/default changes, no manual fixup). found=false
// means the named device is gone: the caller falls back and says so.
static std::wstring micEpIdFor(const std::wstring& name, bool* found = nullptr) {
    if (found) *found = true;
    if (name.empty() || name.find(L"Default") != std::wstring::npos) return L"";
    for (auto& p : g_micEp) if (p.first == name) return p.second;
    if (found) *found = false;
    return L"";
}
static void stopMicTest() {
    g_capOn = false; // MM_WIM_DATA arriving after this must not re-queue
    g_wZeroSince = 0; g_mZeroSince = 0; g_mConfirming = false; g_mConfirmed = false;
    stopWasapi();
    micOutCloseAll(); // output buffers belong to this capture session
    g_instPeak = 0.f; g_peakHold = 0.f; g_level = 0.f;
    if (g_hWaveIn) {
        waveInStop(g_hWaveIn);
        waveInReset(g_hWaveIn); // pending buffers return as DONE
        for (int i = 0; i < kMicBufs; ++i) {
            waveInUnprepareHeader(g_hWaveIn, &g_whdr[i], sizeof(WAVEHDR));
            g_wbuf[i].clear();
        }
        waveInClose(g_hWaveIn);
        g_hWaveIn = nullptr;
    }
    // The capture was only audible because it cleared a Windows mute: put it
    // back as the capture ends, so stopping a test leaves the microphone
    // quiet again. A reopen (startMicTest) suppresses this, because the next
    // session clears it right away.
    if (!g_sess.keepClearedMute) micRestoreClearedMute();
}
static void startMicTest() {
    g_sess.muteNote.clear(); // a new session replaces the last end-of-test note
    g_sess.keepClearedMute = true; // reopening, not stopping: keep it cleared
    stopMicTest();
    g_sess.keepClearedMute = false;
    // A recovery reopen targets the endpoint that was actually serving audio:
    // an audio-service restart rebuilds the device list and can reset the
    // combo, and re-reading it would silently switch the user to another mic
    // (or the Windows default, which on this machine is the virtual cable).
    std::wstring recover = g_micRecoverName;
    g_micRecoverName.clear();
    std::wstring name = !recover.empty() ? recover
        : (g_micSrc ? goldComboTextW(g_micSrc) : L"");
    // The alias means "whatever Windows has", and Windows' default here is
    // CABLE Output, so reopening through it briefly captured the virtual
    // cable instead of the microphone. Resolve it to the endpoint that was
    // actually serving audio.
    if (micNameIsDefault(name) && !g_micLastServed.empty()) name = g_micLastServed;
    // Closed CABLE loop: input and output both on the cable means the app
    // listens to its own feed (silence building into feedback) — refuse
    // with a plain message instead of "working" silently.
    if (!g_sess.meterOnly()) {
        std::wstring spk = g_spkSrc ? goldComboTextW(g_spkSrc) : L"";
        if (name.find(L"CABLE") != std::wstring::npos &&
            spk.find(L"CABLE") != std::wstring::npos) {
            micTestFailed(L"Microphone and output are both CABLE \u2014 the app would listen to its own cable. Pick your real microphone as the input; CABLE stays the output.");
            return;
        }
    }
    // Primary: the exact selected endpoint at its native format (resampled
    // to the DSP rate). Skipped for endpoints whose WASAPI mode proved to
    // deliver digital silence (session flag from the health fallback).
    // Only if that fails, MME by (fuzzy) name.
    std::wstring epKey = micEpIdFor(name);
    if (epKey.empty()) epKey = L"(default)";
    if (!g_badWasapi.count(epKey) && startWasapiCapture(name)) {
        if (!g_sess.meterOnly()) micStartUnmuted(g_auDevName);
        return;
    }
    bool matched = false;
    UINT id = name.empty() ? WAVE_MAPPER : waveIdForMic(name, &matched);
    if (!g_sess.meterOnly() && !matched && !name.empty() && name.find(L"Default") == std::wstring::npos)
        setStatus(true, L"\"" + name + L"\" has no MME twin \u2014 trying the Windows default microphone");
    g_mmeDevName = name.empty() ? L"Default Microphone" : name;
    // Only a named MME twin counts as "serving that device": WAVE_MAPPER (and
    // an unmatched name) actually opened the Windows default, i.e. the cable.
    if (matched && !name.empty()) g_micLastServed = name;
    WAVEFORMATEX fmt{};
    fmt.wFormatTag = WAVE_FORMAT_PCM; fmt.nChannels = 1;
    fmt.nSamplesPerSec = 48000; fmt.wBitsPerSample = 16;
    fmt.nBlockAlign = 2; fmt.nAvgBytesPerSec = 96000;
    if (!g_mainWnd || waveInOpen(&g_hWaveIn, id, &fmt,
            (DWORD_PTR)g_mainWnd, 0, CALLBACK_WINDOW) != MMSYSERR_NOERROR || !g_hWaveIn) {
        g_hWaveIn = nullptr;
        micTestFailed(L"Could not open " + (name.empty() ? L"microphone" : name));
        return;
    }
    bool ok = true;
    for (int i = 0; i < kMicBufs && ok; ++i) {
        g_wbuf[i].assign(kMicSamp, 0);
        ZeroMemory(&g_whdr[i], sizeof(WAVEHDR));
        g_whdr[i].lpData = (LPSTR)g_wbuf[i].data();
        g_whdr[i].dwBufferLength = (DWORD)(kMicSamp * sizeof(short));
        if (waveInPrepareHeader(g_hWaveIn, &g_whdr[i], sizeof(WAVEHDR)) != MMSYSERR_NOERROR) ok = false;
        else if (waveInAddBuffer(g_hWaveIn, &g_whdr[i], sizeof(WAVEHDR)) != MMSYSERR_NOERROR) ok = false;
    }
    if (!ok || waveInStart(g_hWaveIn) != MMSYSERR_NOERROR) {
        micTestFailed(L"Could not start capture from " + (name.empty() ? L"microphone" : name));
        return;
    }
    g_capOn = true;
    g_instPeak = 0.f; g_level = 0.f; g_peakHold = 0.f;
    g_lastAudioAt = GetTickCount(); g_peakHoldAt = g_lastAudioAt;
    // Same line the WASAPI path logs: recovery must be visible whichever
    // capture stack ended up serving the mic.
    actLog(L"mic capture (MME): %ls", g_mmeDevName.c_str());
    if (!g_sess.meterOnly()) micStartUnmuted(g_mmeDevName);
    // MME is a fallback, not a destination. A transient WASAPI failure - the
    // audio engine restarting, the endpoint still busy during a reopen - must
    // not pin the whole session to the compatible stack, so ask for WASAPI
    // again shortly. Skipped when this endpoint was PROVEN to deliver silence
    // over WASAPI: there MME is the path that actually works.
    // A mute or 0% gain explains silence on BOTH stacks, so it must never be
    // what keeps the session parked on MME: retry WASAPI regardless.
    float mpVol = -1.f;
    int mpMute = micMuteState(g_mmeDevName, &mpVol);
    bool mpExplained = (mpMute == 1) || (mpVol >= 0.f && mpVol < 0.03f);
    if (!g_mConfirming && (!g_badWasapi.count(epKey) || mpExplained)) {
        if (!g_wasapiRetryAt) g_wasapiRetryAt = GetTickCount() + 5000;
        if (!g_wasapiRetryGap) g_wasapiRetryGap = 5000;
        actLog(L"mic: MME fallback - retrying WASAPI in 5s (key \"%ls\")", epKey.c_str());
    } else {
        actLog(L"mic: staying on MME (WASAPI marked silent=%d, confirming=%d, key \"%ls\")",
            g_badWasapi.count(epKey) ? 1 : 0, g_mConfirming ? 1 : 0, epKey.c_str());
    }
    if (!g_sess.meterOnly() && g_mmeDevName.find(L"CABLE") != std::wstring::npos)
        setStatus(true, L"Capturing " + g_mmeDevName + L" \u2014 that's the virtual cable, not your voice mic. Pick your real mic for voice.");
}

// ---- Virtual-mic output: processed mic -> selected Speakers device ----
// With VB-CABLE installed, picking "CABLE Input" as output turns CABLE
// Output into this app's clean mic for OBS / Streamlabs / Messenger /
// Discord / Zoom (same routing as Broadcast's virtual mic, no driver needed).
struct MicOutStream {
    HWAVEOUT h = nullptr;
    WAVEHDR hdr[4]{};
    std::vector<short> buf[4];
};
// Two independent outputs of the same processed mono stream:
//   g_vmicOut - VB-CABLE's "CABLE Input". Fed for as long as the mic engine
//               runs, so any app that picks "CABLE Output" hears the processed
//               voice with no test mode, no dropdown and no setup step.
//   g_monOut  - the Speaker source box (Default speakers or a named device),
//               fed while the user tests so they can hear themselves.
static MicOutStream g_vmicOut, g_monOut;
static DWORD g_cableFailAt = 0;    // backoff for failed auto-start
// NOTE: WAVE_MAPPER is itself (UINT)-1, so NOTFOUND must differ from it.
static constexpr UINT kWaveNotFound = (UINT)-2;
static UINT cableOutId(); // virtual-mic render endpoint (defined below)
// One source of truth for both microphone controls: the labels and the enabled
// states come from the session state (src/mic_session.h), so a control can never
// disagree with what a click does. The feed button stops/resumes the virtual
// mic; the test button is the only thing that starts a test.
static void syncTestBtn() {
    bool cable = cableOutId() != kWaveNotFound;
    if (g_testBtn) {
        SetWindowText(g_testBtn, gtx::micButtonLabel(g_sess, g_micOn, cable));
        EnableWindow(g_testBtn, gtx::micButtonEnabled(g_sess, g_micOn, cable));
        InvalidateRect(g_testBtn, nullptr, TRUE);
    }
    if (g_micTestBtn) {
        SetWindowText(g_micTestBtn, gtx::micTestLabel(g_sess));
        EnableWindow(g_micTestBtn, gtx::micTestEnabled(g_sess, g_micOn));
        InvalidateRect(g_micTestBtn, nullptr, TRUE);
    }
}
static UINT waveIdForSpk(const std::wstring& name, bool* isCable, bool* matched = nullptr) {
    bool cable = name.find(L"CABLE") != std::wstring::npos;
    if (isCable) *isCable = cable;
    if (matched) *matched = true;
    UINT n = waveOutGetNumDevs();
    if (cable) {
        // Multi-cable systems (plain + 16ch + HiFi) all match "CABLE":
        // honor the exact selection first so the feed lands in the cable
        // the user is actually monitoring; first-CABLE is only fallback.
        UINT firstCable = kWaveNotFound;
        for (UINT i = 0; i < n; ++i) {
            WAVEOUTCAPS c{};
            if (waveOutGetDevCaps(i, &c, sizeof c) != MMSYSERR_NOERROR ||
                    !wcsstr(c.szPname, L"CABLE"))
                continue;
            if (firstCable == kWaveNotFound) firstCable = i;
            std::wstring dev(c.szPname);
            if (!name.empty() && (dev == name || dev.find(name) != std::wstring::npos ||
                    name.find(dev) != std::wstring::npos))
                return i;
        }
        return firstCable; // kWaveNotFound when VB-CABLE isn't installed
    }
    if (name.empty() || name.find(L"Default") != std::wstring::npos) return WAVE_MAPPER;
    for (auto& p : g_spkWaveIds) if (p.first == name) return p.second;
    for (UINT i = 0; i < n; ++i) {
        WAVEOUTCAPS c{};
        if (waveOutGetDevCaps(i, &c, sizeof c) != MMSYSERR_NOERROR) continue;
        std::wstring dev(c.szPname);
        // MME names truncate at 31 chars: match either direction.
        if (dev == name || dev.find(name) != std::wstring::npos ||
                (!name.empty() && name.find(dev) != std::wstring::npos))
            return i;
    }
    if (matched) *matched = false;
    return WAVE_MAPPER; // named device gone: system default, caller says so
}
static void micOutClose(MicOutStream& s) {
    if (!s.h) return;
    waveOutReset(s.h);
    for (int i = 0; i < 4; ++i)
        waveOutUnprepareHeader(s.h, &s.hdr[i], sizeof(WAVEHDR));
    waveOutClose(s.h);
    s.h = nullptr;
}
static void micOutCloseAll() { micOutClose(g_vmicOut); micOutClose(g_monOut); }
// Open the selected output on first use. False only when CABLE is selected
// but VB-CABLE isn't installed (status tells the user where to get it).
// MME id of the virtual-mic render endpoint. Prefer an exact "CABLE Input"
// over the 16ch/HiFi siblings so the feed always lands where apps listen.
static UINT cableOutId() {
    UINT fallback = kWaveNotFound;
    UINT n = waveOutGetNumDevs();
    for (UINT i = 0; i < n; ++i) {
        WAVEOUTCAPS c{};
        if (waveOutGetDevCaps(i, &c, sizeof c) != MMSYSERR_NOERROR ||
                !wcsstr(c.szPname, L"CABLE"))
            continue;
        std::wstring d(c.szPname);
        if (d.find(L"CABLE Input") != std::wstring::npos &&
                d.find(L"16ch") == std::wstring::npos)
            return i;
        if (fallback == kWaveNotFound) fallback = i;
    }
    return fallback;
}
static bool micOutOpen(MicOutStream& s, UINT id, const wchar_t* what) {
    if (s.h) return true;
    if (id == kWaveNotFound) return false;
    WAVEFORMATEX fmt{};
    fmt.wFormatTag = WAVE_FORMAT_PCM; fmt.nChannels = 1;
    fmt.nSamplesPerSec = 48000; fmt.wBitsPerSample = 16;
    fmt.nBlockAlign = 2; fmt.nAvgBytesPerSec = 96000;
    if (!g_mainWnd || waveOutOpen(&s.h, id, &fmt,
            (DWORD_PTR)g_mainWnd, 0, CALLBACK_WINDOW) != MMSYSERR_NOERROR || !s.h) {
        s.h = nullptr;
        setStatus(false, std::wstring(L"Could not open ") + (what ? what : L"output"));
        return false;
    }
    for (int i = 0; i < 4; ++i) {
        s.buf[i].assign(kMicSamp, 0);
        ZeroMemory(&s.hdr[i], sizeof(WAVEHDR));
        s.hdr[i].lpData = (LPSTR)s.buf[i].data();
        s.hdr[i].dwBufferLength = (DWORD)(kMicSamp * sizeof(short));
        if (waveOutPrepareHeader(s.h, &s.hdr[i], sizeof(WAVEHDR)) != MMSYSERR_NOERROR) {
            micOutClose(s);
            setStatus(false, L"Could not prepare output buffers");
            return false;
        }
    }
    return true;
}
// The virtual microphone: CABLE Input, always. That is the product promise -
// install it, turn the mic on, and every app already sees a live mic.
static bool micVirtualEnsure() {
    if (g_vmicOut.h) return true;
    return micOutOpen(g_vmicOut, cableOutId(), L"the virtual microphone (CABLE Input)");
}
static bool micMonitorEnsure() {
    // Opt-in: with the monitor off, Test runs capture + meter only and never
    // touches the speakers. Muting the speakers from the tray silences the
    // monitor too - it is the same output.
    if (!g_monitorMic || !g_spkOn) return false;
    if (g_monOut.h) return true;
    std::wstring name = g_spkSrc ? goldComboTextW(g_spkSrc) : L"";
    bool isCable = false, matched = true;
    UINT id = waveIdForSpk(name, &isCable, &matched);
    if (!matched && !name.empty() && name != L"Silence for system sounds" &&
            g_outOpenWarnSent != g_outSessionNo) {
        ++g_outSessionNo;
        g_outOpenWarnSent = g_outSessionNo;
        setStatus(true, L"\"" + name + L"\" has no MME twin \u2014 using the Windows default output");
    }
    bool ok = micOutOpen(g_monOut, id, name.empty() ? L"speakers" : name.c_str());
    // One line when talkback starts streaming: "no sound" then has an answer
    // (which device, and whether the heartbeat shows buffers being consumed).
    if (ok)
        actLog(L"mic monitor: playing through %ls",
            (id == WAVE_MAPPER || name.empty()) ? L"the Windows default speakers" : name.c_str());
    else
        actLog(L"mic monitor: could not open %ls", name.empty() ? L"speakers" : name.c_str());
    return ok;
}
// Processed mono float -> output device (recycles the 4 prepared buffers;
// drops (never blocks the capture thread) when the device runs behind).
static void micOutWriteTo(MicOutStream& s, const float* f, size_t n) {
    if (!f || !n || !s.h) return;
    for (int i = 0; i < 4; ++i) {
        // Free = never queued, or driver finished it. NOTE: WHDR_DONE is
        // NOT set by waveOutPrepareHeader (only completion sets it), so a
        // DONE-only check starves forever and the output stays silent.
        if (s.hdr[i].dwFlags & WHDR_INQUEUE) continue;
        size_t m = std::min(n, (size_t)kMicSamp);
        for (size_t k = 0; k < m; ++k) {
            float v = std::clamp(f[k], -1.f, 1.f);
            s.buf[i][k] = (short)(v * 32767);
        }
        for (size_t k = m; k < (size_t)kMicSamp; ++k) s.buf[i][k] = 0;
        s.hdr[i].dwBufferLength = (DWORD)(kMicSamp * sizeof(short));
        MMRESULT r = waveOutWrite(s.h, &s.hdr[i], sizeof(WAVEHDR));
        if (r == MMSYSERR_NOERROR) return;
        static DWORD lastErr = 0;
        DWORD t = GetTickCount();
        if (t - lastErr > 5000) {
            lastErr = t;
            actLog(L"out: waveOutWrite failed mm=%u", (unsigned)r);
        }
    }
    // Every buffer is still queued: the device stopped consuming, which is
    // silent audio no matter how often we call this.
    static DWORD lastStarve = 0;
    DWORD now = GetTickCount();
    if (now - lastStarve > 5000) {
        lastStarve = now;
        actLog(L"out: all buffers busy - device not consuming");
    }
}

// ---- WASAPI shared-mode capture (primary mic path) ----
// MME waveIn guesses devices by truncated 31-char names and forces 48 kHz:
// modern USB/BT mics regularly fail either step, and every WASAPI-listed
// pick silently fell back to the Windows default (the selection looked
// decorative). WASAPI opens the SELECTED endpoint by ID at its native mix
// format and resamples to the DSP's 48 kHz, so the named device really is
// the device. MME stays as automatic fallback. Polled on the UI timer (the
// thread that owns COM here), so no extra threads or locks.
static IAudioClient* g_auClient = nullptr;
static IAudioCaptureClient* g_auCap = nullptr;
static WAVEFORMATEX* g_auFmt = nullptr;
static DWORD g_auStartAt = 0;
static uint64_t g_auFrames = 0;
static std::vector<float> g_auSrc; // mono @ native rate backlog
static std::vector<float> g_auAcc; // resampled 48 kHz mono backlog
static double g_auPos = 0;         // fractional source index of next output
static void stopWasapi() {
    g_wZeroSince = 0;
    if (g_auCap) { g_auCap->Release(); g_auCap = nullptr; }
    if (g_auClient) { g_auClient->Stop(); g_auClient->Release(); g_auClient = nullptr; }
    if (g_auFmt) { CoTaskMemFree(g_auFmt); g_auFmt = nullptr; }
    g_auRunning = false; g_auFrames = 0;
    g_auSrc.clear(); g_auAcc.clear(); g_auPos = 0;
}
// DSP + meter + live-output for one 48 kHz mono block. Shared by the MME
// callback and the WASAPI poll so both paths sound and meter identically.
static void micFeedFloat(const float* src, size_t n) {
    if (!src || !n || !g_audio) return;
    // Pre-DSP raw peak: post-DSP can never be exactly 0.0 for a live room
    // (gate floor is 0.35x, never zero), so sustained exact zeros mean the
    // driver is handing us digital silence — the WASAPI-health signal.
    float rawPk = 0.f;
    for (size_t i = 0; i < n; ++i) { float a = src[i] < 0 ? -src[i] : src[i]; if (a > rawPk) rawPk = a; }
    DWORD nowH = GetTickCount();
    if (rawPk == 0.f) {
        if (g_feedPath == 0) { if (!g_wZeroSince) g_wZeroSince = nowH; }
        else if (!g_mZeroSince) g_mZeroSince = nowH;
    } else {
        if (g_feedPath == 0) g_wZeroSince = 0;
        else { g_mZeroSince = 0; if (g_mConfirming) g_mConfirmed = true; }
    }
    std::vector<float> f(src, src + n);
    float peak = 0.f;
    try {
        auto o = g_audio->process(f.data(), f.size());
        for (float v : o) { float a = std::fabs(v); if (a > peak) peak = a; }
        // Virtual microphone first (live whenever the mic engine runs), then
        // the monitor stream the Test button controls. Both drop, never block.
        if (g_sess.cableLive() && micVirtualEnsure())
            micOutWriteTo(g_vmicOut, o.data(), o.size());
        // Talkback is a check, not a background loop: the processed voice is
        // played into the room only while a Test session runs. Following the
        // microphone engine meant one tick of "Hear myself while testing" put
        // the user's voice in the room for as long as the app stayed on -
        // nobody needs to hear themselves through the speakers all the time.
        if (g_sess.testing() && g_monitorMic && g_spkOn && micMonitorEnsure())
            micOutWriteTo(g_monOut, o.data(), o.size());
    } catch (...) { peak = 0.f; }
    float inst = std::min(peak * 2.0f, 1.f);
    if (!(inst >= 0.f) || !(inst <= 1.f)) inst = 0.f;
    // Display gate: mic preamp hiss / room tone sits well below
    // this; without it silence reads as constant low-level noise.
    if (inst < 0.03f) inst = 0.f;
    g_instPeak = inst;
    g_lastAudioAt = GetTickCount();
    if (inst > g_level) g_level = inst; // instant attack
    if (inst >= g_peakHold) { g_peakHold = inst; g_peakHoldAt = g_lastAudioAt; }
    InvalidateRect(g_meter, nullptr, FALSE);
}
// Central failure exit: never strand a "Stop test" button on a dead
// device, and never leave the caller guessing which device failed.
static void micTestFailed(const std::wstring& why) {
    actLog(L"mic: capture failed - %ls", why.c_str());
    if (g_sess.meterOnly()) {
        // The meter's capture is a convenience, not a session: it must not
        // rewrite the status line, nor end a state the user chose (the feed
        // holdoff after Stop test). Back off and let the tick retry.
        g_meterFailAt = GetTickCount();
        g_sess.keepClearedMute = false;
        g_sess.stopMeter();
        stopMicTest();
        return;
    }
    // A recovery reopen that fails must not tear the capture state down: the
    // retry loop keys off "capture should be running", and ending the session
    // here used to end the episode (and strand the feed) instead of trying
    // again - g_sess.failCapture() knows a reopen from a stop.
    g_sess.failCapture();
    // A recovery reopen is not a stop: it is about to clear the same Windows
    // mute again, so restoring it here would mute and unmute the endpoint (and
    // rewrite the status line) once per retry. Suppress the restore exactly
    // like startMicTest's internal reopen does; the mute stays pending and is
    // put back when the session really ends.
    g_sess.keepClearedMute = g_sess.recovering;
    stopMicTest();
    g_sess.keepClearedMute = false;
    syncTestBtn();
    setStatus(false, why);
}
// Virtual mirrors (the cable, streaming devices, voice changers) are never the
// user's voice: a fallback that lands on one of them still captures silence,
// so prefer a physical endpoint whenever several are available.
static bool micLooksVirtual(const std::wstring& name) {
    static const wchar_t* kSkip[] = { L"CABLE", L"VB-Audio", L"Voicemeeter",
        L"Steam Streaming", L"Virtual", L"Stereo Mix", L"FxSound", L"Wave Out" };
    for (const wchar_t* s : kSkip)
        if (name.find(s) != std::wstring::npos) return true;
    return false;
}
static bool startWasapiCapture(const std::wstring& selName) {
    stopWasapi();
    std::wstring disp = selName.empty() ? L"Default Microphone" : selName;
    bool found = true;
    std::wstring id = micEpIdFor(selName, &found);
    // "Default Microphone" follows the Windows default recording device - but
    // VB-CABLE's setup points that default at CABLE Output, so following it
    // makes the app capture its own feed (digital silence that looks exactly
    // like a dead mic). Leave the Windows setting alone and use a real mic.
    if (selName.empty() || selName.find(L"Default") != std::wstring::npos) {
        g_micAutoAvoid.clear();
        IMMDeviceEnumerator* de0 = nullptr;
        if (SUCCEEDED(CoCreateInstance(CLSID_MMDeviceEnumerator, nullptr, CLSCTX_INPROC_SERVER,
                IID_IMMDeviceEnumerator, (void**)&de0)) && de0) {
            IMMDevice* def = nullptr;
            if (SUCCEEDED(de0->GetDefaultAudioEndpoint(eCapture, eConsole, &def)) && def) {
                std::wstring defName = devFriendly(def);
                def->Release();
                if (defName.find(L"CABLE") != std::wstring::npos) {
                    auto eps = enumMmEndpoints(eCapture);
                    // Pass 0 takes a physical mic; pass 1 accepts any non-CABLE
                    // endpoint so a machine without one still gets audio.
                    for (int pass = 0; pass < 2 && g_micAutoAvoid.empty(); ++pass) {
                        for (auto& p : eps) {
                            if (p.second.empty() || p.first.find(L"CABLE") != std::wstring::npos)
                                continue;
                            if (pass == 0 && micLooksVirtual(p.first))
                                continue;
                            id = p.second;
                            found = true;
                            g_micAutoAvoid = p.first;
                            actLog(L"mic: Windows default is CABLE Output, using %ls instead",
                                p.first.c_str());
                            break;
                        }
                    }
                }
            }
            de0->Release();
        }
    } else {
        g_micAutoAvoid.clear(); // an explicit pick is never second-guessed
    }
    IMMDeviceEnumerator* de = nullptr;
    IMMDevice* dev = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_MMDeviceEnumerator, nullptr, CLSCTX_INPROC_SERVER,
        IID_IMMDeviceEnumerator, (void**)&de);
    if (SUCCEEDED(hr) && de) {
        if (!id.empty()) hr = de->GetDevice(id.c_str(), &dev);
        if (id.empty() || FAILED(hr)) {
            if (dev) { dev->Release(); dev = nullptr; }
            // Named device unplugged (or never matched): say so, then use
            // the Windows default instead of failing outright.
            if (!g_sess.meterOnly()) {
                if (!found) setStatus(true, L"\"" + disp + L"\" not found \u2014 using the Windows default microphone");
                else if (FAILED(hr)) setStatus(true, L"Could not open " + disp + L" \u2014 using the Windows default microphone");
            }
            hr = de->GetDefaultAudioEndpoint(eCapture, eConsole, &dev);
        }
    }
    IAudioClient* cli = nullptr;
    if (SUCCEEDED(hr) && dev) hr = dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void**)&cli);
    WAVEFORMATEX* fmt = nullptr;
    if (SUCCEEDED(hr) && cli) hr = cli->GetMixFormat(&fmt);
    if (SUCCEEDED(hr) && cli && fmt) {
        if (fmt->nChannels == 0 || fmt->nSamplesPerSec == 0)
            hr = E_UNEXPECTED;
        else hr = cli->Initialize(AUDCLNT_SHAREMODE_SHARED, 0, 1000000, 0, fmt, nullptr);
    }
    // Which device did we actually land on? A CABLE capture end without a
    // CABLE output is monitoring (allowed); say so so nobody mistakes the
    // cable for their voice mic. (CABLE+CABLE never reaches here.)
    std::wstring landed = devFriendly(dev);
    IAudioCaptureClient* cap = nullptr;
    if (SUCCEEDED(hr) && cli) hr = cli->GetService(__uuidof(IAudioCaptureClient), (void**)&cap);
    if (SUCCEEDED(hr) && cli) hr = cli->Start();
    if (de) de->Release();
    if (dev) dev->Release();
    if (FAILED(hr)) {
        if (cap) cap->Release();
        if (cli) cli->Release();
        if (fmt) CoTaskMemFree(fmt);
        // Caller (startMicTest) tries MME next; keep any "using default"
        // notice, but make a hard failure explicit.
        setStatus(false, L"Could not capture from " + disp);
        return false;
    }
    // NOTE: dev is already released above — `landed` (taken pre-release)
    // is the only safe name here; touching dev now is a use-after-release.
    g_auClient = cli; g_auCap = cap; g_auFmt = fmt;
    // Report the device that was actually opened, not the selection label:
    // with "Default Microphone" on a machine whose Windows default is the
    // cable, the app captures a real mic and the old label made the status
    // line and heartbeat claim "Default Microphone" while the voice came
    // from somewhere else (or from nothing).
    g_auDevName = landed.empty() ? disp : landed; g_auRunning = true;
    if (!g_auDevName.empty()) g_micLastServed = g_auDevName;
    g_auEpKey = id.empty() ? L"(default)" : id;
    g_wZeroSince = 0;
    actLog(L"mic capture: %ls", landed.c_str());
    if (!g_sess.meterOnly() && landed.find(L"CABLE") != std::wstring::npos)
        setStatus(true, L"Capturing " + landed + L" \u2014 that's the virtual cable, not your voice mic. Pick your real mic for voice.");
    g_auStartAt = GetTickCount(); g_auFrames = 0;
    g_auSrc.clear(); g_auAcc.clear(); g_auPos = 0;
    g_capOn = true;
    g_instPeak = 0.f; g_level = 0.f; g_peakHold = 0.f;
    g_lastAudioAt = g_auStartAt; g_peakHoldAt = g_auStartAt;
    return true;
}
// Drain every pending packet, convert to mono float, resample to 48 kHz,
// and feed the DSP in the same 2400-frame blocks MME uses.
static void pollWasapiCapture() {
    if (!g_auRunning || !g_auCap || !g_auFmt) return;
    UINT32 nch = g_auFmt->nChannels, sr = g_auFmt->nSamplesPerSec;
    bool isFloat = false; int bytes = 0;
    if (g_auFmt->wFormatTag == WAVE_FORMAT_IEEE_FLOAT) { isFloat = true; bytes = g_auFmt->wBitsPerSample / 8; }
    else if (g_auFmt->wFormatTag == WAVE_FORMAT_PCM) bytes = g_auFmt->wBitsPerSample / 8;
    else if (g_auFmt->wFormatTag == WAVE_FORMAT_EXTENSIBLE) {
        auto* ex = (WAVEFORMATEXTENSIBLE*)g_auFmt;
        int valid = ex->Samples.wValidBitsPerSample ? ex->Samples.wValidBitsPerSample : ex->Format.wBitsPerSample;
        // SubFormat Data1 is the WAVE tag: 3 = float, 1 = PCM (no ksmedia.h).
        if (ex->SubFormat.Data1 == 3) { isFloat = true; bytes = valid / 8; }
        else if (ex->SubFormat.Data1 == 1) bytes = valid / 8;
    }
    if (!nch || !sr || (bytes != 2 && bytes != 3 && bytes != 4)) {
        micTestFailed(L"Unsupported mic format from " + g_auDevName);
        return;
    }
    for (;;) {
        UINT32 frames = 0;
        HRESULT hNext = g_auCap->GetNextPacketSize(&frames);
        if (FAILED(hNext)) {
            // The client is dead, not merely empty: the endpoint was swapped
            // or the audio service restarted. Flag it - the UI tick reopens
            // capture instead of showing a frozen "no signal" forever.
            if (hNext == AUDCLNT_E_DEVICE_INVALIDATED ||
                    hNext == AUDCLNT_E_SERVICE_NOT_RUNNING) g_auInvalid = true;
            break;
        }
        if (!frames) break;
        BYTE* data = nullptr; UINT32 got = 0; DWORD flags = 0;
        HRESULT hBuf = g_auCap->GetBuffer(&data, &got, &flags, nullptr, nullptr);
        if (FAILED(hBuf) || !data) {
            if (hBuf == AUDCLNT_E_DEVICE_INVALIDATED ||
                    hBuf == AUDCLNT_E_SERVICE_NOT_RUNNING) g_auInvalid = true;
            break;
        }
        if (flags & AUDCLNT_BUFFERFLAGS_SILENT) {
            g_auSrc.insert(g_auSrc.end(), got, 0.f);
        } else {
            for (UINT32 i = 0; i < got; ++i) {
                double m = 0;
                for (UINT32 ch = 0; ch < nch; ++ch) {
                    const BYTE* s = data + ((size_t)i * nch + ch) * bytes;
                    float v = 0;
                    if (isFloat) { float f = 0; memcpy(&f, s, 4); v = f; }
                    else if (bytes == 2) { short q = 0; memcpy(&q, s, 2); v = q / 32768.f; }
                    else if (bytes == 4) { int q = 0; memcpy(&q, s, 4); v = (float)(q / 2147483648.0); }
                    else { int q = s[0] | (s[1] << 8) | (s[2] << 16); if (q & 0x800000) q |= ~0xFFFFFF; v = (float)(q / 8388608.0); }
                    m += v;
                }
                g_auSrc.push_back((float)(m / nch));
            }
        }
        g_auCap->ReleaseBuffer(got);
        g_auFrames += got;
        if (g_auSrc.size() > (size_t)sr * 2) { g_auSrc.clear(); g_auPos = 0; } // DSP stall guard
    }
    if (sr != 48000) {
        double step = (double)sr / 48000.0;
        while (g_auPos + 1 < (double)g_auSrc.size()) {
            size_t i0 = (size_t)g_auPos;
            double fr = g_auPos - i0;
            g_auAcc.push_back((float)(g_auSrc[i0] * (1 - fr) + g_auSrc[i0 + 1] * fr));
            g_auPos += step;
        }
        size_t drop = (size_t)g_auPos;
        if (drop) { g_auSrc.erase(g_auSrc.begin(), g_auSrc.begin() + drop); g_auPos -= drop; }
    } else {
        g_auAcc.insert(g_auAcc.end(), g_auSrc.begin(), g_auSrc.end());
        g_auSrc.clear();
    }
    while (g_auAcc.size() >= kMicSamp) {
        g_feedPath = 0;
        micFeedFloat(g_auAcc.data(), kMicSamp);
        g_auAcc.erase(g_auAcc.begin(), g_auAcc.begin() + kMicSamp);
    }
}
// The classic silent-PC trap: with CABLE Input as the Windows default
// output, every system sound pours into the cable and the user hears
// nothing — then blames the app. The app feeds CABLE itself; Windows'
// default must stay on real speakers. Checked on every rescan + startup.
static std::wstring defaultRenderName() {
    std::wstring out;
    IMMDeviceEnumerator* de = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_MMDeviceEnumerator, nullptr, CLSCTX_INPROC_SERVER,
            IID_IMMDeviceEnumerator, (void**)&de)) && de) {
        IMMDevice* d = nullptr;
        if (SUCCEEDED(de->GetDefaultAudioEndpoint(eRender, eConsole, &d)) && d) {
            IPropertyStore* ps = nullptr;
            if (SUCCEEDED(d->OpenPropertyStore(STGM_READ, &ps)) && ps) {
                PROPVARIANT v{}; PropVariantInit(&v);
                if (SUCCEEDED(ps->GetValue(PKEY_Device_FriendlyName, &v)) &&
                        v.vt == VT_LPWSTR && v.pwszVal)
                    out = v.pwszVal;
                PropVariantClear(&v);
                ps->Release();
            }
            d->Release();
        }
        de->Release();
    }
    return out;
}
static void warnIfCableDefault() {
    g_stickyWarn.clear();
    if (defaultRenderName().find(L"CABLE") != std::wstring::npos)
        g_stickyWarn = L"Windows plays all sound into CABLE Input \u2014 you hear nothing. Set your real speakers as the Windows default output; this app already feeds CABLE itself.";
    // Mirror trap on the input side: with CABLE Output as the Windows
    // default *recording* device, "Default Microphone" captures this app's
    // own cable instead of your voice — a silent closed loop that looks
    // exactly like "CABLE doesn't work". Same check, same guidance.
    // Already resolved by the user (a specific real mic is selected)? Then
    // the Windows default no longer affects them — don't nag.
    std::wstring micSel = g_micSrc ? goldComboTextW(g_micSrc) : L"";
    bool micUsesDefault = micSel.empty() ||
        micSel.find(L"Default") != std::wstring::npos ||
        micSel.find(L"CABLE") != std::wstring::npos;
    // The capture path never follows the Windows default onto the cable (see
    // startWasapiCapture), so when a real microphone exists this is only a
    // heads-up about other apps, not a broken microphone here.
    std::wstring realMic;
    if (micUsesDefault) {
        auto eps = enumMmEndpoints(eCapture);
        for (auto& p : eps)
            if (!p.second.empty() && !micLooksVirtual(p.first)) {
                realMic = p.first;
                break;
            }
        if (realMic.empty())
            for (auto& p : eps)
                if (!p.second.empty() && p.first.find(L"CABLE") == std::wstring::npos) {
                    realMic = p.first;
                    break;
                }
    }
    bool advisory = false;
    IMMDeviceEnumerator* de2 = nullptr;
    // Already handled: the capture path skipped the cable and picked a real mic.
    if (micUsesDefault && g_micAutoAvoid.empty() && SUCCEEDED(CoCreateInstance(CLSID_MMDeviceEnumerator, nullptr, CLSCTX_INPROC_SERVER,
            IID_IMMDeviceEnumerator, (void**)&de2)) && de2) {
        IMMDevice* d = nullptr;
        if (SUCCEEDED(de2->GetDefaultAudioEndpoint(eCapture, eConsole, &d)) && d) {
            IPropertyStore* ps = nullptr;
            if (SUCCEEDED(d->OpenPropertyStore(STGM_READ, &ps)) && ps) {
                PROPVARIANT v{}; PropVariantInit(&v);
                if (SUCCEEDED(ps->GetValue(PKEY_Device_FriendlyName, &v)) &&
                        v.vt == VT_LPWSTR && v.pwszVal &&
                        std::wstring(v.pwszVal).find(L"CABLE") != std::wstring::npos) {
                    if (!g_stickyWarn.empty()) g_stickyWarn += L" ";
                    // A real mic exists and the capture path now skips the
                    // cable, so this is advice for other apps, not an error.
                    if (!realMic.empty()) {
                        // This is the recommended configuration, not a fault:
                        // other apps capture CABLE Output while this app
                        // captures the real mic and feeds CABLE Input. Record
                        // it in the log and leave the status line alone - a
                        // red "Error" on the normal virtual-mic setup reads as
                        // a broken product, which is exactly how it was taken.
                        advisory = true;
                        actLog(L"mic: Windows default is CABLE Output, capturing %ls (expected for the virtual-mic flow)",
                            realMic.c_str());
                    } else {
                        g_stickyWarn += L"Windows' default microphone IS CABLE Output \u2014 the app hears its own cable, not your voice. Set your real mic as the Windows default recording device, or pick it in the Microphone box.";
                    }
                }
                PropVariantClear(&v);
                ps->Release();
            }
            d->Release();
        }
        de2->Release();
    }
    // Publish (or clear) the sticky state through the normal path so the
    // line always reflects reality after a rescan/startup.
    // Red only when something is genuinely broken: the user hears nothing, or
    // there is no real microphone left to capture.
    bool renderBad = g_stickyWarn.find(L"plays all sound") != std::wstring::npos;
    if (!g_stickyWarn.empty()) setStatus(advisory && !renderBad, g_stickyWarn);
    else if (g_status) { /* leave current line; next ok will show clean */ }
}
// Friendly name of an already-open device (for "which mic did I get" notices).
static std::wstring devFriendly(IMMDevice* dev) {
    std::wstring out;
    if (!dev) return out;
    IPropertyStore* ps = nullptr;
    if (SUCCEEDED(dev->OpenPropertyStore(STGM_READ, &ps)) && ps) {
        PROPVARIANT v{}; PropVariantInit(&v);
        if (SUCCEEDED(ps->GetValue(PKEY_Device_FriendlyName, &v)) &&
                v.vt == VT_LPWSTR && v.pwszVal)
            out = v.pwszVal;
        PropVariantClear(&v);
        ps->Release();
    }
    return out;
}

// ---- microphone endpoint mute state --------------------------------------
// Exact digital zeros from a live mic mean one of two things: Windows has the
// endpoint muted, or nothing is plugged in / there is no capsule. The endpoint
// knows which, so ask it (IAudioEndpointVolume::GetMute) instead of guessing.
// Returns 1 = muted, 0 = unmuted, -1 = could not tell (device gone/unknown).
// Cached for 750 ms: the caller is the 33 ms UI timer.
// Activates the volume interface of a capture endpoint by friendly name.
// The caller owns COM on this thread and must Release() the result.
// Is this the picker's "use whatever Windows has" entry rather than a device
// name? No endpoint is called "Default Microphone", so it can never match by
// name; it has to go through the default endpoint instead.
static bool micNameIsDefault(const std::wstring& name) {
    return name.empty() || lstrcmpiW(name.c_str(), L"Default Microphone") == 0;
}

static IAudioEndpointVolume* micEndpointVolume(const std::wstring& name) {
    IMMDeviceEnumerator* de = nullptr;
    if (FAILED(CoCreateInstance(CLSID_MMDeviceEnumerator, nullptr,
            CLSCTX_INPROC_SERVER, IID_IMMDeviceEnumerator, (void**)&de)) || !de)
        return nullptr;
    IAudioEndpointVolume* vol = nullptr;
    if (micNameIsDefault(name)) {
        // Same role the capture path uses for "Windows default". Without this
        // the Unmute action failed with "could not unmute" whenever capture
        // was stopped and the picker still said "Default Microphone".
        IMMDevice* def = nullptr;
        if (SUCCEEDED(de->GetDefaultAudioEndpoint(eCapture, eConsole, &def)) && def) {
            def->Activate(IID_IAudioEndpointVolume, CLSCTX_ALL, nullptr, (void**)&vol);
            def->Release();
        }
        de->Release();
        return vol;
    }
    IMMDeviceCollection* col = nullptr;
    if (SUCCEEDED(de->EnumAudioEndpoints(eCapture, DEVICE_STATE_ACTIVE, &col)) && col) {
        UINT n = 0;
        if (SUCCEEDED(col->GetCount(&n))) {
            for (UINT i = 0; i < n && !vol; ++i) {
                IMMDevice* d = nullptr;
                if (FAILED(col->Item(i, &d)) || !d) continue;
                // Match the endpoint this app is capturing by name; no match
                // (unplugged/renamed) stays unknown on purpose.
                if (devFriendly(d) == name)
                    d->Activate(IID_IAudioEndpointVolume, CLSCTX_ALL, nullptr, (void**)&vol);
                d->Release();
            }
        }
        col->Release();
    }
    de->Release();
    return vol;
}

static int micMuteState(const std::wstring& name, float* volOut = nullptr) {
    static std::wstring s_name;
    static int s_state = -1;
    static float s_vol = -1.f;
    static DWORD s_at = 0;
    DWORD now = GetTickCount();
    if (g_micMuteBust) { g_micMuteBust = false; s_at = 0; }
    if (s_at && s_name == name && now - s_at < 750) {
        if (volOut) *volOut = s_vol;
        return s_state;
    }
    s_name = name; s_at = now; s_state = -1; s_vol = -1.f;
    bool needUninit = SUCCEEDED(CoInitializeEx(nullptr,
        COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE));
    if (IAudioEndpointVolume* vol = micEndpointVolume(name)) {
        BOOL m = FALSE;
        if (SUCCEEDED(vol->GetMute(&m))) s_state = m ? 1 : 0;
        // Volume matters too: 0% produces the same digital zeros as a mute.
        float v = -1.f;
        if (SUCCEEDED(vol->GetMasterVolumeLevelScalar(&v))) s_vol = v;
        vol->Release();
    }
    if (needUninit) CoUninitialize();
    if (volOut) *volOut = s_vol;
    return s_state;
}

// Clears Windows' mute on the endpoint the app is using: the "Unmute" action
// on the microphone page. Returns true when the endpoint reports unmuted.
// A capture started while Windows has the endpoint muted can only ever open
// silent, and the user asked for the session to begin unmuted: clear the mute
// once per capture start and say so. A later manual mute is left alone.
static void micStartUnmuted(const std::wstring& dev) {
    if (dev.empty()) return;
    float vol = -1.f;
    if (micMuteState(dev, &vol) != 1) return;
    g_micMuteBust = true;
    if (micSetUnmuted(dev)) {
        // Put back what the capture cleared once it stops (see stopMicTest).
        g_sess.muteClearedOn(dev);
        setStatus(true, L"Unmuted " + dev + L" in Windows (it was muted when capture started)");
    }
}
// Restores a Windows mute that opening the microphone cleared, so a test (or a
// live feed) does not leave the endpoint unmuted after it stops. "When needed"
// is exactly that case: a microphone the user had already unmuted is left
// alone, and an internal reopen hands the clear straight to the next session.
static void micRestoreClearedMute() {
    std::wstring dev; // never empty (see micStartUnmuted)
    if (!g_sess.takeClearedMute(dev)) return;
    g_micMuteBust = true; // read the endpoint again, not the cached state
    if (!micSetMuteState(dev, true)) return;
    // Say it now - paths that end a test without a message (leaving the mic
    // page, the disable tick, quitting) keep this line - and arm it for the
    // message the ending path posts next (see setStatusUi).
    setStatus(true, L"Muted " + dev + L" in Windows again \u2014 the test has ended");
    g_sess.muteNote = L"muted " + dev + L" again";
}

// Sets or clears Windows' mute on one endpoint. Both directions live here:
// the microphone page's control is a toggle, so it needs the mute too, not
// just the repair path that only ever cleared it.
static bool micSetMuteState(const std::wstring& name, bool mute) {
    bool needUninit = SUCCEEDED(CoInitializeEx(nullptr,
        COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE));
    bool ok = false;
    if (IAudioEndpointVolume* vol = micEndpointVolume(name)) {
        ok = SUCCEEDED(vol->SetMute(mute ? TRUE : FALSE, nullptr));
        vol->Release();
    }
    if (needUninit) CoUninitialize();
    actLog(L"mic: %ls %ls -> %ls", mute ? L"mute" : L"unmute", name.c_str(),
        ok ? L"ok" : L"failed");
    return ok;
}
static bool micSetUnmuted(const std::wstring& name) { return micSetMuteState(name, false); }

// ---- VB-CABLE one-click install (download + elevated setup) ----
// VB-CABLE is donationware by VB-Audio (not bundled: license forbids
// redistribution). The button used to open their page and leave the user
// to do the rest; now it downloads the official driver pack, extracts it,
// and launches the setup elevated. The setup itself is interactive
// (VB-Audio requires clicking "Install Driver") and needs a reboot after.
static constexpr UINT WM_CABLE = WM_APP + 44; // +42 tray, +43 2nd-instance restore
static bool g_cableBusy = false;
static bool isCableInstalled() {
    UINT nOut = waveOutGetNumDevs();
    for (UINT i = 0; i < nOut; ++i) {
        WAVEOUTCAPS c{};
        if (waveOutGetDevCaps(i, &c, sizeof c) == MMSYSERR_NOERROR && wcsstr(c.szPname, L"CABLE"))
            return true;
    }
    UINT nIn = waveInGetNumDevs();
    for (UINT i = 0; i < nIn; ++i) {
        WAVEINCAPS c{};
        if (waveInGetDevCaps(i, &c, sizeof c) == MMSYSERR_NOERROR && wcsstr(c.szPname, L"CABLE"))
            return true;
    }
    return false;
}
static void updateCableButton() {
    if (g_btnCableInstall)
        SetWindowText(g_btnCableInstall, isCableInstalled()
            ? L"Reinstall VB-CABLE\u2026" : L"Install VB-CABLE\u2026");
}
// Image file picker (PNG / GIF / BMP via WIC; GIF = first frame).
// Returns empty on cancel.
static std::wstring pickImageFile(HWND owner) {
    wchar_t file[MAX_PATH] = {};
    OPENFILENAME ofn{};
    ofn.lStructSize = sizeof ofn;
    ofn.hwndOwner = owner;
    ofn.lpstrFilter =
        L"Images (*.png,*.gif,*.bmp,*.jpg)\0*.png;*.gif;*.bmp;*.jpg;*.jpeg\0"
        L"PNG (*.png)\0*.png\0"
        L"GIF (*.gif)\0*.gif\0"
        L"Bitmaps (*.bmp)\0*.bmp\0"
        L"All files (*.*)\0*.*\0";
    ofn.lpstrFile = file;
    ofn.nMaxFile = MAX_PATH;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;
    ofn.lpstrTitle = L"Choose an image (PNG / GIF / BMP)";
    if (!GetOpenFileName(&ofn)) return L"";
    return file;
}
static std::wstring baseName(const std::wstring& p) {
    size_t b = p.find_last_of(L"\\/");
    std::wstring n = (b == std::wstring::npos) ? p : p.substr(b + 1);
    if (n.size() > 34) n = n.substr(0, 32) + L"\u2026";
    return n;
}
// Built-in Replace backdrops, generated once at startup and compiled into
// the binary — part of the software, never an external file that can move
// or be deleted. 0 emerald studio, 1 midnight office, 2 warm sunset.
static gtx::Image makeBuiltinBg(int which) {
    const int W = 640, H = 360;
    gtx::Image img; img.w = W; img.h = H; img.px.resize((size_t)W * H * 3);
    auto soft = [](float t) { t = std::clamp(t, 0.f, 1.f); return t * t * (3 - 2 * t); };
    for (int y = 0; y < H; ++y) for (int x = 0; x < W; ++x) {
        float u = x / (float)(W - 1), v = y / (float)(H - 1);
        float r = 0, g = 0, b = 0;
        if (which == 0) { // Emerald Studio: green glow, Broadcast vibe
            float d = std::sqrt((u - .5f) * (u - .5f) * .7f + (v - .42f) * (v - .42f));
            float k = soft(1.f - d * 1.4f);
            r = 8 + 40 * k; g = 26 + 120 * k; b = 12 + 44 * k;
        } else if (which == 1) { // Midnight Office: navy + cool window glow
            float k = soft(1.f - v);
            r = 10 + 30 * (1 - k); g = 16 + 44 * (1 - k); b = 34 + 70 * (1 - k);
            float d1 = std::sqrt((u - .28f) * (u - .28f) + (v - .35f) * (v - .35f));
            float d2 = std::sqrt((u - .74f) * (u - .74f) + (v - .30f) * (v - .30f));
            float gl = soft(1.f - d1 * 3.f) * .8f + soft(1.f - d2 * 3.5f) * .7f;
            r += 120 * gl; g += 150 * gl; b += 190 * gl;
        } else { // Warm Sunset: violet top into an ember horizon + sun
            float k = soft(v * 1.15f);
            r = 30 + 170 * k; g = 16 + 180 * k * (1 - k); b = 70 - 40 * k;
            float s = soft(1.f - std::sqrt((u - .5f) * (u - .5f) + (v - .62f) * (v - .62f)) * 3.f);
            r += 90 * s; g += 50 * s; b += 10 * s;
        }
        auto* p = img.at(x, y);
        p[0] = (uint8_t)std::clamp(r, 0.f, 255.f);
        p[1] = (uint8_t)std::clamp(g, 0.f, 255.f);
        p[2] = (uint8_t)std::clamp(b, 0.f, 255.f);
    }
    return img;
}
static const wchar_t* kBgNames[] = {
    L"Background: Emerald Studio", L"Background: Midnight Office",
    L"Background: Warm Sunset", L"Background: Custom file\u2026", L"Background: none (blur)"
};
// Replace-mode background image: the tick feeds g_bgImage to the engine
// (falls back to blur when empty, per engine default).
static void pickBackgroundImage(HWND hw) {
    std::wstring p = pickImageFile(hw);
    if (p.empty()) { goldComboSetSel(g_bgSrc, g_bgSel); return; } // cancelled
    gtx::Image img = gtx::loadImageFileW(p);
    if (img.empty()) {
        setStatus(false, L"Could not read that image \u2014 try PNG / GIF / BMP");
        goldComboSetSel(g_bgSrc, g_bgSel);
        return;
    }
    g_bgImage = img; g_bgPath = p; g_bgSel = 3;
    goldComboSetSel(g_bgSrc, 3);
    savePrefs();
    setStatus(true, (L"Background set: " + baseName(p)).c_str());
}
// Background-image combo committed: built-in, custom-file picker, or none.
static void applyBgSelection(HWND hw) {
    std::wstring t = goldComboTextW(g_bgSrc);
    if (t == kBgNames[3]) { pickBackgroundImage(hw); return; }
    if (t == kBgNames[4]) {
        g_bgSel = 4; g_bgImage = gtx::Image{}; g_bgPath.clear();
        savePrefs();
        setStatus(true, L"Background cleared \u2014 Replace falls back to blur");
        return;
    }
    for (int i = 0; i < 3; ++i)
        if (t == kBgNames[i]) {
            g_bgSel = i; g_bgImage = g_builtinBg[i];
            savePrefs();
            setStatus(true, kBgNames[i]); // already "Background: ..." prefixed
            return;
        }
    goldComboSetSel(g_bgSrc, g_bgSel); // unknown text: revert, never strand
}
// Watermark overlay: loads the BMP now; Opacity 0 hides it again.
// Move it by dragging it in the preview; Opacity/Size sliders adjust it.
// The Clear button beside it drops the image entirely (back to no mark).
static void clearWatermarkImage() {
    g_wmImage = gtx::Image{}; g_wmPath.clear();
    if (g_wmBtn) {
        SetWindowText(g_wmBtn, L"Choose watermark");
        InvalidateRect(g_wmBtn, nullptr, TRUE);
    }
    if (g_wmClearBtn) InvalidateRect(g_wmClearBtn, nullptr, TRUE);
    savePrefs();
    setStatus(true, L"Watermark cleared");
}
// Default spot for a mark: the lower-right corner, flush to the frame edge
// with a 3% margin, whatever the image's shape. The engine owns the math so
// the mark lands exactly where dragging it into that corner would leave it.
static void applyWatermarkCorner(int corner) {
    int fw = g_prevVw > 0 ? g_prevVw : 1920;
    int fh = g_prevVh > 0 ? g_prevVh : 1080;
    float scale = 0.05f + (g_wmSz ? slider01(g_wmSz) : 0.52f) * 0.25f;
    gtx::wmCornerFractions(g_wmImage, scale, corner, fw, fh, 0.03f, &g_wmX, &g_wmY);
}
// Text overlay: GDI renders the string into an RGB image whose alpha plane is
// the glyph coverage, so the engine blends it like a PNG. White glyphs with a
// soft black shadow stay readable over a bright camera. The reference height is
// fixed; the engine scales it to the frame, and a longer string simply gets a
// wider image instead of bigger glyphs. Runs only when the text changes.
static gtx::Image renderWatermarkText(const std::wstring& str) {
    gtx::Image out;
    if (str.empty()) return out;
    const int pad = 10;
    HDC dc = CreateCompatibleDC(nullptr);
    if (!dc) return out;
    HFONT font = CreateFontW(-96, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY,
        DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
    HGDIOBJ oldFont = SelectObject(dc, font);
    SIZE sz{};
    GetTextExtentPoint32W(dc, str.c_str(), (int)str.size(), &sz);
    int w = sz.cx + pad * 2, h = sz.cy + pad * 2;
    gtx::Image mask;
    HBITMAP bmp = nullptr;
    if (w >= 8 && h >= 8 && w <= 4096 && h <= 1024) {
        BITMAPINFO bi{};
        bi.bmiHeader.biSize = sizeof bi.bmiHeader;
        bi.bmiHeader.biWidth = w;
        bi.bmiHeader.biHeight = -h; // top-down
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        bi.bmiHeader.biCompression = BI_RGB;
        void* bits = nullptr;
        bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (bmp && bits) {
            HGDIOBJ oldBmp = SelectObject(dc, bmp);
            memset(bits, 0, (size_t)w * h * 4);
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, RGB(255, 255, 255));
            TextOutW(dc, pad, pad, str.c_str(), (int)str.size());
            GdiFlush();
            const uint8_t* px = (const uint8_t*)bits;
            mask.w = w; mask.h = h;
            mask.px.assign((size_t)w * h * 3, 0);
            for (size_t i = 0; i < (size_t)w * h; ++i)
                mask.px[i * 3] = px[i * 4]; // coverage is written as grey
            SelectObject(dc, oldBmp);
        }
    }
    SelectObject(dc, oldFont);
    DeleteObject(font);
    if (bmp) DeleteObject(bmp);
    DeleteDC(dc);
    if (mask.empty()) return out;
    // Shadow then text in one RGBA overlay: the engine takes a single alpha
    // plane per overlay, so the two passes are composed here.
    const int sh = 4; // reference pixels: scales down with the mark
    out.w = mask.w; out.h = mask.h;
    out.px.assign((size_t)out.w * out.h * 3, 0);
    out.alpha.assign((size_t)out.w * out.h, 0);
    for (int y = 0; y < out.h; ++y)
        for (int x = 0; x < out.w; ++x) {
            float at = mask.px[((size_t)y * out.w + x) * 3] / 255.f;
            float as = 0.f;
            if (x >= sh && y >= sh)
                as = mask.px[((size_t)(y - sh) * out.w + (x - sh)) * 3] / 255.f * 0.55f;
            float a = at + as * (1.f - at);
            if (a <= 0.002f) continue;
            float v = 255.f * at / a; // white text over a black shadow
            size_t i = (size_t)y * out.w + x;
            out.px[i * 3] = out.px[i * 3 + 1] = out.px[i * 3 + 2] =
                (uint8_t)std::clamp(v, 0.f, 255.f);
            out.alpha[i] = (uint8_t)std::clamp(a * 255.f, 0.f, 255.f);
        }
    return out;
}
// Text default: the lower-left corner, mirrored from the image mark's
// lower-right so both can be on screen at once without colliding.
static void applyWatermarkTextCorner(int corner) {
    int fw = g_prevVw > 0 ? g_prevVw : 1920;
    int fh = g_prevVh > 0 ? g_prevVh : 1080;
    gtx::wmTextCornerFractions(g_wmTextImage, kWatermarkTextHeight, corner, fw, fh,
        0.03f, &g_wmTextX, &g_wmTextY);
}
// Called on every edit: re-render (only the string is saved, fonts are not)
// and keep the spot the user dragged it to; a first string starts in its corner.
static void applyWatermarkText(const std::wstring& s) {
    bool wasEmpty = g_wmTextImage.empty();
    g_wmText = s;
    g_wmTextImage = renderWatermarkText(s);
    if (wasEmpty && !g_wmTextImage.empty()) applyWatermarkTextCorner(2);
    savePrefs();
    if (wasEmpty && !g_wmTextImage.empty())
        setStatus(true, L"Watermark text added \u2014 drag it in the preview; double-click resets the corner");
    else if (!wasEmpty && g_wmTextImage.empty())
        setStatus(true, L"Watermark text cleared");
}
static void pickWatermarkImage(HWND hw) {
    std::wstring p = pickImageFile(hw);
    if (p.empty()) return;
    gtx::Image img = gtx::loadImageFileW(p);
    if (img.empty()) { setStatus(false, L"Could not read that image \u2014 try PNG / GIF / BMP"); return; }
    bool first = g_wmImage.empty();
    g_wmImage = img; g_wmPath = p;
    // A brand-new mark starts in the default lower-right corner; replacing an
    // existing one keeps the spot the user dragged it to (and the old mark
    // was placed for the same corner anyway).
    if (first) applyWatermarkCorner(3);
    SetWindowText(g_wmBtn, (L"Watermark: " + baseName(p)).c_str());
    InvalidateRect(g_wmBtn, nullptr, TRUE);
    savePrefs();
    setStatus(true, first
        ? L"Watermark set \u2014 drag it in the preview; double-click resets the corner"
        : L"Watermark set \u2014 drag it in the preview to move it");
}
static std::wstring cableWorkDir() {
    wchar_t tmp[MAX_PATH] = {};
    DWORD n = GetTempPath(MAX_PATH, tmp);
    std::wstring d = (n && n < MAX_PATH) ? tmp : L"C:\\Windows\\Temp\\";
    if (!d.empty() && d.back() != L'\\') d += L'\\';
    return d + L"ZanpharBroadcaster";
}
static bool runHidden(const std::wstring& cmd, DWORD timeoutMs) {
    STARTUPINFOW si{}; si.cb = sizeof si;
    si.dwFlags = STARTF_USESHOWWINDOW; si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    std::wstring m = cmd;
    if (!CreateProcessW(nullptr, m.data(), nullptr, nullptr, FALSE,
            CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi))
        return false;
    DWORD r = WaitForSingleObject(pi.hProcess, timeoutMs);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
    return r != WAIT_TIMEOUT && code == 0;
}
// SHA-256 of a file as lowercase hex; empty when the file cannot be read or
// hashed. The VB-CABLE pack goes to an elevated setup straight after the
// download, so its bytes are checked first: a changed file on that server must
// not become an administrator prompt on a user's machine.
static std::wstring sha256FileHex(const std::wstring& path) {
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
        OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (f == INVALID_HANDLE_VALUE) return std::wstring();
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE h = nullptr;
    std::vector<UCHAR> obj, digest;
    DWORD len = 0, objLen = 0, got = 0;
    bool ok = BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) >= 0;
    if (ok) ok = BCryptGetProperty(alg, BCRYPT_HASH_LENGTH, (PUCHAR)&len, sizeof len, &got, 0) >= 0;
    if (ok) digest.resize(len);
    if (ok) ok = BCryptGetProperty(alg, BCRYPT_OBJECT_LENGTH, (PUCHAR)&objLen, sizeof objLen, &got, 0) >= 0;
    if (ok) {
        obj.resize(objLen);
        ok = BCryptCreateHash(alg, &h, obj.data(), objLen, nullptr, 0, 0) >= 0;
    }
    if (ok) {
        std::vector<UCHAR> buf(256 * 1024);
        DWORD read = 0;
        while (ReadFile(f, buf.data(), (DWORD)buf.size(), &read, nullptr) && read > 0)
            if (BCryptHashData(h, buf.data(), read, 0) < 0) { ok = false; break; }
    }
    if (ok) ok = BCryptFinishHash(h, digest.data(), (ULONG)digest.size(), 0) >= 0;
    if (h) BCryptDestroyHash(h);
    if (alg) BCryptCloseAlgorithmProvider(alg, 0);
    CloseHandle(f);
    if (!ok) return std::wstring();
    std::wstring hex;
    hex.reserve(digest.size() * 2);
    for (UCHAR b : digest) { wchar_t t[3]{}; swprintf_s(t, L"%02x", b); hex += t; }
    return hex;
}
// Signer name of a file whose Authenticode signature verifies, empty when the
// signature is absent, invalid or untrusted. Used for the VB-CABLE pack: when
// vb-audio.com updates it, the hash this build pins no longer matches, and the
// signature is what says the new file still comes from VB-Audio.
static std::wstring authenticodeSigner(const std::wstring& path) {
    WINTRUST_FILE_INFO fi{};
    fi.cbStruct = sizeof fi;
    fi.pcwszFilePath = path.c_str();
    GUID policy = WINTRUST_ACTION_GENERIC_VERIFY_V2;
    WINTRUST_DATA wd{};
    wd.cbStruct = sizeof wd;
    wd.dwUIChoice = WTD_UI_NONE;
    wd.fdwRevocationChecks = WTD_REVOKE_NONE; // works without a network round trip
    wd.dwUnionChoice = WTD_CHOICE_FILE;
    wd.pFile = &fi;
    wd.dwStateAction = WTD_STATEACTION_VERIFY;
    LONG st = WinVerifyTrust(nullptr, &policy, &wd);
    wd.dwStateAction = WTD_STATEACTION_CLOSE;
    WinVerifyTrust(nullptr, &policy, &wd);
    if (st != ERROR_SUCCESS) return std::wstring();
    HCERTSTORE store = nullptr;
    HCRYPTMSG msg = nullptr;
    DWORD enc = 0, cont = 0, fmt = 0;
    if (!CryptQueryObject(CERT_QUERY_OBJECT_FILE, path.c_str(),
            CERT_QUERY_CONTENT_FLAG_PKCS7_SIGNED_EMBED, CERT_QUERY_FORMAT_FLAG_BINARY,
            0, &enc, &cont, &fmt, &store, &msg, nullptr))
        return std::wstring();
    std::wstring name;
    DWORD len = 0;
    if (CryptMsgGetParam(msg, CMSG_SIGNER_INFO_PARAM, 0, nullptr, &len) && len) {
        std::vector<BYTE> buf(len);
        if (CryptMsgGetParam(msg, CMSG_SIGNER_INFO_PARAM, 0, buf.data(), &len)) {
            auto* si = reinterpret_cast<CMSG_SIGNER_INFO*>(buf.data());
            CERT_INFO ci{};
            ci.Issuer = si->Issuer;
            ci.SerialNumber = si->SerialNumber;
            PCCERT_CONTEXT cert = CertFindCertificateInStore(store,
                X509_ASN_ENCODING | PKCS_7_ASN_ENCODING, 0, CERT_FIND_SUBJECT_CERT, &ci, nullptr);
            if (cert) {
                wchar_t subj[512]{};
                if (CertGetNameStringW(cert, CERT_NAME_SIMPLE_DISPLAY_TYPE, 0, nullptr,
                        subj, (DWORD)std::size(subj)) > 1)
                    name = subj;
                CertFreeCertificateContext(cert);
            }
        }
    }
    if (msg) CryptMsgClose(msg);
    if (store) CertCloseStore(store, 0);
    return name;
}
// The pack's publishers: VB-Audio is Vincent Burel's business, so his name is
// what the certificate carries.
static bool signerIsVbAudio(const std::wstring& signer) {
    if (signer.empty()) return false;
    std::wstring s;
    s.reserve(signer.size());
    for (wchar_t c : signer) s += (wchar_t)towlower(c);
    return s.find(L"burel") != std::wstring::npos
        || s.find(L"vb-audio") != std::wstring::npos;
}
// Shared download/extract step: install, remove and repair all start from the
// official pack because it carries the .inf files pnputil needs. prog() gets
// the legacy progress codes (1 = downloading, 3 = extracting).
// Returns 0 = ok, 1 = download failed, 2 = unpack failed / setup missing,
// 3 = neither the pinned hash nor a VB-Audio signature could vouch for it.
static int cableFetchPack(const std::function<void(int)>& prog, std::wstring* dirOut,
        std::wstring* setupOut) {
    prog(1); // downloading
    std::wstring dir = cableWorkDir();
    CreateDirectoryW(dir.c_str(), nullptr);
    std::wstring zip = dir + L"\\VBCABLE_Driver_Pack45.zip";
    struct CablePack { const wchar_t* url; const wchar_t* sha256; };
    // The official packs as published on 11 December 2026. A different hash
    // means the file on vb-audio.com changed - an update, or something worse.
    // Either way it is not the file this build was tested with, so it is not
    // started as administrator; the user installs it by hand instead.
    const CablePack packs[] = {
        { L"https://download.vb-audio.com/Download_CABLE/VBCABLE_Driver_Pack45.zip",
          L"b950e39f01af1d04ea623c8f6d8eb9b6ea5c477c637295fabf20631c85116bfb" },
        { L"https://download.vb-audio.com/Download_CABLE/VBCABLE_Driver_Pack43.zip",
          L"66fd0a4d9f4896ff41632b7e3d53892c085c4561f53e8ae8d0f0bc10eedd1cdd" },
    };
    HRESULT dl = E_FAIL;
    bool hashPinned = false; // the bytes are the ones this build was tested with
    for (const CablePack& pack : packs) {
        DeleteFileW(zip.c_str());
        dl = URLDownloadToFileW(nullptr, pack.url, zip.c_str(), 0, nullptr);
        if (FAILED(dl)) continue;
        std::wstring got = sha256FileHex(zip);
        if (got == pack.sha256) { hashPinned = true; break; }
        // A new pack on the server is expected now and then. Keep it: the
        // setup's own signature decides below, so the button keeps working.
        actLog(L"vb-cable: %ls downloaded with SHA-256 %ls, expected %ls - checking its signature",
            pack.url, got.c_str(), pack.sha256);
        break;
    }
    if (FAILED(dl)) return 1;
    prog(3); // extracting
    std::wstring cmd = L"powershell -NoProfile -ExecutionPolicy Bypass -Command \"Expand-Archive -LiteralPath '"
        + zip + L"' -DestinationPath '" + dir + L"' -Force\"";
    bool unzipped = runHidden(cmd, 60000);
    // Locate the setup (64-bit first, then 32-bit, then any *Setup*.exe).
    std::wstring setup;
    for (auto nm : { L"\\VBCABLE_Setup_x64.exe", L"\\VBCABLE_Setup.exe" }) {
        std::wstring p = dir + nm;
        if (GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES) { setup = p; break; }
    }
    if (setup.empty()) {
        WIN32_FIND_DATAW fd{};
        HANDLE fh = FindFirstFileW((dir + L"\\*Setup*.exe").c_str(), &fd);
        if (fh != INVALID_HANDLE_VALUE) { setup = dir + L"\\" + fd.cFileName; FindClose(fh); }
    }
    if (!unzipped || setup.empty()) return 2;
    // Not the pinned bytes: the elevated setup must still be VB-Audio's own.
    // A verified publisher signature is what lets the button survive a pack
    // update; anything else is refused and the user installs it by hand.
    if (!hashPinned) {
        std::wstring signer = authenticodeSigner(setup);
        if (!signerIsVbAudio(signer)) {
            actLog(L"vb-cable: pack is not the one this build pins, and its setup signer is "
                L"'%ls' - not running it", signer.empty() ? L"absent or invalid" : signer.c_str());
            return 3;
        }
        actLog(L"vb-cable: newer pack (hash not pinned yet), setup signed by '%ls' - running it",
            signer.c_str());
    }
    if (dirOut) *dirOut = dir;
    if (setupOut) *setupOut = setup;
    return 0;
}
static void cableInstallThread(HWND hw) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    std::wstring dir, setup;
    int fetched = cableFetchPack([hw](int stage) { PostMessage(hw, WM_CABLE, stage, 0); }, &dir, &setup);
    if (fetched == 1) { PostMessage(hw, WM_CABLE, 2, 0); CoUninitialize(); return; }
    if (fetched == 3) { PostMessage(hw, WM_CABLE, 8, 0); CoUninitialize(); return; }
    if (fetched != 0) { PostMessage(hw, WM_CABLE, 4, 0); CoUninitialize(); return; }
    PostMessage(hw, WM_CABLE, 5, 0); // launching setup (UAC)
    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof sei;
    sei.fMask = SEE_MASK_NOCLOSEPROCESS;
    sei.hwnd = hw;
    sei.lpVerb = L"runas"; // VB driver install requires administrator
    sei.lpFile = setup.c_str();
    sei.lpDirectory = dir.c_str();
    sei.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&sei) || !sei.hProcess) {
        DWORD e = GetLastError();
        // 1223 = user declined the UAC prompt: not an error to shout about.
        PostMessage(hw, WM_CABLE, (e == ERROR_CANCELLED) ? 7 : 4, 0);
        CoUninitialize();
        return;
    }
    // Wait for the setup to exit (user clicks through it), then report
    // whether CABLE appeared. Cap the wait at 10 minutes; the timer's
    // WM_DEVICECHANGE rescan also picks the device up live either way.
    WaitForSingleObject(sei.hProcess, 10 * 60 * 1000);
    CloseHandle(sei.hProcess);
    PostMessage(hw, WM_CABLE, isCableInstalled() ? 6 : 7, 0);
    CoUninitialize();
}

// ---- Virtual device drivers: install / remove / repair ----
// Two drivers make the Broadcast-style devices real:
//   audio - VB-CABLE (third-party, downloaded from VB-Audio): we feed
//           "CABLE Input"; calls and streaming apps capture "CABLE Output".
//   video - ZanpharVcam.dll (DirectShow source filter) + ZanpharVcamMF.dll
//           (Media Foundation virtual camera) served from shared memory.
// Every action needs administrator rights at least once, so it runs on a
// worker thread and reports through WM_DRVPROG / WM_DRVDONE (the dialog and
// the status line follow along, even if the dialog was closed mid-way).
static constexpr UINT WM_DRVPROG = WM_APP + 45; // wParam = MAKEWPARAM(stage, op)
static constexpr UINT WM_DRVDONE = WM_APP + 46; // wParam = op, lParam = result
static constexpr UINT WM_OPENCAM = WM_APP + 47; // open the initial camera source
static constexpr UINT WM_CAMSYNC = WM_APP + 49; // lParam = std::wstring* (open source truth)
enum { kDrvAudioInstall = 0, kDrvAudioRemove = 1, kDrvAudioRepair = 2,
       kDrvVideoInstall = 3, kDrvVideoRemove = 4, kDrvVideoRepair = 5 };
enum { kDrvFail = 0, kDrvOk = 1, kDrvCancelled = 2, kDrvNoDownload = 3, kDrvNoFiles = 4,
       kDrvNotVisible = 5 };
// Worker stages (the VB-CABLE download/extract keep their legacy codes).
enum { kStageStart = 1, kStageExtract = 3, kStageSetup = 4, kStageAdmin = 5,
       kStageApply = 6, kStageVerify = 7 };
static bool g_drvBusy = false;
static std::wstring g_drvMsg = L"Pick an action \u2014 install, remove or repair each driver.";
// CLSIDs written by the camera DLLs (see zanphar_vcam.cpp / zanphar_vcammf.cpp).
static const wchar_t* kDsClsid = L"{E7B6D4A2-8C3F-4E5D-9A1B-2F7C4D8E6A01}";
static const wchar_t* kMfClsid = L"{B84D2F1A-3E5C-4A7B-9D2E-6F8A0B4C7D21}";
static std::wstring exeFolder() {
    wchar_t p[MAX_PATH]{};
    GetModuleFileNameW(nullptr, p, MAX_PATH);
    std::wstring s = p;
    size_t b = s.find_last_of(L'\\');
    return b == std::wstring::npos ? s : s.substr(0, b + 1);
}
static std::wstring exePath() {
    wchar_t p[MAX_PATH]{};
    GetModuleFileNameW(nullptr, p, MAX_PATH);
    return p;
}
static std::wstring exeSiblingFile(const wchar_t* name) {
    std::wstring p = exeFolder() + name;
    return GetFileAttributesW(p.c_str()) == INVALID_FILE_ATTRIBUTES ? L"" : p;
}
static std::wstring sysFile(const wchar_t* rel) {
    wchar_t win[MAX_PATH]{};
    UINT n = GetWindowsDirectoryW(win, MAX_PATH);
    std::wstring p = (n && n < MAX_PATH) ? win : L"C:\\Windows";
    return p + L"\\" + rel;
}
static bool regKeyExists(HKEY root, const std::wstring& path) {
    HKEY h{};
    LONG r = RegOpenKeyExW(root, path.c_str(), 0, KEY_READ, &h);
    if (r == ERROR_SUCCESS) RegCloseKey(h);
    return r == ERROR_SUCCESS;
}
static std::wstring regStringValue(HKEY root, const std::wstring& path) {
    HKEY h{};
    if (RegOpenKeyExW(root, path.c_str(), 0, KEY_READ, &h) != ERROR_SUCCESS) return L"";
    wchar_t buf[MAX_PATH * 2]{}; DWORD sz = (DWORD)sizeof buf, type = 0;
    LONG r = RegQueryValueExW(h, nullptr, nullptr, &type, (BYTE*)buf, &sz);
    RegCloseKey(h);
    if (r != ERROR_SUCCESS || (type != REG_SZ && type != REG_EXPAND_SZ)) return L"";
    return buf;
}
static std::wstring dsClsidKey() { return std::wstring(L"Software\\Classes\\CLSID\\") + kDsClsid; }
static std::wstring mfClsidKey() { return std::wstring(L"Software\\Classes\\CLSID\\") + kMfClsid; }
// Registered DLL path for a CLSID: HKLM first (Frame Server), then HKCU.
static std::wstring clsidDll(HKEY root, const std::wstring& key) {
    return regStringValue(root, key + L"\\InprocServer32");
}
static bool fileExistsAt(const std::wstring& p) {
    return !p.empty() && GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES;
}
static bool videoDshowRegistered() {
    return regKeyExists(HKEY_CURRENT_USER, dsClsidKey() + L"\\InprocServer32");
}
static bool videoMfRegistered() {
    return regKeyExists(HKEY_LOCAL_MACHINE, mfClsidKey() + L"\\InprocServer32") ||
           regKeyExists(HKEY_CURRENT_USER, mfClsidKey() + L"\\InprocServer32");
}
static bool videoDriverRegistered() { return videoDshowRegistered() || videoMfRegistered(); }
static std::wstring audioDriverStatus() {
    if (isCableInstalled()) return L"Installed \u2014 CABLE Input / CABLE Output are present";
    return L"Not installed \u2014 install it to get a virtual microphone for calls";
}
static std::wstring videoDriverStatus() {
    std::wstring ds = clsidDll(HKEY_CURRENT_USER, dsClsidKey());
    std::wstring mf = clsidDll(HKEY_LOCAL_MACHINE, mfClsidKey());
    if (mf.empty()) mf = clsidDll(HKEY_CURRENT_USER, mfClsidKey());
    bool dsOk = fileExistsAt(ds), mfOk = fileExistsAt(mf);
    if (!ds.empty() && !dsOk) return L"Broken \u2014 the registered filter DLL is missing (press Repair)";
    if (!mf.empty() && !mfOk) return L"Broken \u2014 the registered camera DLL is missing (press Repair)";
    if (dsOk && mfOk) return L"Installed \u2014 DirectShow + Media Foundation camera registered";
    if (dsOk) return L"Partly installed \u2014 DirectShow only (Repair adds the Media Foundation camera)";
    if (mfOk) return L"Partly installed \u2014 Media Foundation only (Repair adds the DirectShow filter)";
    return L"Not installed \u2014 install it to expose Zanphar Broadcaster Camera";
}
// Run a program elevated and wait for it. False = UAC declined or the process
// could not start (exitCode then holds GetLastError()); otherwise exitCode is
// the child's exit code.
static bool runElevatedWait(HWND owner, const std::wstring& file,
        const std::wstring& params, const std::wstring& dir,
        DWORD timeoutMs, DWORD* exitCode, bool show = false) {
    if (exitCode) *exitCode = (DWORD)-1;
    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof sei;
    sei.fMask = SEE_MASK_NOCLOSEPROCESS;
    sei.hwnd = owner;
    sei.lpVerb = L"runas";
    sei.lpFile = file.c_str();
    sei.lpParameters = params.empty() ? nullptr : params.c_str();
    sei.lpDirectory = dir.empty() ? nullptr : dir.c_str();
    sei.nShow = show ? SW_SHOWNORMAL : SW_HIDE;
    if (!ShellExecuteExW(&sei) || !sei.hProcess) {
        if (exitCode) *exitCode = GetLastError();
        return false;
    }
    if (WaitForSingleObject(sei.hProcess, timeoutMs) == WAIT_TIMEOUT) {
        TerminateProcess(sei.hProcess, 1);
        WaitForSingleObject(sei.hProcess, 5000);
    }
    DWORD code = 1;
    GetExitCodeProcess(sei.hProcess, &code);
    CloseHandle(sei.hProcess);
    if (exitCode) *exitCode = code;
    return true;
}
// PowerShell scripts are written as UTF-8 (with BOM) next to the driver pack
// and deleted after use: long one-liners on a command line are unreadable and
// break on quotes in the library path.
static bool writeScriptFile(const std::wstring& name, const std::wstring& body,
        std::wstring* out) {
    std::wstring dir = cableWorkDir();
    CreateDirectoryW(dir.c_str(), nullptr);
    std::wstring p = dir + L"\\" + name;
    FILE* f = _wfopen(p.c_str(), L"wb");
    if (!f) return false;
    const unsigned char bom[3] = {0xEF, 0xBB, 0xBF};
    fwrite(bom, 1, 3, f);
    int n = WideCharToMultiByte(CP_UTF8, 0, body.c_str(), (int)body.size(), nullptr, 0, nullptr, nullptr);
    if (n > 0) {
        std::string utf8((size_t)n, '\0');
        WideCharToMultiByte(CP_UTF8, 0, body.c_str(), (int)body.size(), utf8.data(), n, nullptr, nullptr);
        fwrite(utf8.data(), 1, utf8.size(), f);
    }
    fclose(f);
    if (out) *out = p;
    return true;
}
static bool runPowerShellScript(HWND owner, const std::wstring& name,
        const std::wstring& body, DWORD timeoutMs, DWORD* exitCode) {
    std::wstring path;
    if (!writeScriptFile(name, body, &path)) return false;
    std::wstring ps = sysFile(L"System32\\WindowsPowerShell\\v1.0\\powershell.exe");
    std::wstring params = L"-NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -File \"" + path + L"\"";
    bool ok = runElevatedWait(owner, ps, params, cableWorkDir(), timeoutMs, exitCode);
    DeleteFileW(path.c_str());
    return ok;
}
// pnputil's /enum-drivers labels are localized; the provider/original name and
// the published oemNN.inf are not, so the scripts match on those.
static const wchar_t* kCableRemovePs = LR"PS(
$ErrorActionPreference = 'SilentlyContinue'
$records = ((pnputil /enum-drivers) -join "`n") -split "`r?`n`r?`n"
$infs = @()
foreach ($r in $records) {
    if ($r -match '(?i)vb-audio|vbmmecable|vbcable') {
        $m = [regex]::Match($r, '(?i)\b(oem\d+\.inf)\b')
        if ($m.Success) { $infs += $m.Groups[1].Value }
    }
}
$infs = $infs | Select-Object -Unique
foreach ($inf in $infs) { pnputil /delete-driver $inf /uninstall /force }
Get-PnpDevice -PresentOnly | Where-Object { $_.Class -eq 'MEDIA' -and $_.FriendlyName -like '*CABLE*' } | ForEach-Object {
    pnputil /remove-device $_.InstanceId
}
exit 0
)PS";
static const wchar_t* kCableRepairPs = LR"PS(
$ErrorActionPreference = 'SilentlyContinue'
pnputil /add-driver "@DIR@\*.inf" /install /subdirs
Start-Sleep -Milliseconds 1500
Get-PnpDevice -PresentOnly | Where-Object { $_.Class -eq 'MEDIA' -and $_.FriendlyName -like '*CABLE*' } | ForEach-Object {
    Disable-PnpDevice -InstanceId $_.InstanceId -Confirm:$false
    Enable-PnpDevice -InstanceId $_.InstanceId -Confirm:$false
}
exit 0
)PS";
static std::wstring drvStageText(int stage, int op) {
    bool audio = (op <= kDrvAudioRepair);
    switch (stage) {
    case 1:
        if (!audio) return L"Starting\u2026";
        // Only install/repair fetch the pack; removal runs a local script, so
        // it used to claim "Downloading the VB-CABLE driver pack" while it was
        // actually deleting the driver.
        return (op == kDrvAudioInstall || op == kDrvAudioRepair)
            ? L"Downloading the VB-CABLE driver pack\u2026"
            : L"Removing the VB-CABLE driver\u2026";
    case kStageExtract: return L"Extracting the VB-CABLE driver pack\u2026";
    case kStageSetup: return L"VB-CABLE setup is open \u2014 click Install Driver, then reboot";
    case kStageAdmin:
        return audio ? L"Waiting for the administrator prompt\u2026"
                     : L"Waiting for the administrator prompt (one-time registration)\u2026";
    case kStageApply:
        return audio ? L"Reinstalling the VB-CABLE driver\u2026"
                     : L"Registering the virtual camera driver\u2026";
    case kStageVerify: return L"Checking the driver\u2026";
    default: return L"Working\u2026";
    }
}
static std::wstring drvDoneText(int op, int result) {
    if (result == kDrvCancelled) return L"Cancelled at the administrator prompt \u2014 nothing changed";
    if (result == kDrvNoDownload)
        return L"Could not download the VB-CABLE pack \u2014 check your internet, or get it at vb-audio.com/Cable";
    if (result == kDrvNoFiles)
        return L"ZanpharVcam.dll / ZanpharVcamMF.dll are missing next to the app \u2014 reinstall it, then retry";
    if (result == kDrvNotVisible)
        return L"Registered, but Windows did not publish the camera \u2014 keep the app running and check action.log (camera link)";
    switch (op) {
    case kDrvAudioInstall:
        return result == kDrvOk
            ? L"VB-CABLE installed \u2014 reboot, then pick CABLE Input on the Speakers page"
            : L"VB-CABLE install did not complete \u2014 finish the setup window, then reboot";
    case kDrvAudioRemove:
        return result == kDrvOk
            ? L"VB-CABLE driver removed \u2014 reboot to drop the CABLE devices"
            : L"VB-CABLE removal failed \u2014 close apps using CABLE and try again";
    case kDrvAudioRepair:
        return result == kDrvOk
            ? L"VB-CABLE driver repaired \u2014 the CABLE devices were restarted"
            : L"VB-CABLE repair failed \u2014 try Install, or reboot and retry";
    case kDrvVideoInstall:
        return result == kDrvOk
            ? L"Virtual camera driver installed \u2014 pick \u201cZanphar Broadcaster Camera\u201d in your apps"
            : L"Virtual camera install failed \u2014 allow the administrator prompt and make sure ZanpharVcamMF.dll is next to the app";
    case kDrvVideoRemove:
        return result == kDrvOk
            ? L"Virtual camera driver removed \u2014 close and reopen apps that listed it"
            : L"Could not remove the virtual camera driver \u2014 close apps using the camera and retry";
    case kDrvVideoRepair:
        return result == kDrvOk
            ? L"Virtual camera driver repaired \u2014 reopen apps that listed it"
            : L"Virtual camera repair failed \u2014 reinstall the app, then retry";
    }
    return L"Done.";
}
static void driverWorkThread(HWND hw, int op) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    auto prog = [hw, op](int stage) { PostMessage(hw, WM_DRVPROG, MAKEWPARAM(stage, op), 0); };
    auto finish = [hw, op](int result) { PostMessage(hw, WM_DRVDONE, (WPARAM)op, (LPARAM)result); };
    DWORD code = 1;
    bool cancelled = false;
    std::wstring dir, setup;
    switch (op) {
    case kDrvAudioInstall:
    case kDrvAudioRepair: {
        int fetched = cableFetchPack(prog, &dir, &setup);
        if (fetched != 0) { finish(fetched == 1 ? kDrvNoDownload : kDrvFail); break; }
        if (op == kDrvAudioRepair && isCableInstalled()) {
            // Repair = re-add the signed package and restart the devices, so
            // a wedged cable comes back without a reinstall or a reboot.
            prog(kStageApply);
            std::wstring body = kCableRepairPs;
            size_t at = body.find(L"@DIR@");
            if (at != std::wstring::npos) body.replace(at, 5, dir);
            bool ran = runPowerShellScript(hw, L"gtx-cable-repair.ps1", body, 180000, &code);
            cancelled = !ran && code == ERROR_CANCELLED;
            prog(kStageVerify);
            finish(cancelled ? kDrvCancelled : (ran && isCableInstalled() ? kDrvOk : kDrvFail));
            break;
        }
        // Install (or repair of a driver that is gone): the official setup is
        // interactive by design (VB-Audio requires a click, so the window must
        // stay visible) and needs a reboot afterwards.
        prog(kStageSetup);
        bool ran = runElevatedWait(hw, setup, L"", dir, 10 * 60 * 1000, &code, true);
        cancelled = !ran && code == ERROR_CANCELLED;
        prog(kStageVerify);
        finish(cancelled ? kDrvCancelled : (ran && isCableInstalled() ? kDrvOk : kDrvFail));
        break;
    }
    case kDrvAudioRemove: {
        prog(kStageAdmin);
        bool ran = runPowerShellScript(hw, L"gtx-cable-remove.ps1", kCableRemovePs, 180000, &code);
        cancelled = !ran && code == ERROR_CANCELLED;
        prog(kStageVerify);
        // The endpoints may linger until the next reboot; the dialog status
        // line shows what Windows reports right now.
        finish(cancelled ? kDrvCancelled : (ran ? kDrvOk : kDrvFail));
        break;
    }
    case kDrvVideoInstall:
    case kDrvVideoRepair: {
        std::wstring ds = exeSiblingFile(L"ZanpharVcam.dll");
        std::wstring mf = exeSiblingFile(L"ZanpharVcamMF.dll");
        if (ds.empty() || mf.empty()) { finish(kDrvNoFiles); break; }
        prog(kStageApply);
        // DirectShow filter: per-user (HKCU) registration, no admin needed.
        if (HMODULE m = LoadLibraryW(ds.c_str())) {
            typedef HRESULT (STDAPICALLTYPE *PReg)();
            if (PReg reg = (PReg)GetProcAddress(m, "DllRegisterServer")) reg();
            FreeLibrary(m);
        }
        // COM server for Frame Server: the HKLM entry needs one elevated
        // regsvr32 (a per-user entry is invisible to that service).
        prog(kStageAdmin);
        std::wstring regsvr = sysFile(L"System32\\regsvr32.exe");
        bool ranReg = runElevatedWait(hw, regsvr, L"/s \"" + mf + L"\"", exeFolder(), 60000, &code);
        if (!ranReg && code == ERROR_CANCELLED) { finish(kDrvCancelled); break; }
        // runElevatedWait reports whether the process STARTED, not whether
        // registration worked: regsvr32 signals failure through its exit code
        // (3 = DLL load failed, 4 = DllRegisterServer failed).
        // videoDriverRegistered() cannot stand in for it either - the HKCU
        // half is written in-process by DllRegisterServer, so it reads
        // "registered" even when this elevated HKLM half (the one Frame
        // Server needs) failed.
        bool regged = ranReg && code == 0;
        // Publish the Media Foundation virtual camera: Chromium-based browsers
        // enumerate MF devices before DirectShow ones, so this is the camera a
        // site gets without picking one. Its handshake is exercised in
        // docs/CONNECT_APPS.md; Repair (ZANPHAR_VCAM_REFRESH) rebuilds it so a
        // freshly published DLL is the one Frame Server loads.
        prog(kStageVerify);
        SetEnvironmentVariableW(L"ZANPHAR_VCAM_REFRESH",
            op == kDrvVideoRepair ? L"1" : nullptr);
        // Publishing the camera is elevated-only: EnsureZanpharMFCamera never
        // creates one from a non-elevated process (that per-user camera is the
        // duplicate it now retires instead), so the shipped helper does the
        // register + ensure with admin rights. Its exit code is the answer:
        // 0 = camera present and started, 2 = not, and a declined UAC prompt is
        // reported as such instead of as a repair failure.
        std::wstring mfReg = exeSiblingFile(L"mf_register.exe");
        HRESULT mfHr = E_FAIL;
        bool ranEnsure = false;
        if (!mfReg.empty())
            ranEnsure = runElevatedWait(hw, mfReg, L"", exeFolder(), 120000, &code);
        if (ranEnsure) {
            if (code == 0) mfHr = S_OK;
        } else if (!mfReg.empty() && code == ERROR_CANCELLED) {
            finish(kDrvCancelled);
            break;
        } else if (HMODULE m = LoadLibraryW(mf.c_str())) {
            // Install without the helper: this process can only verify, and
            // clean up the per-user copy an earlier build left behind.
            typedef HRESULT (STDAPICALLTYPE *POp)();
            if (POp reg = (POp)GetProcAddress(m, "DllRegisterServer")) reg();
            if (POp ens = (POp)GetProcAddress(m, "EnsureZanpharMFCamera")) mfHr = ens();
            FreeLibrary(m);
        }
        if (mfHr == E_NOTIMPL) mfHr = S_OK; // pre-Win11: DirectShow is all we have
        // Existing is not enough: the camera must be published to Frame
        // Server, or Camera/WhatsApp/Messenger still cannot pick it.
        if (!regged || !videoDriverRegistered()) finish(kDrvFail);
        else finish(SUCCEEDED(mfHr) ? kDrvOk : kDrvNotVisible);
        break;
    }
    case kDrvVideoRemove: {
        std::wstring ds = exeSiblingFile(L"ZanpharVcam.dll");
        std::wstring mf = exeSiblingFile(L"ZanpharVcamMF.dll");
        prog(kStageApply);
        // Remove the virtual-camera instance first (Frame Server), then the
        // COM entries and the DirectShow category instance.
        if (!mf.empty()) {
            if (HMODULE m = LoadLibraryW(mf.c_str())) {
                typedef HRESULT (STDAPICALLTYPE *POp)();
                if (POp rem = (POp)GetProcAddress(m, "RemoveZanpharMFCamera")) rem();
                if (POp unreg = (POp)GetProcAddress(m, "DllUnregisterServer")) unreg();
                FreeLibrary(m);
            }
        }
        if (!ds.empty()) {
            if (HMODULE m = LoadLibraryW(ds.c_str())) {
                typedef HRESULT (STDAPICALLTYPE *POp)();
                if (POp unreg = (POp)GetProcAddress(m, "DllUnregisterServer")) unreg();
                FreeLibrary(m);
            }
        }
        prog(kStageAdmin);
        bool ok = true;
        // A virtual camera published with AllUsers/System lifetime (the
        // installer runs elevated) only comes off elevated: the in-process
        // Remove above matches nothing for those and the entry lingers in
        // Settings > Cameras. Repeat it in the admin stage.
        std::wstring mfReg = exeSiblingFile(L"mf_register.exe");
        if (!mfReg.empty())
            runElevatedWait(hw, mfReg, L"--remove", exeFolder(), 60000, &code);
        if (!mf.empty()) {
            std::wstring regsvr = sysFile(L"System32\\regsvr32.exe");
            ok = runElevatedWait(hw, regsvr, L"/u /s \"" + mf + L"\"", exeFolder(), 60000, &code);
            if (!ok && code == ERROR_CANCELLED) { finish(kDrvCancelled); break; }
        }
        prog(kStageVerify);
        finish(ok && !videoDriverRegistered() ? kDrvOk : kDrvFail);
        break;
    }
    default: finish(kDrvFail); break;
    }
    actLog(L"drivers: op=%d result-posted", op);
    CoUninitialize();
}

// True when a frame is effectively black (mean channel < 3/255 over a sparse
// sample). Used to swallow single-frame driver dropouts, not dark scenes:
// the caller holds the last good frame only briefly before accepting black.
static bool isBlackFrame(const gtx::Image& img) {
    if (img.empty()) return true;
    size_t n = img.px.size() / 3;
    if (!n) return true;
    size_t step = std::max<size_t>(1, n / 2048);
    long sum = 0; long cnt = 0;
    for (size_t i = 0; i < n; i += step) {
        const uint8_t* p = &img.px[i * 3];
        sum += p[0] + p[1] + p[2];
        ++cnt;
    }
    return cnt && (sum / (cnt * 3)) < 3;
}

// UVC / frame-server starved-buffer glitch: instead of video the driver can
// hand back one flat, saturated-green frame (G dominant, R and B near zero,
// no scene detail). It is never real content, so it must never reach the
// preview or the virtual camera - the user sees "the camera went green"
// exactly while heavy work (a high blur radius) starves the capture thread.
// Flatness is what separates it from a real scene: a green wall, a chroma-key
// backdrop or a plant have lighting gradients and shadows, so their sampled
// spread blows past the tolerance and they are left alone.
static bool isGlitchGreenFrame(const gtx::Image& img) {
    if (img.empty()) return false;
    size_t n = img.px.size() / 3;
    if (!n) return false;
    size_t step = std::max<size_t>(1, n / 4096);
    int rMin = 255, rMax = 0, gMin = 255, gMax = 0, bMin = 255, bMax = 0;
    long sr = 0, sg = 0, sb = 0, cnt = 0;
    for (size_t i = 0; i < n; i += step) {
        const uint8_t* p = &img.px[i * 3];
        rMin = std::min<int>(rMin, p[0]); rMax = std::max<int>(rMax, p[0]);
        gMin = std::min<int>(gMin, p[1]); gMax = std::max<int>(gMax, p[1]);
        bMin = std::min<int>(bMin, p[2]); bMax = std::max<int>(bMax, p[2]);
        sr += p[0]; sg += p[1]; sb += p[2]; ++cnt;
    }
    if (cnt < 8) return false;
    if (rMax - rMin > 24 || gMax - gMin > 24 || bMax - bMin > 24) return false;
    int r = (int)(sr / cnt), g = (int)(sg / cnt), b = (int)(sb / cnt);
    return g >= 80 && g - std::max(r, b) >= 40;
}

static gtx::Image testPattern(int w, int h, int t) {
    gtx::Image f; f.w = w; f.h = h; f.px.resize((size_t)w * h * 3);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            auto* p = f.at(x, y);
            p[0] = (uint8_t)((x * 255 / w + t * 2) % 256);
            p[1] = (uint8_t)((y * 255 / h) % 256);
            p[2] = (uint8_t)(((x + y + t * 3) * 255 / (w + h)) % 256);
        }
    int cx = w / 2 + (int)(w * 0.15 * std::sin(t * 0.05));
    int cy = h / 2;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            float nx = (x - cx) / (float)(w * 0.2), ny = (y - cy) / (float)(h * 0.35);
            if (nx * nx + ny * ny < 1) { auto* p = f.at(x, y); p[0] = 200; p[1] = 170; p[2] = 150; }
        }
    return f;
}

static void paintPreview(HDC hdc, const gtx::Image& img, RECT rc) {
    // Double-buffered: the old code painted FillRect + StretchDIBits +
    // border + badge straight to the screen DC, and a screen capture
    // mid-paint caught background-only (a full-region flat-gray flash =
    // the reported flicker). Paint everything offscreen, present in one
    // BitBlt so the window is never observably half-painted.
    int bw = rc.right - rc.left, bh = rc.bottom - rc.top;
    if (bw <= 0 || bh <= 0) return;
    HDC mem = CreateCompatibleDC(hdc);
    HBITMAP bmp = CreateCompatibleBitmap(hdc, bw, bh);
    HGDIOBJ oldBmp = SelectObject(mem, bmp);
    RECT lrc{ 0, 0, bw, bh };
    FillRect(mem, &lrc, g_bgBrush ? g_bgBrush : (HBRUSH)GetStockObject(BLACK_BRUSH));
    if (!img.empty()) {
        // Aspect-correct fit: stretching 16:9 video into this ~1.19:1 rect
        // squished faces. Letterbox instead (bars blend into the black bg).
        const int pad = S(2);
        int availW = rc.right - rc.left - pad * 2, availH = rc.bottom - rc.top - pad * 2;
        double s = std::min(availW / (double)img.w, availH / (double)img.h);
        int dw = std::max(1, (int)(img.w * s)), dh = std::max(1, (int)(img.h * s));
        int dx = pad + (availW - dw) / 2, dy = pad + (availH - dh) / 2;
        // Remember the video geometry for the watermark drag hit-test.
        g_prevDx = dx; g_prevDy = dy; g_prevDw = dw; g_prevDh = dh;
        g_prevVw = img.w; g_prevVh = img.h;
        BITMAPINFO bi{};
        bi.bmiHeader.biSize = sizeof bi.bmiHeader;
        bi.bmiHeader.biWidth = img.w; bi.bmiHeader.biHeight = -img.h;
        bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 24;
        // Reused conversion buffer: per-frame RGB->BGR allocs churned the
        // heap at 30 fps (frame drops). UI thread only, resized on change.
        static std::vector<uint8_t> s_bgr;
        if (s_bgr.size() != img.px.size()) s_bgr.resize(img.px.size());
        for (size_t i = 0; i < img.px.size(); i += 3) {
            s_bgr[i] = img.px[i+2]; s_bgr[i+1] = img.px[i+1]; s_bgr[i+2] = img.px[i];
        }
        // HALFTONE: the default COLORONCOLOR stretch drops rows (shimmer +
        // jagged edges on faces/text). This is the single biggest crispness win.
        int oldMode = SetStretchBltMode(mem, HALFTONE);
        SetBrushOrgEx(mem, 0, 0, nullptr);
        StretchDIBits(mem, dx, dy, dw, dh, 0, 0, img.w, img.h,
            s_bgr.data(), &bi, DIB_RGB_COLORS, SRCCOPY);
        SetStretchBltMode(mem, oldMode);
    }
    HPEN pen = CreatePen(PS_SOLID, 1, RGB(0x2b, 0x2b, 0x2b));
    HPEN old = (HPEN)SelectObject(mem, pen);
    HBRUSH hold = (HBRUSH)SelectObject(mem, GetStockObject(NULL_BRUSH));
    Rectangle(mem, lrc.left, lrc.top, lrc.right, lrc.bottom);
    SelectObject(mem, hold); SelectObject(mem, old); DeleteObject(pen);
    // LIVE badge: red recording dot + yellow LIVE text (Broadcast-style).
    // The badge font is the stock UI font scaled by the same factor as the
    // rest of the window (the DC's default face is 96-DPI sized), so the dot
    // and text do not stay postage-stamp size on a 4K panel.
    HFONT badgeFont = nullptr;
    if (g_uiScale != 1.0f) {
        LOGFONT lf{};
        if (GetObject(GetStockObject(DEFAULT_GUI_FONT), sizeof lf, &lf) && lf.lfHeight) {
            lf.lfHeight = (LONG)(lf.lfHeight * g_uiScale);
            badgeFont = CreateFontIndirect(&lf);
        }
    }
    HFONT oldFont = badgeFont ? (HFONT)SelectObject(mem, badgeFont) : nullptr;
    SetBkMode(mem, TRANSPARENT);
    SetTextColor(mem, COL_RED);
    TextOut(mem, lrc.left + S(8), lrc.top + S(6), L"\u25CF", 1);
    SetTextColor(mem, COL_YELLOW);
    TextOut(mem, lrc.left + S(24), lrc.top + S(6), L"LIVE", 4);
    if (oldFont) { SelectObject(mem, oldFont); DeleteObject(badgeFont); }
    // Single present: the screen never sees a half-painted frame.
    BitBlt(hdc, rc.left, rc.top, bw, bh, mem, 0, 0, SRCCOPY);
    SelectObject(mem, oldBmp);
    DeleteObject(bmp);
    DeleteDC(mem);
}

// What a preview point grabs: 2 = text mark (drawn on top), 1 = image mark,
// 0 = nothing. Hit-tested in video pixels, so letterbox bars never match; a
// match is also what turns the cursor into a hand, so the grab is visible.
static int wmHitTest(LPARAM l) {
    if (g_prevDw <= 0 || g_prevDh <= 0 || g_prevVw <= 0 || g_prevVh <= 0) return 0;
    int px = (int)(short)LOWORD(l), py = (int)(short)HIWORD(l);
    if (px < g_prevDx || px >= g_prevDx + g_prevDw ||
            py < g_prevDy || py >= g_prevDy + g_prevDh)
        return 0;
    int vx = (px - g_prevDx) * g_prevVw / g_prevDw;
    int vy = (py - g_prevDy) * g_prevVh / g_prevDh;
    auto inside = [&](const gtx::RectI& r) {
        return r.w > 0 && r.h > 0 && vx >= r.x && vx < r.x + r.w &&
               vy >= r.y && vy < r.y + r.h;
    };
    if (inside(g_lastWmText)) return 2;
    if (inside(g_lastWm)) return 1;
    return 0;
}
// Two clicks on a mark without a drag put it back where a new one starts:
// image = lower-right, text = lower-left. Dragging stays free-form, so this is
// the way home for either overlay.
static void resetWatermarkCorner() {
    if (g_wmImage.empty()) return;
    applyWatermarkCorner(3);
    savePrefs();
    setStatus(true, L"Watermark back in the lower-right corner");
}
static void resetWatermarkTextCorner() {
    if (g_wmTextImage.empty()) return;
    applyWatermarkTextCorner(2);
    savePrefs();
    setStatus(true, L"Watermark text back in the lower-left corner");
}

static LRESULT CALLBACK PreviewProc(HWND hw, UINT m, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR) {
    // No background erase: paintPreview() fills the whole rect every frame.
    // Letting DefWindowProc erase first flashes black under each live frame.
    if (m == WM_ERASEBKGND) return 1;
    // Hand over the mark (it can be dragged), move cursor while it moves;
    // anywhere else keeps the plain arrow.
    if (m == WM_SETCURSOR) {
        if (LOWORD(l) != HTCLIENT) return DefSubclassProc(hw, m, w, l);
        if (g_wmDrag) { SetCursor(LoadCursor(nullptr, IDC_SIZEALL)); return TRUE; }
        POINT pt{}; GetCursorPos(&pt); ScreenToClient(hw, &pt);
        SetCursor(LoadCursor(nullptr, wmHitTest(MAKELPARAM(pt.x, pt.y))
            ? IDC_HAND : IDC_ARROW));
        return TRUE;
    }
    // Drag either watermark overlay to move it (no rows needed for position).
    if (m == WM_LBUTTONDOWN) {
        int kind = wmHitTest(l);
        if (kind) {
            g_wmDrag = true;
            g_wmDragKind = kind;
            g_wmMoved = false;
            g_wmDownPt.x = (int)(short)LOWORD(l);
            g_wmDownPt.y = (int)(short)HIWORD(l);
            SetCapture(hw);
        }
        return 0; // non-focusable surface: no other action
    }
    if (m == WM_MOUSEMOVE) {
        if (g_wmDrag && (w & MK_LBUTTON) && g_prevDw > 0 && g_prevDh > 0 &&
                g_prevVw > 0 && g_prevVh > 0) {
            int px = (int)(short)LOWORD(l), py = (int)(short)HIWORD(l);
            int ddx = px - g_wmDownPt.x, ddy = py - g_wmDownPt.y;
            if (ddx > 2 || ddx < -2 || ddy > 2 || ddy < -2) g_wmMoved = true;
            double vx = (px - g_prevDx) * (double)g_prevVw / g_prevDw;
            double vy = (py - g_prevDy) * (double)g_prevVh / g_prevDh;
            float nx = (float)std::clamp(vx / g_prevVw, 0.0, 1.0);
            float ny = (float)std::clamp(vy / g_prevVh, 0.0, 1.0);
            if (g_wmDragKind == 2) { g_wmTextX = nx; g_wmTextY = ny; }
            else { g_wmX = nx; g_wmY = ny; }
            InvalidateRect(hw, nullptr, FALSE); // tick reprocesses (key has pos)
            return 0;
        }
    }
    if (m == WM_LBUTTONUP) {
        if (g_wmDrag) {
            int kind = g_wmDragKind;
            g_wmDrag = false;
            g_wmDragKind = 0;
            if (GetCapture() == hw) ReleaseCapture();
            if (g_wmMoved) {
                savePrefs(); // the dragged spot survives a restart
            } else {
                // A click on a mark: the second one inside the system's
                // double-click time is the reset gesture, per overlay.
                DWORD now = GetTickCount();
                if (g_wmClickAt && now - g_wmClickAt <= GetDoubleClickTime()) {
                    g_wmClickAt = 0;
                    if (kind == 2) resetWatermarkTextCorner();
                    else resetWatermarkCorner();
                } else {
                    g_wmClickAt = now;
                }
            }
        }
        return 0;
    }
    if (m == WM_PAINT) {
        PAINTSTRUCT ps; HDC hdc = BeginPaint(hw, &ps);
        RECT rc; GetClientRect(hw, &rc);
        paintPreview(hdc, g_frame, rc);
        EndPaint(hw, &ps);
        return 0;
    }
    return DefSubclassProc(hw, m, w, l);
}

static void showPage(int p) {
    goldComboCloseAll();
    // Leaving the mic page (or opening Settings) ends a manual test.
    // The CABLE auto-feed intentionally survives tab switches: it is the
    // virtual mic for calls, which keep running while you look elsewhere.
    if (p != 0 && g_sess.testing()) {
        g_sess.failCapture(); // leaving the page is not a "Stop test"
        stopMicTest();
        syncTestBtn();
    }
    g_page = p;
    for (HWND c : g_micCtrls) ShowWindow(c, p == 0 ? SW_SHOW : SW_HIDE);
    for (HWND c : g_spkCtrls) ShowWindow(c, p == 1 ? SW_SHOW : SW_HIDE);
    for (HWND c : g_camCtrls) ShowWindow(c, p == 2 ? SW_SHOW : SW_HIDE);
    for (HWND c : g_setCtrls) ShowWindow(c, p == 3 ? SW_SHOW : SW_HIDE);
    // Settings takes over the center column: hide preview + hint there.
    // (System specs open in their own dialog via "Show system specs".)
    bool center = (p == 3);
    if (g_preview) ShowWindow(g_preview, center ? SW_HIDE : SW_SHOW);
    if (g_compareHint) ShowWindow(g_compareHint, center ? SW_HIDE : SW_SHOW);
    if (g_centerTitle) {
        SetWindowText(g_centerTitle, p == 3 ? L"SETTINGS" : L"PREVIEW");
        InvalidateRect(g_centerTitle, nullptr, TRUE);
    }
    InvalidateRect(g_navMic, nullptr, TRUE);
    InvalidateRect(g_navSpk, nullptr, TRUE);
    InvalidateRect(g_navCam, nullptr, TRUE);
    if (g_navSet) InvalidateRect(g_navSet, nullptr, TRUE);
    if (g_navSpecs) InvalidateRect(g_navSpecs, nullptr, TRUE);
}

static bool goldCheckOn(HWND c);
static void goldCheckSet(HWND c, bool on);
static int goldSliderPos(HWND s);
static bool checkOn(HWND c) { return goldCheckOn(c); }
static void setCheck(HWND c, bool on) { goldCheckSet(c, on); }
static float slider01(HWND s) { return goldSliderPos(s) / 100.f; }
static std::string comboText(HWND c) {
    std::wstring w = goldComboTextW(c);
    return std::string(w.begin(), w.end());
}

static std::wstring goldComboTextW(HWND b);
static bool wantTestPattern() {
    if (!g_camSrc) return false;
    return goldComboTextW(g_camSrc) == L"Test pattern";
}

// Live webcam frames via VFW stream callback (works with WDM USB webcams).
// The capture driver calls camStreamCb on its own thread; we copy the DIB
// under a critical section and convert it in grabVfwFrame().
static CRITICAL_SECTION g_camCs;
static bool g_camCsInit = false;
// Frame sequence: bumped whenever a producer stores a new frame. The timer
// compares these against what it last processed so identical frames are never
// re-run through the DSP chain (the old code reprocessed 30x/sec = heat +
// dropped frames on modest CPUs).
static volatile LONG g_dsSeq = 0;      // DirectShow SampleGrabber + MF reader
static volatile LONG g_camSeq = 0;     // VFW stream callback + clipboard path
static LONG g_dsGrabSeq = 0, g_camGrabSeq = 0; // snapshots taken by the grabs
// Producers call us from driver/format threads: the VFW stream callback, the DS
// SampleGrabber and the MF SourceReader. Teardown must never free anything one
// of them is still inside, so every callback is counted while it runs and the
// switch path waits for the count to reach zero before releasing objects or
// deleting the critical sections. Without this the same class of crash as the
// streaming VFW disconnect: the owner vanishes while the producer still writes.
static volatile LONG g_cbLive = 0;
struct CbInflight {
    CbInflight() { InterlockedIncrement(&g_cbLive); }
    ~CbInflight() { InterlockedDecrement(&g_cbLive); }
};
static bool waitCallbacksDone(DWORD maxMs) {
    DWORD t0 = GetTickCount();
    for (;;) {
        if (InterlockedCompareExchange(&g_cbLive, 0, 0) == 0) return true;
        if (GetTickCount() - t0 >= maxMs) return false; // wedged driver: stop waiting
        Sleep(1);
    }
}
static std::vector<uint8_t> g_camRaw;
static int g_camW = 0, g_camH = 0, g_camBpp = 0;
// Capture format presets (Resolution combo on the Camera page). The capture
// paths ask the driver for this size and rate, the DSP chain runs at what the
// driver delivered (capped at the preset), and the worker timer runs at the
// requested rate, so 60 fps is processed at 60 fps instead of being halved by
// a fixed 30 Hz tick.
struct CamPreset { const wchar_t* label; int w, h, fps; };
static const CamPreset kCamPresets[] = {
    { L"1080p (60fps)", 1920, 1080, 60 },
    { L"1080p (30fps)", 1920, 1080, 30 },
    { L"720p (60fps)", 1280, 720, 60 },
    { L"720p (30fps)", 1280, 720, 30 },
    { L"480p (30fps)", 640, 480, 30 },
    { L"360p (30fps)", 640, 360, 30 },
};
static const int kCamPresetCount = (int)(sizeof kCamPresets / sizeof kCamPresets[0]);
static const int kCamPresetDefault = 3; // 720p30, the historical behaviour
static int g_camPreset = kCamPresetDefault;
static const CamPreset& camPreset() {
    if (g_camPreset < 0 || g_camPreset >= kCamPresetCount) g_camPreset = kCamPresetDefault;
    return kCamPresets[g_camPreset];
}
static int camPresetIndexForText(const std::wstring& t) {
    for (int i = 0; i < kCamPresetCount; ++i)
        if (t == kCamPresets[i].label) return i;
    return -1;
}
// What the driver ACTUALLY agreed to on the current open, as opposed to the
// preset that was asked for. The preset is a request: 1080p60 can land on
// 1080p30, and a 60 fps pick can be served at 15. Both capture paths fill this
// in, and the status line plus action log report it, so the two cannot drift
// apart silently.
static std::wstring g_camFormat;  // "1920x1080 @ 30 fps"
static std::wstring g_camBackend; // "DirectShow" / "MediaFoundation" / "VFW"
static void setCamFormat(int w, int h, double fps) {
    g_camFormat.clear();
    if (w <= 0 || h <= 0) return;
    wchar_t b[64];
    if (fps > 0.5) swprintf(b, 64, L"%dx%d @ %.0f fps", w, h, fps);
    else swprintf(b, 64, L"%dx%d @ ? fps", w, h); // VFW cannot report its rate
    g_camFormat = b;
}
// The negotiated format, with the preset named only when it disagrees, so the
// usual case stays a short line: "1280x720 @ 30 fps".
static std::wstring camFormatNote() {
    if (g_camFormat.empty()) return L"";
    const CamPreset& cp = camPreset();
    wchar_t req[64];
    swprintf(req, 64, L"%dx%d @ %d fps", cp.w, cp.h, cp.fps);
    std::wstring note = g_camFormat;
    if (g_camFormat != req) {
        wchar_t pick[32];
        swprintf(pick, 32, L"%dp%d", cp.h, cp.fps); // "720p30", "1080p60"
        note += L" (picked ";
        note += pick;
        note += L")";
    }
    return note;
}
// Status-line form: "Camera: USB Webcam - 1920x1080 @ 30 fps".
static std::wstring camStatusText(const std::wstring& name) {
    std::wstring s = L"Camera: " + name;
    std::wstring n = camFormatNote();
    if (!n.empty()) s += L" \u2014 " + n;
    return s;
}
static int g_camStride = 0;      // DWORD-aligned row bytes of g_camRaw
static bool g_camTopDown = false; // true when the driver delivers top-down
static LRESULT CALLBACK camStreamCb(HWND, LPVIDEOHDR vh) {
    // NOTE: vh->lpData points at the raw pixel buffer, NOT a header. The
    // frame format comes from capGetVideoFormat (cached in vfwRequestHD).
    // An older revision cast these pixels to BITMAPINFOHEADER, so width /
    // stride / depth were decoded from image content = wrong colors and
    // garbage frames whenever the bytes happened to pass validation.
    if (!vh || !vh->lpData || !g_camCsInit) return FALSE;
    CbInflight guard; // teardown waits for this before the section goes away
    EnterCriticalSection(&g_camCs);
    bool fmtOk = (g_camW > 0 && g_camH > 0 && g_camW <= 1920 && g_camH <= 1080 &&
        (g_camBpp == 3 || g_camBpp == 4) && g_camStride > 0);
    if (fmtOk) {
        size_t need = (size_t)g_camStride * (size_t)g_camH;
        // Trust the cached format but verify the buffer: short driver
        // buffers must not be over-read (heap over-read -> heap corruption).
        size_t avail = vh->dwBytesUsed ? (size_t)vh->dwBytesUsed : (size_t)vh->dwBufferLength;
        if (avail >= need && need <= (size_t)1920 * 1080 * 4) {
            g_camRaw.assign(vh->lpData, vh->lpData + need);
            InterlockedIncrement(&g_camSeq);
        }
    }
    LeaveCriticalSection(&g_camCs);
    return TRUE;
}

// Real webcam frame via VFW: live stream buffer first, then GrabFrame + EditCopy
// (CF_DIB on clipboard) as fallback.
// Supports RGB24/RGB32 drivers (most USB webcams via VFW wrapper). Returns
// empty image on failure so the caller falls back to the test pattern.
static gtx::Image grabVfwFrame() {
    gtx::Image o;
    if (!g_cap || wantTestPattern()) return o;
    // Path 1: live stream buffer (WDM webcams via capPreview).
    // Blocking Enter (never TryEnter): the stream writer holds the lock only
    // for a memcpy, so blocking is ~instant. TryEnter missed on contention
    // and returned empty, flashing the test pattern = flicker.
    if (g_camCsInit) {
        EnterCriticalSection(&g_camCs);
        size_t expect = (size_t)g_camStride * (size_t)g_camH;
        if (!g_camRaw.empty() && g_camW > 0 && g_camH > 0 &&
                (g_camBpp == 3 || g_camBpp == 4) && g_camStride > 0 &&
                g_camRaw.size() >= expect) {
            o.w = g_camW; o.h = g_camH; o.px.resize((size_t)g_camW * g_camH * 3);
            for (int y = 0; y < g_camH; ++y) {
                int srcY = g_camTopDown ? y : (g_camH - 1 - y);
                const uint8_t* row = g_camRaw.data() + (size_t)srcY * g_camStride;
                for (int x = 0; x < g_camW; ++x) {
                    auto* d = o.at(x, y);
                    d[0] = row[x * g_camBpp + 2];
                    d[1] = row[x * g_camBpp + 1];
                    d[2] = row[x * g_camBpp + 0];
                }
            }
        }
        LeaveCriticalSection(&g_camCs);
        if (!o.empty()) { g_camGrabSeq = g_camSeq; return o; }
    }
    // Nothing below: g_cap is only ever non-null while this section exists
    // (it is created and connected together at startup and destroyed when the
    // connect fails), so a driver that cannot stream yields an empty frame and
    // the tick falls back to the test pattern / black publish. The old
    // clipboard grab (capGrabFrame + capEditCopy + CF_DIB) was unreachable
    // once the section is initialized - capGrabFrame also fights a live stream
    // and fails whenever the clipboard is busy.
    return o;
}

// Ask a VFW driver for 1280x720 RGB24 (crisp feed). Best effort: drivers that
// refuse keep their default, which the grab paths validate downstream. Must
// run right after connect, before the stream callback / preview starts.
// Also caches the negotiated format for camStreamCb: the stream callback's
// lpData is raw pixels, so dims/stride/depth must come from here.
static void vfwCacheFormat() {
    // Clear first: if the driver reports an unsupported format (YUY2/MJPEG
    // only) we must not keep interpreting new bytes with the PREVIOUS
    // camera's dims/stride (stale-format frames = wrong colors/garbage).
    if (g_camCsInit) EnterCriticalSection(&g_camCs);
    g_camW = g_camH = 0; g_camStride = 0; g_camRaw.clear();
    if (g_camCsInit) LeaveCriticalSection(&g_camCs);
    if (!g_cap) return;
    BITMAPINFO cur{};
    if (!capGetVideoFormat(g_cap, &cur, sizeof cur)) return;
    int w = cur.bmiHeader.biWidth;
    int h = cur.bmiHeader.biHeight < 0 ? -cur.bmiHeader.biHeight : cur.bmiHeader.biHeight;
    bool topDown = cur.bmiHeader.biHeight < 0;
    int bpp = 0;
    if (cur.bmiHeader.biCompression == BI_RGB &&
            (cur.bmiHeader.biBitCount == 24 || cur.bmiHeader.biBitCount == 32))
        bpp = cur.bmiHeader.biBitCount / 8;
    if (w <= 0 || h <= 0 || w > 1920 || h > 1080 || !bpp) return;
    int stride = ((w * bpp * 8 + 31) / 32) * 4;
    if (g_camCsInit) EnterCriticalSection(&g_camCs);
    g_camW = w; g_camH = h; g_camBpp = bpp;
    g_camStride = stride; g_camTopDown = topDown;
    if (g_camCsInit) LeaveCriticalSection(&g_camCs);
}
static void vfwRequestHD() {
    if (!g_cap) { vfwCacheFormat(); return; }
    BITMAPINFO cur{};
    if (!capGetVideoFormat(g_cap, &cur, sizeof cur)) { vfwCacheFormat(); return; }
    int cw = cur.bmiHeader.biWidth;
    int ch = cur.bmiHeader.biHeight < 0 ? -cur.bmiHeader.biHeight : cur.bmiHeader.biHeight;
    const CamPreset& cp = camPreset();
    if (cw > 0 && ch > 0 && (cw != cp.w || ch != cp.h)) {
        BITMAPINFO req{};
        req.bmiHeader.biSize = sizeof req.bmiHeader;
        req.bmiHeader.biWidth = cp.w;
        req.bmiHeader.biHeight = cp.h;
        req.bmiHeader.biPlanes = 1;
        req.bmiHeader.biBitCount = 24;
        req.bmiHeader.biCompression = BI_RGB;
        req.bmiHeader.biSizeImage = (DWORD)(((cp.w * 3 + 3) & ~3) * cp.h);
        capSetVideoFormat(g_cap, &req, sizeof req); // ignored on refusal
    }
    vfwCacheFormat(); // cache whatever the driver settled on (incl. refusal)
    // VFW has no readable frame rate: report the size and leave the rate as
    // unknown rather than echoing the preset back as if it had been granted.
    setCamFormat(g_camW, g_camH, 0.0);
    g_camBackend = L"VFW";
}

// Stop VFW streaming before the driver is torn down or re-pointed.
// capDriverDisconnect releases the driver's stream buffers, but the driver
// thread keeps delivering into them (and keeps calling our stream callback)
// unless the preview and callbacks are cleared first - that race is an access
// violation in avicap32/driver code, which is what picking another camera
// while the VFW driver streams used to do. Documented order: stop capture,
// unhook the callbacks, stop the preview, then disconnect. The cached format
// is dropped too so no frame from the old device is converted afterwards.
static void vfwStopStream() {
    if (!g_cap) return;
    capCaptureStop(g_cap); // no capture-to-file is started, but it is the documented first step
    capSetCallbackOnVideoStream(g_cap, nullptr); // we never install a frame callback
    capPreview(g_cap, FALSE);
    // One frame may still be unwinding through camStreamCb; let it finish
    // before the caller disconnects (bounded: a wedged driver must not hang).
    waitCallbacksDone(1000);
    vfwCacheFormat();
}

// Start preview + stream callback on the driver that is already connected.
// One place for the sequence, so the startup path, the explicit VFW pick and
// the name-matched fallback cannot drift apart.
static void vfwStartStream() {
    if (!g_cap) return;
    vfwRequestHD();                       // caches the negotiated format first
    capSetCallbackOnVideoStream(g_cap, camStreamCb);
    capPreviewRate(g_cap, 1000 / camPreset().fps);
    capPreview(g_cap, TRUE);
}

static void syncUiToEngines() {
    // There is ONE live audio chain (g_audio) and it always carries the
    // microphone feed - micFeedFloat feeds it from the MME callback and the
    // WASAPI poll whatever page is open, including while the app sits in the
    // tray. Configuring it from g_page meant merely opening the Speakers (or
    // Camera / Settings) tab silently swapped the mic over to the speaker
    // row's settings, so the mic's processing depended on which page happened
    // to be visible. Always apply the microphone controls; the Speakers page
    // is output routing only and has no effect controls of its own.
    gtx::AudioConfig ac;
    ac.sampleRate = 48000;
    ac.noiseStrength = checkOn(g_nr) ? (0.2f + 0.8f * slider01(g_nrStr)) : 0.f;
    ac.echoRemoval = checkOn(g_echo);
    std::string sv = comboText(g_svMode);
    ac.studioVoice = (checkOn(g_sv) && !sv.empty() && sv != "off") ? sv : "off";
    g_audio->configure(ac);
    // Video is configured in the WM_TIMER block at its native processing
    // resolution (see below), so identical frames never re-run the chain.
}

static HFONT uiFont(int sz, bool bold);
static HFONT uiFontShared(int sz, bool bold);
// Vector device glyphs: no emoji-font dependency. icon: 0=mic, 1=speaker, 2=camera.
static void drawNavIcon(HDC hdc, int icon, int x, int y, COLORREF col) {
    // Every offset below is a design pixel; S() keeps the glyph the same size
    // relative to the nav row it sits in when the UI is scaled for a 4K panel.
    HPEN pen = CreatePen(PS_SOLID, S(2) < 1 ? 1 : S(2), col);
    HPEN oldP = (HPEN)SelectObject(hdc, pen);
    HBRUSH oldB = (HBRUSH)SelectObject(hdc, GetStockObject(NULL_BRUSH));
    if (icon == 4) { // specs: chip square + pins
        Rectangle(hdc, x + S(4), y + S(5), x + S(14), y + S(15));
        Rectangle(hdc, x + S(7), y + S(8), x + S(11), y + S(12));
        for (int i = 0; i < 3; ++i) {
            int yy = y + S(7) + i * S(3);
            MoveToEx(hdc, x + S(1), yy, nullptr); LineTo(hdc, x + S(4), yy);
            MoveToEx(hdc, x + S(14), yy, nullptr); LineTo(hdc, x + S(17), yy);
        }
    } else if (icon == 3) { // gear: ring + spokes
        for (int i = 0; i < 8; ++i) {
            double a = i * 3.14159265 / 4;
            int x1 = x + S(9) + (int)(S(4) * std::cos(a)), y1 = y + S(10) + (int)(S(4) * std::sin(a));
            int x2 = x + S(9) + (int)(S(8) * std::cos(a)), y2 = y + S(10) + (int)(S(8) * std::sin(a));
            MoveToEx(hdc, x1, y1, nullptr); LineTo(hdc, x2, y2);
        }
        Ellipse(hdc, x + S(5), y + S(6), x + S(13), y + S(14));
    } else if (icon == 0) { // mic: capsule + U-cradle + stand (lines only, no Arc)
        RoundRect(hdc, x + S(4), y + S(1), x + S(12), y + S(13), S(6), S(6));
        MoveToEx(hdc, x + S(2), y + S(8), nullptr); LineTo(hdc, x + S(2), y + S(14));
        LineTo(hdc, x + S(14), y + S(14)); LineTo(hdc, x + S(14), y + S(8));
        MoveToEx(hdc, x + S(8), y + S(14), nullptr); LineTo(hdc, x + S(8), y + S(20));
        MoveToEx(hdc, x + S(4), y + S(20), nullptr); LineTo(hdc, x + S(12), y + S(20));
    } else if (icon == 1) { // speaker: box + cone + wave ticks
        POINT cone[4] = {{x + S(2), y + S(8)}, {x + S(6), y + S(8)},
                         {x + S(11), y + S(3)}, {x + S(11), y + S(19)}};
        Polygon(hdc, cone, 4);
        MoveToEx(hdc, x + S(13), y + S(8), nullptr); LineTo(hdc, x + S(16), y + S(11));
        MoveToEx(hdc, x + S(13), y + S(14), nullptr); LineTo(hdc, x + S(16), y + S(11));
    } else { // camera: body + lens
        Rectangle(hdc, x + S(1), y + S(6), x + S(14), y + S(17));
        Ellipse(hdc, x + S(5), y + S(9), x + S(11), y + S(15));
        MoveToEx(hdc, x + S(14), y + S(9), nullptr); LineTo(hdc, x + S(18), y + S(6));
        LineTo(hdc, x + S(18), y + S(17)); LineTo(hdc, x + S(14), y + S(14));
    }
    SelectObject(hdc, oldB); SelectObject(hdc, oldP); DeleteObject(pen);
}
static void goldComboFieldText(HWND btn, wchar_t* buf, int n);
static void drawNavButton(DRAWITEMSTRUCT* d, int icon, bool sel) {
    HDC hdc = d->hDC; RECT rc = d->rcItem;
    FillRect(hdc, &rc, g_bgBrush ? g_bgBrush : (HBRUSH)GetStockObject(BLACK_BRUSH));
    if (sel) {
        RECT bar = {rc.left, rc.top, rc.left + S(4), rc.bottom};
        HBRUSH yb = CreateSolidBrush(COL_YELLOW);
        FillRect(hdc, &bar, yb); DeleteObject(yb);
        RECT face = rc; face.left += S(4);
        HBRUSH fb = CreateSolidBrush(COL_PANEL);
        FillRect(hdc, &face, fb); DeleteObject(fb);
    }
    if (d->itemState & ODS_SELECTED) {
        HBRUSH pb = CreateSolidBrush(RGB(42, 42, 42));
        RECT inner = rc; inner.left += (sel ? S(4) : 0);
        FillRect(hdc, &inner, pb); DeleteObject(pb);
    }
    COLORREF col = sel ? COL_YELLOW : COL_GOLD;
    drawNavIcon(hdc, icon, rc.left + S(10), (rc.top + rc.bottom) / 2 - S(10), col);
    wchar_t txt[64] = {};
    GetWindowText(d->hwndItem, txt, 64);
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, col);
    HFONT f = uiFont(16, true);
    HFONT old = (HFONT)SelectObject(hdc, f);
    RECT tr = rc; tr.left += S(36);
    DrawText(hdc, txt, -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    SelectObject(hdc, old); DeleteObject(f);
    if (d->itemState & ODS_FOCUS) DrawFocusRect(hdc, &rc);
}
// Gold/black action button (Test microphone) + gear, both owner-drawn.
static void drawGoldButton(DRAWITEMSTRUCT* d, const wchar_t* text, bool active,
                          bool pressFeedback = true, bool enabled = true) {
    HDC hdc = d->hDC; RECT rc = d->rcItem;
    // pressFeedback=false: draw the same face while held down. The mic page's
    // Unmute button is checked by screenshotting it before/while/after a click,
    // so its pressed fill (a lighter olive) counted as the button changing
    // appearance when used.
    // A disabled control draws dim, so "the feed cannot run right now" (mic off,
    // no CABLE, or a test holding the microphone) is visible instead of being a
    // click that does nothing.
    bool pressed = pressFeedback && enabled && (d->itemState & ODS_SELECTED) != 0;
    COLORREF fill = pressed ? RGB(38, 56, 8) : RGB(20, 20, 20);
    HBRUSH fb = CreateSolidBrush(fill);
    FillRect(hdc, &rc, fb); DeleteObject(fb);
    COLORREF edge = !enabled ? RGB(96, 82, 40) : (active ? COL_YELLOW : COL_GOLD);
    HPEN pen = CreatePen(PS_SOLID, 1, edge);
    HPEN oldP = (HPEN)SelectObject(hdc, pen);
    HBRUSH oldB = (HBRUSH)SelectObject(hdc, GetStockObject(NULL_BRUSH));
    Rectangle(hdc, rc.left, rc.top, rc.right, rc.bottom);
    SelectObject(hdc, oldB); SelectObject(hdc, oldP); DeleteObject(pen);
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, active ? COL_YELLOW : COL_GOLD);
    HFONT f = uiFont(15, true);
    HFONT old = (HFONT)SelectObject(hdc, f);
    DrawText(hdc, text, -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
    SelectObject(hdc, old); DeleteObject(f);
    // No focus rectangle: these buttons are drawn chrome, and a click leaves
    // focus on them, which painted a dotted inset box that read as the button
    // changing size the moment it was used.
}
static void drawGear(DRAWITEMSTRUCT* d) {
    HDC hdc = d->hDC; RECT rc = d->rcItem;
    FillRect(hdc, &rc, g_bgBrush ? g_bgBrush : (HBRUSH)GetStockObject(BLACK_BRUSH));
    bool pressed = (d->itemState & ODS_SELECTED) != 0;
    if (pressed) { HBRUSH pb = CreateSolidBrush(COL_PANEL); FillRect(hdc, &rc, pb); DeleteObject(pb); }
    int cx = (rc.left + rc.right) / 2, cy = (rc.top + rc.bottom) / 2;
    HPEN pen = CreatePen(PS_SOLID, S(2) < 1 ? 1 : S(2), COL_GOLD);
    HPEN oldP = (HPEN)SelectObject(hdc, pen);
    HBRUSH oldB = (HBRUSH)SelectObject(hdc, GetStockObject(NULL_BRUSH));
    for (int i = 0; i < 8; ++i) { // spokes (vector gear, no glyph font)
        double a = i * 3.14159265 / 4;
        int x1 = cx + (int)(S(5) * std::cos(a)), y1 = cy + (int)(S(5) * std::sin(a));
        int x2 = cx + (int)(S(9) * std::cos(a)), y2 = cy + (int)(S(9) * std::sin(a));
        MoveToEx(hdc, x1, y1, nullptr); LineTo(hdc, x2, y2);
    }
    Ellipse(hdc, cx - S(5), cy - S(5), cx + S(5), cy + S(5));
    SelectObject(hdc, oldB); SelectObject(hdc, oldP); DeleteObject(pen);
}
// Closed dropdown field: black bg, gold border/text, gold chevron.
static void drawGoldComboField(DRAWITEMSTRUCT* d) {
    // Broadcast device dropdown: #363636 card, white text, gray chevron.
    HDC hdc = d->hDC; RECT rc = d->rcItem;
    HBRUSH fb = CreateSolidBrush(COL_CARD);
    FillRect(hdc, &rc, fb); DeleteObject(fb);
    HPEN pen = CreatePen(PS_SOLID, 1, COL_CARD);
    HPEN oldP = (HPEN)SelectObject(hdc, pen);
    HBRUSH oldB = (HBRUSH)SelectObject(hdc, GetStockObject(NULL_BRUSH));
    Rectangle(hdc, rc.left, rc.top, rc.right, rc.bottom);
    SelectObject(hdc, oldB); SelectObject(hdc, oldP); DeleteObject(pen);
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, COL_BRIGHT);
    HFONT f = uiFont(15, false);
    HFONT old = (HFONT)SelectObject(hdc, f);
    RECT tr = rc; tr.left += S(8); tr.right -= S(24);
    wchar_t txt[128] = {};
    goldComboFieldText(d->hwndItem, txt, 128);
    DrawText(hdc, txt, -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
    SelectObject(hdc, old); DeleteObject(f);
    HPEN cp = CreatePen(PS_SOLID, S(2) < 1 ? 1 : S(2), COL_DIM);
    HPEN oldC = (HPEN)SelectObject(hdc, cp);
    int cx = rc.right - S(14), cy = (rc.top + rc.bottom) / 2;
    MoveToEx(hdc, cx - S(5), cy - S(2), nullptr); LineTo(hdc, cx, cy + S(2)); LineTo(hdc, cx + S(5), cy - S(2));
    SelectObject(hdc, oldC); DeleteObject(cp);
    if (d->itemState & ODS_FOCUS) DrawFocusRect(hdc, &rc);
}
// Open dropdown row: black bg, gold text, yellow selection w/ black text.
static void drawGoldComboRow(DRAWITEMSTRUCT* d) {
    if (d->itemID == (UINT)-1) return; // empty row
    HDC hdc = d->hDC; RECT rc = d->rcItem;
    bool sel = (d->itemState & ODS_SELECTED) != 0;
    HBRUSH bg = CreateSolidBrush(sel ? COL_ACTIVE : COL_CARD);
    FillRect(hdc, &rc, bg); DeleteObject(bg);
    // Size the buffer from the actual string: device friendly names can
    // exceed 127 chars and LB_GETTEXT does not truncate (stack overflow).
    LRESULT need = SendMessage(d->hwndItem, LB_GETTEXTLEN, d->itemID, 0);
    if (need < 0) need = 0; if (need > 1024) need = 1024;
    std::vector<wchar_t> txt((size_t)need + 1, 0);
    SendMessage(d->hwndItem, LB_GETTEXT, d->itemID, (LPARAM)txt.data());
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, sel ? COL_BRIGHT : COL_TEXT);
    HFONT f = uiFont(15, false);
    HFONT old = (HFONT)SelectObject(hdc, f);
    RECT tr = rc; tr.left += S(8);
    DrawText(hdc, txt.data(), -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
    SelectObject(hdc, old); DeleteObject(f);
}

// Forward decls: GoldCombo machinery lives below WndProc with the other builders.
// WndProc/draw code only uses handles + helpers (never struct members).
struct GoldCombo;
static GoldCombo* findCombo(HWND h);
static void goldComboCloseAll();
static void goldComboFieldText(HWND btn, wchar_t* buf, int n);
static bool goldComboCommand(HWND src, WORD code);
static std::wstring goldComboTextW(HWND b);
static void goldComboSetSel(HWND b, int i);
static void goldComboSelectText(HWND b, const std::wstring& t);
static void clampPopup(HWND parent, int& x, int& y, int& w, int& hgt);
static void switchCameraSelection();
static void refreshCameraDevs();
static std::wstring firstRealCamera();
static std::wstring dsPathFor(const std::wstring& friendly);
static std::wstring mfLinkFor(const std::wstring& friendly);
// A camera's device identity: which enumeration produced it, and the path.
// DirectShow reports a moniker display name, MediaFoundation a symbolic link -
// two different strings for the SAME camera, so they must never be compared
// with each other (that reads as a replug every time one side briefly drops
// while the other still lists the device).
struct CamIdentity { int kind = 0; std::wstring path; }; // 0 none, 1 DS, 2 MF
static CamIdentity cameraIdentityFor(const std::wstring& friendly);
static void stopDsCapture();
static void dsShutdown();
static void openCameraSource(const std::wstring& t);
static gtx::Image grabDsFrame();
static std::wstring ciLower(std::wstring s);
// ---- Global mute hotkeys (mic F3 / speaker F2 defaults, Settings-changeable) ----
// Human name for a binding: "Ctrl + Alt + F3" (menus use the short form).
static void hotkeyNameFor(wchar_t* buf, int n, UINT mod, UINT vk) {
    if (n <= 0) return; buf[0] = 0;
    std::wstring s;
    if (mod & MOD_CONTROL) s += L"Ctrl + ";
    if (mod & MOD_SHIFT) s += L"Shift + ";
    if (mod & MOD_ALT) s += L"Alt + ";
    wchar_t kn[64] = {};
    UINT sc = MapVirtualKey(vk, MAPVK_VK_TO_VSC);
    if (sc && GetKeyNameText((sc << 16), kn, 64)) s += kn;
    else { wchar_t fb[16]; swprintf(fb, 16, L"Key 0x%X", vk); s += fb; }
    wcsncpy(buf, s.c_str(), (size_t)(n - 1));
    buf[n - 1] = 0;
}
static void hotkeyName(wchar_t* buf, int n) { hotkeyNameFor(buf, n, g_hotMod, g_hotVk); }
static void spkHotkeyName(wchar_t* buf, int n) { hotkeyNameFor(buf, n, g_spkHotMod, g_spkHotVk); }
static void hotkeyShortFor(wchar_t* buf, int n, UINT mod, UINT vk) { // "Ctrl+Alt+F3" for menus
    if (n <= 0) return; buf[0] = 0;
    std::wstring s;
    if (mod & MOD_CONTROL) s += L"Ctrl+";
    if (mod & MOD_SHIFT) s += L"Shift+";
    if (mod & MOD_ALT) s += L"Alt+";
    wchar_t kn[64] = {};
    UINT sc = MapVirtualKey(vk, MAPVK_VK_TO_VSC);
    if (sc && GetKeyNameText((sc << 16), kn, 64)) s += kn;
    else { wchar_t fb[16]; swprintf(fb, 16, L"0x%X", vk); s += fb; }
    wcsncpy(buf, s.c_str(), (size_t)(n - 1));
    buf[n - 1] = 0;
}
static void hotkeyShort(wchar_t* buf, int n) { hotkeyShortFor(buf, n, g_hotMod, g_hotVk); }
static void spkHotkeyShort(wchar_t* buf, int n) { hotkeyShortFor(buf, n, g_spkHotMod, g_spkHotVk); }
static bool hotkeyValid(UINT mod, UINT vk) {
    if (mod & ~(MOD_CONTROL | MOD_ALT | MOD_SHIFT)) return false; // no Win key
    if (!(mod & (MOD_CONTROL | MOD_ALT))) return false; // bare keys break typing
    if (vk < 0x08 || vk > 0xFE) return false;
    switch (vk) { // modifiers / system keys can never be the trigger
    case VK_CONTROL: case VK_MENU: case VK_SHIFT:
    case VK_LCONTROL: case VK_RCONTROL: case VK_LMENU: case VK_RMENU:
    case VK_LSHIFT: case VK_RSHIFT: case VK_LWIN: case VK_RWIN:
    case VK_ESCAPE: return false;
    }
    if (vk == VK_F4 && (mod & MOD_ALT)) return false; // never steal Alt+F4
    return true;
}
// (Re)register both bindings. No UI here: callers report failures.
static bool hotkeyApplyOne(HWND hw, UINT id, UINT mod, UINT vk) {
    UnregisterHotKey(hw, id);
    return RegisterHotKey(hw, id, mod, vk) != FALSE;
}
static bool hotkeyApply(HWND hw) {
    if (!hw) return false;
    bool micOk = hotkeyApplyOne(hw, HOT_MIC_ID, g_hotMod, g_hotVk);
    bool spkOk = hotkeyApplyOne(hw, HOT_SPK_ID, g_spkHotMod, g_spkHotVk);
    if (!micOk || !spkOk) actLog(L"hotkey register mic=%d spk=%d", micOk ? 1 : 0, spkOk ? 1 : 0);
    return micOk && spkOk;
}
// A stored chord can belong to another app (Ctrl+Alt+F3 does on some
// machines), and launching with a dead mute key is the worst outcome. Walk a
// short list of neighbours, keep the first that registers and persist it, so
// Settings and the next launch name the same binding. `note` receives the
// sentence explaining the replacement; empty when nothing had to be replaced.
static bool hotkeyFallback(HWND hw, bool spk, std::wstring* note) {
    static const UINT alt[] = {VK_F9, VK_F10, VK_F11, VK_F6, VK_F7, VK_F8};
    const int id = spk ? HOT_SPK_ID : HOT_MIC_ID;
    const UINT mod = spk ? g_spkHotMod : g_hotMod;
    const UINT other = spk ? g_hotVk : g_spkHotVk; // never share one chord
    wchar_t oldName[64];
    hotkeyNameFor(oldName, 64, mod, spk ? g_spkHotVk : g_hotVk);
    for (size_t i = 0; i < sizeof(alt) / sizeof(alt[0]); ++i) {
        if (alt[i] == other) continue;
        if (!hotkeyApplyOne(hw, id, mod, alt[i])) continue;
        // Store the chord that actually registered. Leaving the busy one
        // stored meant the mute key silently changed every launch (F8 here,
        // something else on the next machine state); the user asked for one
        // stable binding instead.
        if (spk) { g_spkHotVk = alt[i]; g_spkHotWantVk = alt[i]; }
        else { g_hotVk = alt[i]; g_hotWantVk = alt[i]; }
        savePrefs();
        wchar_t newName[64];
        hotkeyNameFor(newName, 64, mod, alt[i]);
        if (note) {
            *note = oldName;
            *note += L" was taken by another app \u2014 ";
            *note += spk ? L"speaker mute is now " : L"microphone mute is now ";
            *note += newName;
            *note += L" (saved)";
        }
        actLog(L"hotkey fallback %ls: %ls busy -> %ls", spk ? L"spk" : L"mic",
               oldName, newName);
        return true;
    }
    return false;
}
// Startup registration: the stored chords first, then the fallback above for
// whichever one is busy. Returns true when both bindings are live.
static bool hotkeyStartup(HWND hw, std::wstring* note) {
    if (note) note->clear();
    g_hotMod = g_hotWantMod; g_hotVk = g_hotWantVk; // start from the stored choice
    g_spkHotMod = g_spkHotWantMod; g_spkHotVk = g_spkHotWantVk;
    bool micOk = hotkeyApplyOne(hw, HOT_MIC_ID, g_hotMod, g_hotVk);
    bool spkOk = hotkeyApplyOne(hw, HOT_SPK_ID, g_spkHotMod, g_spkHotVk);
    std::wstring micNote, spkNote;
    if (!micOk) micOk = hotkeyFallback(hw, false, &micNote);
    if (!spkOk) spkOk = hotkeyFallback(hw, true, &spkNote);
    if (note) {
        if (micNote.size()) *note = micNote;
        if (spkNote.size()) { if (note->size()) *note += L"; "; *note += spkNote; }
        if (!micOk) {
            if (note->size()) *note += L"; ";
            *note += L"no free chord for microphone mute \u2014 set one in Settings";
        }
        if (!spkOk) {
            if (note->size()) *note += L"; ";
            *note += L"no free chord for speaker mute \u2014 set one in Settings";
        }
    }
    if (!micOk || !spkOk)
        actLog(L"hotkey register mic=%d spk=%d", micOk ? 1 : 0, spkOk ? 1 : 0);
    return micOk && spkOk;
}
static void hotkeyShowCur() {
    if (g_hotCur) {
        wchar_t b[64]; hotkeyName(b, 64);
        SetWindowText(g_hotCur, b);
        InvalidateRect(g_hotCur, nullptr, TRUE);
    }
    if (g_spkHotCur) {
        wchar_t b[64]; spkHotkeyName(b, 64);
        SetWindowText(g_spkHotCur, b);
        InvalidateRect(g_spkHotCur, nullptr, TRUE);
    }
    // The row above names the stored choice when its chord had to be replaced:
    // the value on the row is always the chord that really fires.
    if (g_hotLbl) {
        std::wstring t = L"Microphone mute hotkey";
        if (g_hotWantMod != g_hotMod || g_hotWantVk != g_hotVk) {
            wchar_t w[64]; hotkeyNameFor(w, 64, g_hotWantMod, g_hotWantVk);
            t += L" \u2014 "; t += w; t += L" is busy (another app)";
        }
        SetWindowText(g_hotLbl, t.c_str());
    }
    if (g_spkHotLbl) {
        std::wstring t = L"Speaker mute hotkey (both work in the tray; Esc cancels)";
        if (g_spkHotWantMod != g_spkHotMod || g_spkHotWantVk != g_spkHotVk) {
            wchar_t w[64]; hotkeyNameFor(w, 64, g_spkHotWantMod, g_spkHotWantVk);
            t = L"Speaker mute hotkey \u2014 "; t += w; t += L" is busy (another app)";
        }
        SetWindowText(g_spkHotLbl, t.c_str());
    }
}
// Master mic switch shared by the tray menu and the global hotkey:
// disabling stops the device NOW so calls see it go off immediately.
static void setMicOn(HWND hw, bool on, bool viaHotkey) {
    if (g_micOn == on) return;
    g_micOn = on;
    savePrefs(); // the v6 switch block must survive a hard kill, not just WM_DESTROY
    if (!on) {
        g_sess.clearCapture();
        stopMicTest();
        syncTestBtn();
        if (viaHotkey) {
            wchar_t b[64]; hotkeyName(b, 64);
            wchar_t m[192]; swprintf(m, 192, L"Microphone muted \u2014 %ls to unmute", b);
            setStatus(true, m);
        } else setStatus(true, L"Microphone disabled \u2014 enable it from the tray menu");
    } else {
        setStatus(true, L"Microphone enabled");
        syncTestBtn(); // a feed held off before the disable offers "Resume live feed" again
    }
    syncDeviceChecks();
    (void)hw;
}
// Master speaker switch shared by the tray menu and the global hotkey:
// same wording as the tray path so the state is unambiguous either way.
static void setSpkOn(HWND hw, bool on, bool viaHotkey) {
    if (g_spkOn == on) return;
    g_spkOn = on;
    savePrefs(); // the v6 switch block must survive a hard kill, not just WM_DESTROY
    if (!on) {
        micOutClose(g_monOut); // talkback follows the speaker master switch
        if (viaHotkey) {
            wchar_t b[64]; spkHotkeyName(b, 64);
            wchar_t m[192]; swprintf(m, 192, L"Speakers muted \u2014 %ls to unmute", b);
            setStatus(true, m);
        } else setStatus(true, L"Speakers disabled \u2014 enable them from the tray menu");
    } else {
        setStatus(true, L"Speakers enabled");
    }
    syncDeviceChecks();
    (void)hw;
}
// Master camera switch shared by the tray menu and the Settings page:
// same early-return + persist + status pattern as the mic/speaker ones.
static void setCamOn(HWND hw, bool on) {
    if (g_camOn == on) return;
    g_camOn = on;
    savePrefs(); // the v6 switch block must survive a hard kill, not just WM_DESTROY
    if (g_outCam) SetWindowText(g_outCam, g_camOn
        ? L"Output: Zanphar Camera (live)" : L"Output: Zanphar Camera (off)");
    setStatus(true, g_camOn ? L"Camera enabled"
        : L"Camera disabled \u2014 enable it from the tray menu");
    syncDeviceChecks();
    // Sharing reacts on the next frame tick: off releases the device at once
    // (the grace window is wound back), on clears the idle timer so a visible
    // preview takes it straight back.
    if (!on) {
        if (g_camIdleSince == 0) g_camIdleSince = GetTickCount() - 5000;
    } else {
        g_camIdleSince = 0;
    }
    (void)hw;
}
static void syncDeviceChecks() {
    if (g_setMicChk) setCheck(g_setMicChk, g_micOn);
    if (g_setSpkChk) setCheck(g_setSpkChk, g_spkOn);
    if (g_setCamChk) setCheck(g_setCamChk, g_camOn);
}
static void hotkeyEndCapture(HWND hw, const wchar_t* msg) {
    if (g_hotHook) { UnhookWindowsHookEx(g_hotHook); g_hotHook = nullptr; }
    g_hotCapture = false;
    if (g_btnHotChange) {
        SetWindowText(g_btnHotChange, L"Change\u2026");
        InvalidateRect(g_btnHotChange, nullptr, TRUE);
    }
    if (g_btnSpkHotChange) {
        SetWindowText(g_btnSpkHotChange, L"Change\u2026");
        InvalidateRect(g_btnSpkHotChange, nullptr, TRUE);
    }
    if (msg) setStatus(true, msg);
    (void)hw;
}
static void hotkeyCommit(HWND hw, UINT mod, UINT vk) {
    bool spk = (g_hotTarget == 1);
    UINT* pMod = spk ? &g_spkHotMod : &g_hotMod;
    UINT* pVk = spk ? &g_spkHotVk : &g_hotVk;
    UINT oMod = spk ? g_hotMod : g_spkHotMod; // the OTHER binding
    UINT oVk = spk ? g_hotVk : g_spkHotVk;
    const wchar_t* what = spk ? L"Speaker" : L"Microphone";
    wchar_t cur[64]; (spk ? spkHotkeyName : hotkeyName)(cur, 64);
    if (mod == oMod && vk == oVk) { // the two bindings must stay distinct
        hotkeyEndCapture(hw, nullptr);
        wchar_t m[192]; swprintf(m, 192,
            L"That is already the %ls hotkey \u2014 kept %ls",
            spk ? L"microphone" : L"speaker", cur);
        setStatus(false, m);
        actLog(L"hotkey capture rejected (duplicates other binding)");
        return;
    }
    UINT* pWantMod = spk ? &g_spkHotWantMod : &g_hotWantMod;
    UINT* pWantVk = spk ? &g_spkHotWantVk : &g_hotWantVk;
    UINT oldMod = *pMod, oldVk = *pVk;
    *pMod = mod; *pVk = vk;
    if (!hotkeyApply(hw)) { // taken by another app: keep the old binding
        *pMod = oldMod; *pVk = oldVk;
        hotkeyApply(hw);
        hotkeyEndCapture(hw, nullptr);
        wchar_t b[64]; (spk ? spkHotkeyName : hotkeyName)(b, 64);
        wchar_t m[192]; swprintf(m, 192,
            L"That hotkey is already used by another app \u2014 kept %ls", b);
        setStatus(false, m);
        actLog(L"hotkey commit failed (busy), kept %ls", b);
        return;
    }
    *pWantMod = mod; *pWantVk = vk; // an explicit pick is the stored choice
    savePrefs();
    hotkeyShowCur();
    hotkeyEndCapture(hw, nullptr);
    wchar_t b[64]; (spk ? spkHotkeyName : hotkeyName)(b, 64);
    wchar_t m[192]; swprintf(m, 192, L"%ls hotkey set to %ls", what, b);
    setStatus(true, m);
    actLog(L"hotkey set %ls -> %ls", spk ? L"spk" : L"mic", b);
}
static LRESULT CALLBACK HotkeyHook(int nCode, WPARAM w, LPARAM l) {
    if (nCode == HC_ACTION && (w == WM_KEYDOWN || w == WM_SYSKEYDOWN)) {
        auto* k = (KBDLLHOOKSTRUCT*)l;
        UINT vk = (UINT)k->vkCode;
        if (vk == VK_ESCAPE) { // cancel, swallow the Esc (it does nothing here)
            hotkeyEndCapture(g_hotHwnd,
                g_hotTarget == 1 ? L"Speaker hotkey unchanged" : L"Microphone hotkey unchanged");
            actLog(L"hotkey capture cancelled");
            return 1;
        }
        switch (vk) { // lone modifiers: keep waiting for the real key
        case VK_CONTROL: case VK_LCONTROL: case VK_RCONTROL:
        case VK_MENU: case VK_LMENU: case VK_RMENU:
        case VK_SHIFT: case VK_LSHIFT: case VK_RSHIFT:
        case VK_LWIN: case VK_RWIN:
            return CallNextHookEx(g_hotHook, nCode, w, l);
        }
        UINT mod = 0;
        if (GetAsyncKeyState(VK_CONTROL) & 0x8000) mod |= MOD_CONTROL;
        if (GetAsyncKeyState(VK_MENU) & 0x8000) mod |= MOD_ALT;
        if (GetAsyncKeyState(VK_SHIFT) & 0x8000) mod |= MOD_SHIFT;
        if ((GetAsyncKeyState(VK_LWIN) & 0x8000) || (GetAsyncKeyState(VK_RWIN) & 0x8000) ||
                !(mod & (MOD_CONTROL | MOD_ALT))) {
            setStatus(false,
                L"Add Ctrl or Alt (no Windows key) \u2014 bare keys would break typing");
            return CallNextHookEx(g_hotHook, nCode, w, l); // pass through, keep armed
        }
        if (vk == VK_F4 && (mod & MOD_ALT)) {
            setStatus(false, L"Alt+F4 closes windows \u2014 pick another hotkey");
            return CallNextHookEx(g_hotHook, nCode, w, l);
        }
        hotkeyCommit(g_hotHwnd, mod, vk);
        return 1; // swallow the committing key (no side effects elsewhere)
    }
    return CallNextHookEx(g_hotHook, nCode, w, l);
}
// Tray menu dispatch, shared by the popup (TPM_RETURNCMD) and any async
// WM_COMMAND delivery: toggling stops the device NOW so calls see it
// go off immediately; re-enabling resumes hands-free.
static void trayCommand(HWND hw, UINT id) {
    if (id == ID_TRAY_OPEN) {
        if (IsIconic(hw)) ShowWindow(hw, SW_RESTORE);
        else ShowWindow(hw, SW_SHOW);
        SetForegroundWindow(hw);
        actLog(L"tray menu: Show");
        return;
    }
    if (id == ID_TRAY_QUIT) {
        if (!confirmQuitAllowed(hw)) { actLog(L"tray menu: Quit cancelled"); return; }
        actLog(L"tray menu: Quit confirmed");
        trayRemove();
        DestroyWindow(hw);
        return;
    }
    if (id == ID_TRAY_MIC || id == ID_TRAY_SPK || id == ID_TRAY_CAM) {
        if (id == ID_TRAY_MIC) {
            setMicOn(hw, !g_micOn, false);
            actLog(L"tray menu: mic %ls", g_micOn ? L"on" : L"off");
            return;
        }
        if (id == ID_TRAY_SPK) {
            setSpkOn(hw, !g_spkOn, false);
            actLog(L"tray menu: spk %ls", g_spkOn ? L"on" : L"off");
            return;
        }
        setCamOn(hw, !g_camOn);
        actLog(L"tray menu: cam %ls", g_camOn ? L"on" : L"off");
        return;
    }
    if (id == ID_TRAY_SHARE) {
        g_camShareIdle = !g_camShareIdle;
        // An explicit "free the camera" click wins over keep-powered, which
        // would otherwise hold the device open and make the switch a no-op.
        if (g_camShareIdle && g_keepPowered) {
            g_keepPowered = false;
            if (g_setKeepPowerChk) setCheck(g_setKeepPowerChk, false);
        }
        savePrefs(); // survive a hard kill, same as the device switches
        actLog(L"tray menu: share %ls", g_camShareIdle ? L"on" : L"off");
        setStatus(true, g_camShareIdle
            ? L"Camera sharing on \u2014 the webcam is freed whenever nothing needs it"
            : L"Camera sharing off \u2014 this app keeps the webcam");
        if (!g_camShareIdle) g_camIdleSince = 0;
        return;
    }
}
static void hotkeyBeginCapture(HWND hw, int target) {
    g_hotCapture = true;
    g_hotTarget = target;
    g_hotHwnd = hw;
    HWND btn = (target == 1) ? g_btnSpkHotChange : g_btnHotChange;
    if (btn) {
        SetWindowText(btn, L"Press keys\u2026");
        InvalidateRect(btn, nullptr, TRUE);
    }
    if (!g_hotHook)
        g_hotHook = SetWindowsHookEx(WH_KEYBOARD_LL, HotkeyHook, GetModuleHandle(nullptr), 0);
    setStatus(true, target == 1 ? L"Press the new speaker hotkey \u2014 Esc cancels"
                                : L"Press the new microphone hotkey \u2014 Esc cancels");
    actLog(L"hotkey capture begin (%ls)", target == 1 ? L"spk" : L"mic");
}
// ---- Camera open worker ---------------------------------------------------
// Opening a camera can block for minutes inside MF/KS activation, so it must
// not run on the UI thread (the symptom was an unpainted white window). One
// OWNED worker serializes every open instead of a detached thread: requests are
// queued and the latest pick wins, so a switch always lands on the source the
// user chose last and concurrent graph rebuilds on one device are impossible.
// Status text is marshalled to the UI thread (see setStatus), and shutdown can
// wait for the worker instead of freeing camera state out from under it.
static std::mutex g_camMu;
static std::condition_variable g_camCv;
static std::wstring g_camWant;   // latest requested source
// Watchdog state: when an open started (tick ms, 0 = idle) and whether the
// "not responding" line was already reported. A device open can block inside
// COM for minutes, and without this the UI only ever said "Opening X".
static volatile LONG g_camOpenStartMs = 0;
// Worker-owned: 1 while the last open actually left a camera streaming (any
// source except the test pattern). The UI watchdog uses it to tell "the camera
// stopped delivering" from "no camera is open at all".
static volatile LONG g_camLive = 0;
static volatile LONG g_camOpenWarned = 0;
// ---- Camera stack preflight ---------------------------------------------
// Every open funnels through the Windows Camera Frame Server, and when that
// service cannot start (this machine: 0x80070002) the MF/KS activation does not
// fail, it BLOCKS. A blocked call never returns, so the single camera worker
// was lost for the rest of the session: no switch, no retry, restart only.
// Probe the service first (bounded, cheap) and refuse to open while it is
// broken, with a message that says what to do; the worker then stays free.
static volatile LONG g_camStackDead = 0;      // 1 = last probe found it broken
static volatile LONG g_camStackCheckedMs = 0; // tick of the last probe (0 = none)
static volatile LONG g_camStackErr = 0;       // Frame Server exit code when dead
static const DWORD kCamProbeTtlMs = 30000;    // healthy answers are re-probed at most this often

// One bounded examination of the service. Passive first: a service that already
// died with an error is the exact fault and costs one query. Only a cleanly
// stopped service is started on our terms (it is demand-start, so that is what
// a camera open would do anyway) and watched for at most 2.5 s.
// svcName exists for the self-test in WinMain, which runs this same code
// against services that are healthy; the app always passes FrameServer.
static bool camStackBrokenNow(DWORD* errOut, const wchar_t* svcName = L"FrameServer") {
    *errOut = 0;
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!scm) return false; // cannot look: let the device open decide
    // Query rights only: a standard user is NOT granted SERVICE_START on this
    // service, and opening with start rights fails outright - which used to make
    // the whole preflight pass silently while the service was dead.
    SC_HANDLE svc = OpenServiceW(scm, svcName, SERVICE_QUERY_STATUS);
    if (!svc) { CloseServiceHandle(scm); return false; } // no rights: let the open decide
    bool broken = false;
    SERVICE_STATUS_PROCESS ssp{};
    DWORD need = 0;
    bool have = QueryServiceStatusEx(svc, SC_STATUS_PROCESS_INFO,
        (LPBYTE)&ssp, sizeof(ssp), &need) != FALSE;
    if (have && ssp.dwCurrentState == SERVICE_RUNNING) {
        broken = false;
    } else if (have && ssp.dwCurrentState != SERVICE_STOPPED) {
        broken = false; // starting/stopping: give the open a chance
    } else if (have && ssp.dwWin32ExitCode != ERROR_SUCCESS &&
               ssp.dwWin32ExitCode != ERROR_SERVICE_NEVER_STARTED) {
        broken = true; // died at start: exactly the fault that wedges the worker
        *errOut = ssp.dwWin32ExitCode;
    } else {
        // Cleanly stopped: start it on our terms and watch. Needs SERVICE_START;
        // without it the answer stays "unknown" and the open is allowed.
        SC_HANDLE starter = OpenServiceW(scm, svcName,
            SERVICE_QUERY_STATUS | SERVICE_START);
        if (starter) {
            if (!StartServiceW(starter, 0, nullptr)) {
                DWORD e = GetLastError();
                if (e != ERROR_SERVICE_ALREADY_RUNNING) { broken = true; *errOut = e; }
            } else {
                for (int i = 0; i < 25; ++i) { // <= 2.5 s, then stop guessing
                    Sleep(100);
                    SERVICE_STATUS_PROCESS s{};
                    if (!QueryServiceStatusEx(starter, SC_STATUS_PROCESS_INFO,
                            (LPBYTE)&s, sizeof(s), &need))
                        break;
                    if (s.dwCurrentState == SERVICE_RUNNING) { broken = false; break; }
                    if (s.dwCurrentState == SERVICE_STOPPED) {
                        broken = true;
                        *errOut = s.dwWin32ExitCode ? s.dwWin32ExitCode
                                                    : ERROR_SERVICE_NOT_ACTIVE;
                        break;
                    }
                }
            }
            CloseServiceHandle(starter);
        }
    }
    CloseServiceHandle(svc);
    CloseServiceHandle(scm);
    return broken;
}
// Cached verdict (worker thread only, but the cache is read from the UI thread
// by nothing else, so a plain interlocked exchange is enough).
static bool camPreflightBlocks(DWORD* errOut) {
    if (errOut) *errOut = 0;
    LONG checked = InterlockedCompareExchange(&g_camStackCheckedMs, 0, 0);
    if (checked && (DWORD)(GetTickCount() - (DWORD)checked) < kCamProbeTtlMs) {
        bool dead = InterlockedCompareExchange(&g_camStackDead, 0, 0) != 0;
        if (dead && errOut)
            *errOut = (DWORD)InterlockedCompareExchange(&g_camStackErr, 0, 0);
        return dead;
    }
    DWORD err = 0;
    bool broken = camStackBrokenNow(&err);
    InterlockedExchange(&g_camStackErr, (LONG)err);
    InterlockedExchange(&g_camStackCheckedMs, (LONG)GetTickCount());
    InterlockedExchange(&g_camStackDead, broken ? 1 : 0);
    if (errOut) *errOut = err;
    return broken;
}
// Retry must re-examine a service the user may have repaired in the meantime.
static void camStackForget() {
    InterlockedExchange(&g_camStackDead, 0);
    InterlockedExchange(&g_camStackCheckedMs, 0);
    InterlockedExchange(&g_camStackErr, 0);
}
// (VFW driver index, dropdown entry text). Filled once at startup and never
// mutated, so the camera worker may read it without a lock.
static std::vector<std::pair<int, std::wstring>> g_vfwEntryText;
// The source that is ACTUALLY streaming right now (empty = none). Written only
// by the camera worker: the dropdown is re-synced to it, so it can't keep
// claiming a device that is not the one feeding the preview.
static std::wstring g_openSource;
// The source the user asked for (last open request), independent of what a
// rescan happens to select: a camera that comes back is reopened, not
// silently replaced by another one.
static std::wstring g_camDesired;
// Device instance path behind the last open request (UI thread only). A
// replug re-enumerates the camera under a NEW instance id while the friendly
// name stays the same, so this is the only way to tell a live stream from a
// dead one whose name still matches the list.
static CamIdentity g_camOpenId;
static bool g_camHasWork = false, g_camQuit = false;
static HANDLE g_camThread = nullptr; // owned; joined by stopCameraWorker

static DWORD WINAPI camOpenWorker(void*) {
    for (;;) {
        std::wstring t;
        {
            std::unique_lock<std::mutex> lk(g_camMu);
            g_camCv.wait(lk, [] { return g_camHasWork || g_camQuit; });
            if (g_camQuit && !g_camHasWork) return 0;
            t = g_camWant;   // latest pick replaces any queued request
            g_camHasWork = false;
        }
        if (!t.empty()) // empty = a sharing release, not an open
            setStatus(true, L"Opening " + t + L"\u2026"); // posted to the UI thread
        actLog(L"camera open begin: %ls", t.c_str());
        InterlockedExchange(&g_camLive, 0); // nothing is live while opening
        g_camFormat.clear(); g_camBackend.clear(); // a stale format must not outlive its camera
        openCameraSource(t);
        InterlockedExchange(&g_camLive,
            (!g_openSource.empty() && g_openSource != L"Test pattern") ? 1 : 0);
        InterlockedExchange(&g_camOpenStartMs, 0); // back to idle: watchdog off
        actLog(L"camera open done (open=%ls)", g_openSource.c_str());
        // What the driver really gave us, next to the preset when they differ:
        // the preset is only a request, and this is the answer.
        if (!g_camFormat.empty()) {
            std::wstring line = camFormatNote();
            if (!g_camBackend.empty()) { line += L" ["; line += g_camBackend; line += L"]"; }
            actLog(L"camera format: %ls", line.c_str());
        } else if (!g_openSource.empty() && g_openSource != L"Test pattern") {
            actLog(L"camera format: the driver did not report one");
        }
        // A failed open can leave another path streaming (the VFW fallback for
        // the same device), so once nothing is queued the dropdown is
        // re-synced to the source that is really live. While a
        // newer pick is queued it is skipped: that pick opens next and syncs.
        bool idle = false;
        std::wstring truth;
        {
            std::lock_guard<std::mutex> lk(g_camMu);
            idle = (!g_camHasWork && !g_camQuit);
            if (idle) truth = g_openSource;
        }
        if (idle && !truth.empty()) {
            auto* p = new std::wstring(truth);
            if (!PostMessage(g_mainWnd, WM_CAMSYNC, 0, (LPARAM)p)) delete p;
        }
    }
}
// userIntent = the USER asked for this source (dropdown pick, Retry, startup
// restore). An automatic switch - refreshCameraDevs moving off a camera that
// was unplugged - passes false so the user's pick survives and is restored
// when that device comes back.
static void requestCameraOpen(const std::wstring& t, bool userIntent = true) {
    std::lock_guard<std::mutex> lk(g_camMu);
    // A worker that went into a device open never comes back, and with it the
    // only camera thread is gone for the session. The preflight does not make
    // that unreachable: it can pass while the stack is healthy, the open then
    // hang in the driver, and the Frame Server die meanwhile - so Retry would
    // queue forever. Replace the worker ONLY then, because the replacement
    // refuses at its own preflight before touching any camera state and so
    // cannot race the stuck thread (which is left to die with the process;
    // closing its handle does not end it). With a healthy stack the old rule
    // stands - one owner.
    LONG startedAt = InterlockedCompareExchange(&g_camOpenStartMs, 0, 0);
    if (g_camThread && startedAt &&
            (DWORD)(GetTickCount() - (DWORD)startedAt) > 20000 &&
            InterlockedCompareExchange(&g_camStackDead, 0, 0)) {
        CloseHandle(g_camThread);
        g_camThread = nullptr;
        InterlockedExchange(&g_camOpenStartMs, 0);
        InterlockedExchange(&g_camOpenWarned, 0);
        actLog(L"camera worker stuck in a device open - starting a fresh one "
               L"(preflight says the camera stack is broken, so it touches no state)");
    }
    g_camWant = t;
    if (userIntent) g_camDesired = t;
    g_camOpenId = cameraIdentityFor(t);
    g_camHasWork = true;
    if (!g_camThread) {
        g_camThread = CreateThread(nullptr, 0, camOpenWorker, nullptr, 0, nullptr);
        if (!g_camThread) { g_camHasWork = false; actLog(L"camera open: CreateThread failed"); return; }
    }
    actLog(L"camera open queued: %ls", t.c_str());
    InterlockedExchange(&g_camOpenWarned, 0);
    InterlockedExchange(&g_camOpenStartMs, (LONG)GetTickCount());
    g_camCv.notify_one();
}
static void startCameraOpenAsync() { requestCameraOpen(goldComboTextW(g_camSrc)); }
// ---- camera sharing ------------------------------------------------------
// The physical webcam accepts exactly ONE streaming client: a second consumer
// gets no samples at all (DirectShow) or MF_E_HW_MFT_FAILED_START_STREAMING
// (Media Foundation). Sharing it therefore cannot mean two clients at once; it
// means this app holds the device only while it really needs frames - its own
// on-screen preview, or another app pulling the virtual camera (reader leases,
// see vcam_shm.h) - and closes it the rest of the time, so the Windows Camera
// app, Teams, or OBS can open the real camera. The virtual camera has no such
// limit and keeps serving every app at once.
static std::wstring cameraShareSource() {
    if (!g_camDesired.empty()) return g_camDesired;
    return goldComboTextW(g_camSrc);
}
static void cameraSharingTick(bool previewLive) {
    DWORD now = GetTickCount();
    if (!g_camShareIdle || g_keepPowered) {
        // Sharing off, or keep-powered on: hold the device for the session.
        if (g_camReleased) {
            g_camReleased = false;
            requestCameraOpen(cameraShareSource(), false);
        }
        return;
    }
    // The worker finished a reacquire: the device is open again.
    if (g_camReleased && InterlockedCompareExchange(&g_camLive, 0, 0)) {
        g_camReleased = false;
        g_camIdleSince = 0;
        actLog(L"sharing: camera back (%ls)", g_openSource.c_str());
        return;
    }
    // Test pattern: no device is involved at all, so there is nothing to
    // release or reacquire. Without this the release branch below fired
    // (want was false because the pattern needs no camera), which published a
    // black frame, queued an EMPTY open and re-synced the dropdown to it: the
    // pattern selection was erased, wantTestPattern() went false, and the
    // preview sat black under a LIVE badge - every video effect then looked
    // broken because nothing was being processed.
    if (wantTestPattern()) {
        g_camIdleSince = 0;
        g_camReleased = false;
        return;
    }
    std::wstring src = cameraShareSource();
    bool want = g_camOn && !wantTestPattern() && !src.empty();
    bool need = want && (previewLive || vcam_shm::readerCount() > 0);
    if (need) {
        g_camIdleSince = 0;
        if (!g_camReleased) return;
        // Politely, not in a loop: another app may be holding the device, and
        // the kernel needs a moment after anyone lets go of it.
        if (g_camLastAcquireAt && (DWORD)(now - g_camLastAcquireAt) < 4000) return;
        g_camLastAcquireAt = now;
        actLog(L"sharing: taking the camera back (%ls)", src.c_str());
        requestCameraOpen(src, false);
        setStatus(true, L"Taking the camera back\u2026");
        return;
    }
    g_camLastAcquireAt = 0;
    if (g_camReleased) return;
    if (!g_camIdleSince) { g_camIdleSince = now; return; }
    if ((DWORD)(now - g_camIdleSince) < 4000) return; // grace: never flap
    g_camReleased = true;
    g_camIdleSince = 0;
    // One black frame first: consumers must see "off", never a frozen last
    // frame. publishVcamTick keeps the bus fresh while the device is closed.
    gtx::Image black; black.w = 640; black.h = 360;
    black.px.assign((size_t)640 * 360 * 3, 0);
    g_frame = black;
    publishVcamFrame();
    requestCameraOpen(std::wstring(), false); // the worker owns the graph
    actLog(L"sharing: released the camera (preview=%d cam=%d readers kept it=%d)",
        previewLive ? 1 : 0, g_camOn ? 1 : 0, need ? 1 : 0);
    setStatus(true, g_camOn
        ? L"Camera released \u2014 other apps can use it"
        : L"Camera off \u2014 device released to other apps");
    if (g_preview) InvalidateRect(g_preview, nullptr, FALSE);
}
// In-app retry: drop the cached verdict (the service may have been repaired
// since), then ask for the open again. Cheap either way - a still-dead stack is
// reported from the preflight without touching the device.
static void retryCameraOpen() {
    camStackForget();
    // The camera may only just have become usable (driver repaired, webcam
    // plugged back in), and the list was filled before that: re-enumerate, then
    // move off the placeholder if a real camera is listed.
    refreshCameraDevs();
    std::wstring real = firstRealCamera();
    if (wantTestPattern() && !real.empty() && g_camSrc) goldComboSelectText(g_camSrc, real);
    std::wstring t = goldComboTextW(g_camSrc);
    actLog(L"camera retry pressed (%ls)", t.empty() ? L"no source" : t.c_str());
    setStatus(true, t.empty() ? std::wstring(L"Retrying camera\u2026")
                              : L"Retrying " + t + L"\u2026");
    startCameraOpenAsync();
}
// Settings > Reset Frame Server. Every Media Foundation camera is hosted by
// the Windows Camera Frame Server, and when that service wedges the device
// open blocks forever - the preflight reports exactly that (0x80070002 on this
// machine). Only an administrator may restart it, so the click runs ONE
// elevated sc.exe stop/start, then forgets the cached verdict and reopens the
// camera: the old graph died with the service it was attached to.
static constexpr UINT WM_FSRESET = WM_APP + 51; // w: 1 restarted, 2 declined, 3 failed
// Startup hotkey report (lParam = std::wstring*): posted after the camera open
// so the line explaining a taken default is not overwritten by it at once.
static constexpr UINT WM_HOTNOTE = WM_APP + 52;
// Restart a service through the service-control API: request STOP, wait for
// SERVICE_STOPPED, request START, wait for SERVICE_RUNNING. The verdict is the
// service's own final state, so there is no shell, no pause guessed from a
// ping, and no exit code to reinterpret (the old sc.exe chain needed a special
// case for "already running" that could also hide a stop that never happened).
static bool restartService(const wchar_t* name, DWORD* errOut) {
    if (errOut) *errOut = 0;
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!scm) { if (errOut) *errOut = GetLastError(); return false; }
    SC_HANDLE svc = OpenServiceW(scm, name,
        SERVICE_QUERY_STATUS | SERVICE_STOP | SERVICE_START);
    if (!svc) {
        if (errOut) *errOut = GetLastError(); // 5 = ERROR_ACCESS_DENIED: needs admin
        CloseServiceHandle(scm);
        return false;
    }
    auto waitForState = [&](DWORD want, DWORD ms) {
        SERVICE_STATUS st{};
        for (DWORD t = 0; t <= ms; t += 200) {
            if (!QueryServiceStatus(svc, &st)) return false;
            if (st.dwCurrentState == want) return true;
            Sleep(200);
        }
        return false;
    };
    SERVICE_STATUS st{};
    if (ControlService(svc, SERVICE_CONTROL_STOP, &st)) {
        if (!waitForState(SERVICE_STOPPED, 15000)) {
            if (errOut) *errOut = ERROR_SERVICE_REQUEST_TIMEOUT;
            CloseServiceHandle(svc); CloseServiceHandle(scm);
            return false;
        }
    } else {
        DWORD e = GetLastError();
        if (e != ERROR_SERVICE_NOT_ACTIVE) { // 1062: already stopped, just start
            if (errOut) *errOut = e;
            CloseServiceHandle(svc); CloseServiceHandle(scm);
            return false;
        }
    }
    if (!StartServiceW(svc, 0, nullptr)) {
        DWORD e = GetLastError();
        if (e != ERROR_SERVICE_ALREADY_RUNNING) {
            if (errOut) *errOut = e;
            CloseServiceHandle(svc); CloseServiceHandle(scm);
            return false;
        }
    }
    bool running = waitForState(SERVICE_RUNNING, 20000);
    if (!running && errOut) *errOut = ERROR_SERVICE_REQUEST_TIMEOUT;
    CloseServiceHandle(svc); CloseServiceHandle(scm);
    return running;
}
static void resetFrameServer(HWND hw) {
    if (g_fsResetBusy) { setStatus(true, L"Camera service restart is already running"); return; }
    g_fsResetBusy = true;
    actLog(L"frame server: reset requested");
    setStatus(true, L"Restarting the Windows camera service\u2026");
    if (g_btnFsReset) {
        SetWindowText(g_btnFsReset, L"Restarting\u2026");
        InvalidateRect(g_btnFsReset, nullptr, TRUE);
    }
    // Close our own graph first: it lives inside the service being restarted,
    // so leaving it open would race a stream that can never come back.
    requestCameraOpen(std::wstring(), false);
    gtx::Image black; black.w = 640; black.h = 360;
    black.px.assign((size_t)640 * 360 * 3, 0);
    g_frame = black;
    if (g_preview) InvalidateRect(g_preview, nullptr, FALSE);
    std::thread([hw] {
        DWORD err = 0;
        int stage = 0;
        if (restartService(L"FrameServer", &err)) {
            stage = 1; // the service answered STOPPED then RUNNING
        } else if (err == ERROR_ACCESS_DENIED) {
            // A standard user may not stop/start a service. Run the same helper
            // in an elevated copy of THIS exe (one UAC prompt); its exit code
            // is the answer, because the child reaches the same verdict.
            DWORD code = (DWORD)-1;
            bool ran = runElevatedWait(hw, exePath(), L"--restart-frame-server",
                exeFolder(), 90000, &code);
            stage = !ran ? ((code == ERROR_CANCELLED) ? 2 : 3)
                         : (code == 0 ? 1 : 3);
        } else {
            stage = 3; // refused or never reached RUNNING, even as ourselves
        }
        PostMessage(hw, WM_FSRESET, (WPARAM)stage, 0);
    }).detach();
}
// False = the worker is blocked in an uninterruptible device open. The caller
// must then leave camera state alone: freeing it under the thread is the bug
// this whole mechanism exists to avoid.
static bool stopCameraWorker() {
    HANDLE th = nullptr;
    {
        std::lock_guard<std::mutex> lk(g_camMu);
        g_camQuit = true;
        g_camHasWork = false;
        th = g_camThread;
        g_camThread = nullptr;
    }
    g_camCv.notify_all();
    if (!th) return true;
    bool done = WaitForSingleObject(th, 3000) == WAIT_OBJECT_0;
    CloseHandle(th);
    if (!done) actLog(L"camera worker still busy at shutdown - camera state left alone");
    return done;
}
static LRESULT CALLBACK WndProc(HWND hw, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_MEASUREITEM) {
        MEASUREITEMSTRUCT* ms = (MEASUREITEMSTRUCT*)l;
        // Row height is design pixels: 22 holds the 15 px face at 100%, and at
        // 200% the 30 px face needs the scaled 44, or every row clips.
        if (ms->CtlType == ODT_LISTBOX) { ms->itemHeight = S(22); return TRUE; }
    }
    if (m == WM_DRAWITEM) {
        DRAWITEMSTRUCT* d = (DRAWITEMSTRUCT*)l;
        if (d->CtlType == ODT_BUTTON) {
            if (d->hwndItem == g_navMic || d->hwndItem == g_navSpk || d->hwndItem == g_navCam || d->hwndItem == g_navSet || d->hwndItem == g_navSpecs) {
                int icon = (d->hwndItem == g_navMic) ? 0 : (d->hwndItem == g_navSpk) ? 1 : (d->hwndItem == g_navCam) ? 2 : (d->hwndItem == g_navSet) ? 3 : 4;
                bool sel = (d->hwndItem == g_navMic && g_page == 0) ||
                           (d->hwndItem == g_navSpk && g_page == 1) ||
                           (d->hwndItem == g_navCam && g_page == 2) ||
                           (d->hwndItem == g_navSet && g_page == 3) ||
                           (d->hwndItem == g_navSpecs && g_page == 4);
                drawNavButton(d, icon, sel);
                return TRUE;
            }
            if (d->hwndItem == g_testBtn) {
                wchar_t t[64] = {};
                GetWindowText(g_testBtn, t, 64);
                drawGoldButton(d, t[0] ? t : L"Stop live feed", g_sess.cableLive(),
                    true, IsWindowEnabled(g_testBtn) != FALSE);
                return TRUE;
            }
            if (d->hwndItem == g_micTestBtn) {
                wchar_t t[64] = {};
                GetWindowText(g_micTestBtn, t, 64);
                drawGoldButton(d, t[0] ? t : L"Test microphone", g_sess.testing(),
                    true, IsWindowEnabled(g_micTestBtn) != FALSE);
                return TRUE;
            }
            if (g_gear && d->hwndItem == g_gear) { drawGear(d); return TRUE; }
            if (d->hwndItem == g_btnUnmute) {
                // Steady face: no pressed fill, no focus rect (fixed in
                // drawGoldButton) - a click must not change how it looks.
                wchar_t t[64] = {};
                GetWindowText(g_btnUnmute, t, 64);
                drawGoldButton(d, t[0] ? t : L"Unmute in Windows", false, false);
                return TRUE;
            }
            if (d->hwndItem == g_btnGpuRestart || d->hwndItem == g_btnDrvDlg ||
                    d->hwndItem == g_btnCableInstall ||
                    d->hwndItem == g_btnRescanSpk || d->hwndItem == g_btnRescanMic ||
                    d->hwndItem == g_btnCamRetry || d->hwndItem == g_btnFsReset ||
                    d->hwndItem == g_wmBtn || d->hwndItem == g_wmClearBtn ||
                    d->hwndItem == g_btnSpecShow || d->hwndItem == g_btnDiagShow ||
                    d->hwndItem == g_btnHotChange || d->hwndItem == g_btnHotReset ||
                    d->hwndItem == g_btnSpkHotChange || d->hwndItem == g_btnSpkHotReset) {
                wchar_t t[64] = {};
                GetWindowText(d->hwndItem, t, 64);
                drawGoldButton(d, t[0] ? t : L"Action", false);
                return TRUE;
            }
            if (findCombo(d->hwndItem)) { drawGoldComboField(d); return TRUE; }
        }
        if (d->CtlType == ODT_LISTBOX) { drawGoldComboRow(d); return TRUE; }
    }
    if (m == WM_CTLCOLORSTATIC || m == WM_CTLCOLOREDIT || m == WM_CTLCOLORLISTBOX) {
        HDC hdc = (HDC)w; HWND ctl = (HWND)l;
        // Dropdown closed fields (DROPDOWNLIST) + open lists: black bg, gold text.
        if (ctl == g_micSrc || ctl == g_svMode || ctl == g_spkSrc || ctl == g_camSrc || ctl == g_camRes || ctl == g_bgMode ||
            ctl == g_filterMode || ctl == g_lensMode ||
            m == WM_CTLCOLORLISTBOX) {
            SetBkColor(hdc, COL_BG); SetBkMode(hdc, TRANSPARENT);
            SetTextColor(hdc, COL_GOLD);
            return (LRESULT)g_bgBrush;
        }
        SetBkColor(hdc, COL_BG); SetBkMode(hdc, TRANSPARENT);
        if (ctl == g_status) SetTextColor(hdc, g_hasError ? COL_RED : COL_GREEN);
        else if (ctl == g_statusNote) SetTextColor(hdc, COL_DIM); // subordinate line
        else {
            // Gold means "section header" and nothing else: the builder says so
            // when it creates the label (label(..., gold=true)) instead of this
            // guessing from the text, which used to colour any label containing
            // "strength"/"blur"/"source" and left a page half gold, half white.
            SetTextColor(hdc, GetProp(ctl, L"goldLabel") ? COL_GOLD : COL_TEXT);
        }
        return (LRESULT)g_bgBrush;
    }
    if (m == WM_CTLCOLORBTN) {
        HDC hdc = (HDC)w; HWND ctl = (HWND)l;
        SetBkColor(hdc, COL_BG); SetBkMode(hdc, TRANSPARENT);
        // Left device tabs: selected = yellow, others = gold (Broadcast nav feel).
        if (ctl == g_navMic || ctl == g_navSpk || ctl == g_navCam) {
            bool sel = (ctl == g_navMic && g_page == 0) || (ctl == g_navSpk && g_page == 1) || (ctl == g_navCam && g_page == 2);
            SetTextColor(hdc, sel ? COL_YELLOW : COL_GOLD);
        }
        else SetTextColor(hdc, COL_TEXT);
        return (LRESULT)g_bgBrush;
    }
    if (m == WM_COMMAND) {
        HWND src = (HWND)l; WORD code = HIWORD(w);
        // Custom gold dropdowns (field toggle + popup commit/cancel).
        if (goldComboCommand(src, code)) {
            // NOTE: src is the popup LIST on commit, never the field button:
            // compare combos (like the camera/mic branches below), not HWNDs.
            if (g_closeBehav && findCombo(src) && findCombo(src) == findCombo(g_closeBehav)) {
                std::wstring t = goldComboTextW(g_closeBehav);
                if (t == L"Minimize to system tray") g_trayBehavior = 1;
                else if (t == L"Close to system tray") g_trayBehavior = 2;
                else g_trayBehavior = 0;
                savePrefs();
            }
            if (g_instMode && findCombo(src) && findCombo(src) == findCombo(g_instMode)) {
                std::wstring t = goldComboTextW(g_instMode);
                g_instanceMode = (t == L"Multiple instances (not recommended)") ? 1 : 0;
                savePrefs();
            }
            if (g_uiSize && findCombo(src) && findCombo(src) == findCombo(g_uiSize)) {
                std::wstring t = goldComboTextW(g_uiSize);
                int pct = (t == L"Automatic") ? 0 : _wtoi(t.c_str()); // "150%" -> 150
                if (pct != g_uiScalePct) {
                    g_uiScalePct = pct;
                    savePrefs();
                    wchar_t msg[96];
                    if (pct) swprintf(msg, 96, L"Interface size %d%% saved - restart to apply", pct);
                    else wcscpy(msg, L"Interface size Automatic saved - restart to apply");
                    setStatus(true, msg);
                }
            }
            // Background image picked (commit only: field clicks just open).
            if (code == LBN_SELCHANGE && g_bgSrc && findCombo(src) && findCombo(src) == findCombo(g_bgSrc)) {
                applyBgSelection(hw);
            }
            // Camera source changed (list commit only; field clicks just toggle).
            if (code == LBN_SELCHANGE && g_camSrc && findCombo(src) && findCombo(src) == findCombo(g_camSrc)) {
                startCameraOpenAsync();
            }
            // Resolution/fps changed: retime the worker so 60 fps is actually
            // processed at 60 fps, then reopen so the driver renegotiates the
            // format (the capture paths read camPreset()).
            if (code == LBN_SELCHANGE && g_camRes && findCombo(src) &&
                    findCombo(src) == findCombo(g_camRes)) {
                int i = camPresetIndexForText(goldComboTextW(g_camRes));
                if (i >= 0 && i != g_camPreset) {
                    g_camPreset = i;
                    savePrefs();
                    SetTimer(hw, 1, 1000 / camPreset().fps, nullptr);
                    actLog(L"capture format: %ls", camPreset().label);
                    startCameraOpenAsync();
                }
            }
            // Output device changed: drop cached output so the next buffer
            // re-resolves (seamless switch; capture keeps running).
            if (code == LBN_SELCHANGE && g_spkSrc && findCombo(src) && findCombo(src) == findCombo(g_spkSrc)) {
                g_sess.selectSpeaker();
                syncTestBtn(); // leaving the held-off state drops "Resume live feed"
                micOutClose(g_monOut); // monitor device moved; virtual mic stays
            }
            // Mic source changed mid-test/feed: stop rather than silently
            // capturing the wrong device (CABLE feed re-arms on next tick).
            // Any mic change also refreshes the sticky default-device nag:
            // picking a real mic is the documented fix, so the warning
            // clears the moment it no longer applies (and returns if the
            // user goes back to "Default Microphone" on a CABLE default).
            if (code == LBN_SELCHANGE && g_micSrc && findCombo(src) && findCombo(src) == findCombo(g_micSrc)) {
                if (g_sess.captureWanted()) {
                    g_sess.clearCapture();
                    stopMicTest();
                    syncTestBtn();
                }
                warnIfCableDefault();
                // g_hasError may still be latched from the cleared sticky:
                // the recompute above is the authority, not the latch.
                if (g_stickyWarn.empty()) setStatus(true, L"Ready \u2014 no errors");
            }
            return 0;
        }
        if (src == g_navMic) { showPage(0); return 0; }
        if (src == g_gear) {
            // Single destination: the Settings page (specs open on demand
            // from the "Show system specs" button instead of living below).
            showPage(3);
            setStatus(true, L"Ready \u2014 no errors");
            return 0;
        }
        if (src == g_navSpk) { showPage(1); return 0; }
        if (src == g_navCam) { showPage(2); return 0; }
        if (src == g_btnGpuRestart) {
            if (MessageBox(hw, L"Restart the graphics driver now? The screen will flicker for a few seconds.",
                    L"Restart graphics driver", MB_YESNO | MB_ICONWARNING) == IDYES) {
                setStatus(true, L"Restarting graphics driver...");
                restartGpuDriver();
                setStatus(true, L"Ready \u2014 no errors");
            }
            return 0;
        }
        if (src == g_btnFsReset) { resetFrameServer(hw); return 0; }
        if (src == g_btnSpecShow) { openSpecDlg(hw); return 0; }
        if (src == g_btnDiagShow) { openDiagDlg(hw); return 0; }
        if (src == g_btnDrvDlg) { openDrvDlg(hw); return 0; }
        if (src == g_btnCableInstall) {
            if (g_cableBusy) {
                setStatus(true, L"VB-CABLE setup already running \u2014 finish it first");
                return 0;
            }
            int ans = MessageBox(hw,
                L"Download VB-CABLE (~1.3 MB) from vb-audio.com and install it now?\n\n"
                L"The setup needs administrator rights and a reboot afterwards.\n"
                L"(VB-CABLE is free donationware by VB-Audio.)",
                L"Install VB-CABLE", MB_YESNOCANCEL | MB_ICONQUESTION);
            if (ans == IDCANCEL) return 0;
            if (ans == IDNO) {
                // Manual route: official page (always the current build).
                ShellExecute(hw, L"open", L"https://vb-audio.com/Cable/", nullptr, nullptr, SW_SHOWNORMAL);
                setStatus(true, L"Opened VB-CABLE download \u2014 install it, then press Rescan");
                return 0;
            }
            g_cableBusy = true;
            SetWindowText(g_btnCableInstall, L"Working\u2026");
            InvalidateRect(g_btnCableInstall, nullptr, TRUE);
            setStatus(true, L"Downloading VB-CABLE\u2026");
            std::thread(cableInstallThread, hw).detach();
            return 0;
        }
        if (src == g_wmBtn) { pickWatermarkImage(hw); return 0; }
        if (src == g_monChk && code == BN_CLICKED) {
            g_monitorMic = checkOn(g_monChk);
            // Turning it off must silence the room immediately, not just the
            // next Test press: drop the open monitor stream now.
            if (!g_monitorMic) micOutClose(g_monOut);
            savePrefs();
            actLog(L"mic monitor: %ls", g_monitorMic ? L"on" : L"off");
            if (!g_monitorMic) {
                setStatus(true, L"Microphone monitor off \u2014 the meter keeps working, the speakers stay quiet");
            } else if (!g_micOn) {
                setStatus(true, L"Microphone monitor on \u2014 enable the microphone to hear it");
            } else if (g_sess.testing()) {
                setStatus(true, L"Monitoring the microphone through the speaker source \u2014 headphones avoid feedback");
            } else {
                // Scoped to the test, not to the capture session: the speakers
                // stay quiet until Test microphone is pressed.
                setStatus(true, L"Microphone monitor on \u2014 you hear yourself only while Test microphone runs");
            }
            return 0;
        }
        if (src == g_confirmQuitChk && code == BN_CLICKED) {
            g_confirmQuit = checkOn(g_confirmQuitChk) ? 1 : 0;
            savePrefs();
            return 0;
        }
        if (src == g_setMicChk && code == BN_CLICKED) {
            setMicOn(hw, checkOn(g_setMicChk), false);
            actLog(L"settings: mic %ls", g_micOn ? L"on" : L"off");
            return 0;
        }
        if (src == g_setSpkChk && code == BN_CLICKED) {
            setSpkOn(hw, checkOn(g_setSpkChk), false);
            actLog(L"settings: spk %ls", g_spkOn ? L"on" : L"off");
            return 0;
        }
        if (src == g_setCamChk && code == BN_CLICKED) {
            setCamOn(hw, checkOn(g_setCamChk));
            actLog(L"settings: cam %ls", g_camOn ? L"on" : L"off");
            return 0;
        }
        if (src == g_setKeepPowerChk && code == BN_CLICKED) {
            g_keepPowered = checkOn(g_setKeepPowerChk);
            savePrefs();
            actLog(L"settings: keep powered %ls", g_keepPowered ? L"on" : L"off");
            if (g_keepPowered) {
                g_camIdleSince = 0; // the next sharing tick takes the camera back
                setStatus(true, L"Microphone and camera stay powered \u2014 they are not released when idle");
            } else {
                setStatus(true, L"Microphone and camera are released when nothing needs them");
            }
            return 0;
        }
        if (src == g_startTrayChk && code == BN_CLICKED) {
            g_startTray = checkOn(g_startTrayChk) ? 1 : 0;
            savePrefs();
            actLog(L"settings: start in the system tray %ls", g_startTray ? L"on" : L"off");
            setStatus(true, g_startTray
                ? L"Next launch starts in the system tray \u2014 no window and no taskbar button; click the icon to open it"
                : L"Next launch opens normally, with the window on screen");
            return 0;
        }
        if (src == g_startWinChk && code == BN_CLICKED) {
            const bool want = checkOn(g_startWinChk);
            DWORD err = 0;
            if (!setAutostart(want, &err)) {
                // The registry refused (policy, permissions): put the box back
                // where the truth is instead of claiming a startup entry that
                // does not exist.
                setCheck(g_startWinChk, !want);
                actLog(L"settings: start with Windows %ls failed (error %lu)",
                    want ? L"on" : L"off", (unsigned long)err);
                setStatus(false, L"Could not change the Windows startup entry (error " +
                    std::to_wstring(err) + L")");
                return 0;
            }
            actLog(L"settings: start with Windows %ls", want ? L"on" : L"off");
            setCrashRestart(want); // the crash-relaunch half of the same choice
            setStatus(true, want
                ? L"Zanphar's GTX Broadcaster will start with Windows and return after a crash \u2014 reboot, sign-in or fault, it comes back on its own"
                : L"Zanphar's GTX Broadcaster no longer starts with Windows or reopens after a crash");
            return 0;
        }
        if (src == g_btnHotChange || src == g_btnSpkHotChange) {
            if (g_hotCapture) hotkeyEndCapture(hw, L"Hotkey unchanged");
            else hotkeyBeginCapture(hw, (src == g_btnSpkHotChange) ? 1 : 0);
            return 0;
        }
        if (src == g_btnHotReset || src == g_btnSpkHotReset) {
            bool spk = (src == g_btnSpkHotReset);
            if (g_hotCapture) hotkeyEndCapture(hw, nullptr);
            UINT* pMod = spk ? &g_spkHotMod : &g_hotMod;
            UINT* pVk = spk ? &g_spkHotVk : &g_hotVk;
            UINT* pWantMod = spk ? &g_spkHotWantMod : &g_hotWantMod;
            UINT* pWantVk = spk ? &g_spkHotWantVk : &g_hotWantVk;
            UINT om = *pMod, ov = *pVk, owm = *pWantMod, owv = *pWantVk;
            *pMod = MOD_CONTROL | MOD_ALT; *pVk = spk ? VK_F2 : VK_F9;
            wchar_t def[64]; hotkeyNameFor(def, 64, *pMod, *pVk);
            if (!hotkeyApply(hw)) { // default busy: keep the old binding
                *pMod = om; *pVk = ov;
                *pWantMod = owm; *pWantVk = owv;
                hotkeyApply(hw);
                // Name the chord that still works, exactly like the Change
                // path does: "kept previous hotkey" left the user guessing.
                wchar_t kept[64]; hotkeyNameFor(kept, 64, om, ov);
                wchar_t m[192]; swprintf(m, 192,
                    L"%ls is busy (another app) \u2014 kept %ls", def, kept);
                setStatus(false, m);
                actLog(L"hotkey reset failed (busy): %ls", def);
            } else {
                *pWantMod = *pMod; *pWantVk = *pVk;
                savePrefs(); hotkeyShowCur();
                wchar_t m[192]; swprintf(m, 192, L"%ls hotkey reset to %ls",
                    spk ? L"Speaker" : L"Microphone", def);
                hotkeyEndCapture(hw, m);
                actLog(L"hotkey reset: %ls", m);
            }
            return 0;
        }
        if (src == g_wmClearBtn) { clearWatermarkImage(); return 0; }
        if (src == g_wmTextEdit && code == EN_CHANGE) {
            // Live edit: the overlay follows the field. The startup fill is
            // guarded, so restoring the saved string does not look like typing.
            if (!g_wmTextLoading) {
                int n = GetWindowTextLengthW(g_wmTextEdit);
                std::wstring t((size_t)n, L'\0');
                if (n > 0) GetWindowTextW(g_wmTextEdit, &t[0], n + 1);
                applyWatermarkText(t);
            }
            return 0;
        }
        if (src == g_btnCamRetry) { retryCameraOpen(); return 0; }
        if (src == g_btnUnmute) {
            std::wstring dev = !g_auDevName.empty() ? g_auDevName
                : !g_mmeDevName.empty() ? g_mmeDevName
                : (g_micSrc ? goldComboTextW(g_micSrc) : L"");
            // Toggle: mute unless Windows already reports muted. State is read
            // BEFORE the cache is busted, so the flip is based on what the
            // endpoint really said, not on what the button label suggested.
            int state = micMuteState(dev);
            bool muteIt = (state != 1);
            g_micMuteBust = true;
            // Hand focus back to the page: a button that keeps focus after the
            // click keeps its pressed/focus styling until something else takes
            // it.
            if (g_micSrc) SetFocus(g_micSrc);
            if (micSetMuteState(dev, muteIt))
                setStatus(true, (muteIt ? L"Muted " : L"Unmuted ") + dev + L" in Windows");
            else
                setStatus(false, L"Could not " + std::wstring(muteIt ? L"mute " : L"unmute ") +
                    dev + L" \u2014 change it in Windows Sound settings");
            return 0;
        }
        if (src == g_btnRescanSpk || src == g_btnRescanMic) {
            if (!refreshAudioDevs()) { warnIfCableDefault(); setStatus(true, L"Audio devices already up to date"); }
            else setStatus(true, L"Audio devices refreshed");
            return 0;
        }
        // The feed control: stop or resume the virtual mic, nothing else. It
        // used to fall through to "start a test" whenever the feed was stopped,
        // so one button meant stop-feed, resume-feed and start-test in a row,
        // and a test could arrive from a click meant for the feed. A test now
        // needs the control below this one (g_micTestBtn).
        if (src == g_testBtn) {
            if (!g_micOn) {
                setStatus(true, L"Microphone is disabled \u2014 enable it from the tray menu");
                return 0;
            }
            if (g_sess.testing()) {
                setStatus(true, L"A microphone test is running \u2014 press Stop test first");
                return 0;
            }
            if (g_sess.cableLive()) {
                g_sess.stopFeed();
                stopMicTest();
                syncTestBtn();
                actLog(L"vmic: feed stopped from the button (held off until Resume live feed)");
                setStatus(true, L"Live feed stopped \u2014 CABLE Output is quiet; press Resume live feed to bring it back");
                return 0;
            }
            // Held-off feed, whatever paused it: one click brings the virtual
            // mic back. Re-selecting the speaker output (or restarting the app)
            // used to be the only way, which made a deliberate stop look like a
            // broken device.
            if (g_sess.feedPaused()) {
                g_sess.resumeFeed(); // clears the pause; the tick re-arms
                g_cableFailAt = 0;   // retry now, not after the 5 s backoff
                syncTestBtn();
                actLog(L"vmic: feed resumed from the button");
                // The 33 ms tick re-arms the feed and posts its usual line
                // (or micTestFailed names the device that refused).
                return 0;
            }
            // Neither live nor paused: the tick is arming (or retrying) the feed.
            setStatus(true, L"Live feed starting\u2026");
            return 0;
        }
        // The test control, and the only way a test starts: it opens the
        // microphone, can play the processed voice through the speakers and may
        // clear a Windows mute, so none of that may be a side effect of another
        // button's click.
        if (src == g_micTestBtn) {
            if (!g_micOn) {
                setStatus(true, L"Microphone is disabled \u2014 enable it from the tray menu");
                return 0;
            }
            if (!g_sess.testing()) {
                if (g_sess.cableLive()) {
                    setStatus(true, L"Stop the live feed before testing the microphone");
                    return 0;
                }
                // Start: open the selected input for real. On failure the
                // button reverts and the status names the device.
                g_sess.startTest(); // the test owns the capture now
                syncTestBtn();
                startMicTest();
                if (!micCaptureOn()) {
                    g_sess.failCapture();
                    syncTestBtn();
                } else {
                    actLog(L"test started from the test button");
                    setStatus(true, g_monitorMic ? L"Testing mic \u2014 speak now"
                        : L"Testing mic \u2014 metering only (microphone monitor is off)");
                }
            } else {
                // Stop test means stop: end the capture even when the CABLE
                // feed flag is set. Leaving it running kept the microphone
                // open, so a Windows mute the app had cleared was never put
                // back and the muted note never appeared. The feed is held off
                // like an explicit feed stop - otherwise the next tick would
                // reopen the endpoint and clear the mute again immediately.
                g_sess.stopTest(); // ends the capture, offers "Resume live feed"
                stopMicTest();
                syncTestBtn();
                actLog(L"test stopped: session capture released, live feed held off for resume");
                setStatus(true, L"Test stopped \u2014 CABLE Output is quiet; press Resume live feed to restart it");
            }
            return 0;
        }
    }
    // Real mic input: capture buffer done -> through the DSP -> meter level.
    // Runs on the UI thread (CALLBACK_WINDOW), so no locking needed.
    // Fast attack here (jump straight to loud transients); the 33 ms timer
    // handles release smoothing + repaint so the bar moves at 30 fps.
    if (m == MM_WIM_DATA) {
        WAVEHDR* wh = (WAVEHDR*)l;
        if (wh && g_hWaveIn && (wh->dwFlags & WHDR_DONE)) {
            size_t nsamp = wh->dwBytesRecorded / sizeof(short);
            if (nsamp > 0 && nsamp <= kMicSamp && wh->lpData) {
                short* pcm = (short*)wh->lpData;
                std::vector<float> f(nsamp);
                for (size_t i = 0; i < nsamp; ++i) f[i] = pcm[i] / 32768.f;
                g_feedPath = 1;
                micFeedFloat(f.data(), f.size());
            }
            if (g_capOn) waveInAddBuffer(g_hWaveIn, wh, sizeof(WAVEHDR));
        }
        return 0;
    }
    if (m == WM_STATUS) {
        // Status text posted by a worker (camera open): apply it here, on the
        // thread that owns the status control.
        auto* p = (StatusPost*)l;
        if (p) {
            actLog(L"status (worker): %ls", p->msg.c_str());
            setStatusUi(p->ok, p->msg);
            delete p;
        }
        return 0;
    }
    if (m == WM_CAMSYNC) {
        // The worker ended up streaming something other than the picked entry
        // (the VFW fallback opens the same device through VFW): show what is
        // really live, so the
        // dropdown and the actual capture source cannot disagree.
        auto* p = (std::wstring*)l;
        if (p) {
            if (!p->empty() && goldComboTextW(g_camSrc) != *p) {
                actLog(L"camera source re-synced to %ls", p->c_str());
                goldComboSelectText(g_camSrc, *p);
            }
            delete p;
        }
        return 0;
    }
    if (m == WM_SHOWWINDOW) {
        // The window just became visible (first show, tray restore, second
        // instance handoff): release an offer that was held back.
        if (w && g_setupOfferPending) PostMessage(hw, WM_SETUPOFFER, 0, 0);
        return DefWindowProc(hw, m, w, l);
    }
    if (m == WM_SETUPOFFER) {
        // Offer the elevated, machine-wide half of the camera registration in
        // the window instead of leaving it in the log: apps that run as a
        // service (Camera, WhatsApp, Messenger, Teams) look the camera up
        // machine-wide, so without this they never see it.
        //
        // Only over a window the user is actually looking at: a launch that
        // starts hidden or minimized to the tray keeps the offer pending until
        // the window is first shown, or the prompt would sit over nothing (and
        // steal focus from whatever the user is doing).
        if (!IsWindowVisible(hw) || IsIconic(hw)) return 0;
        if (isProcessElevated() || g_setupAskDismissed || !machineSetupMissing()) {
            g_setupOfferPending = false;
            return 0;
        }
        g_setupOfferPending = false;
        int ans = MessageBox(hw,
            L"Zanphar's GTX Broadcaster is not running as administrator, so its camera "
            L"is registered for this user only.\n\n"
            L"Apps that run as a service \u2014 the Windows Camera, WhatsApp, Messenger, "
            L"Teams \u2014 look the camera up machine-wide and cannot see it.\n\n"
            L"Register \u201cZanphar Broadcaster Camera\u201d for all users now?\n"
            L"One administrator prompt; no restart needed.",
            L"Enable camera in all apps", MB_YESNO | MB_ICONINFORMATION);
        if (ans != IDYES) {
            g_setupAskDismissed = 1;
            savePrefs(); // ask once, not on every launch
            actLog(L"machine setup offer: declined (asked once, not again)");
            setStatus(true, L"Camera stays registered for this user only \u2014 run with --admin or reinstall to change that");
            return 0;
        }
        actLog(L"machine setup offer: accepted");
        setStatus(true, L"Registering the camera for all apps\u2026 allow the administrator prompt");
        std::thread(cameraAllAppsThread, hw).detach();
        return 0;
    }
    if (m == WM_OPENCAM) {
        // Open the initial camera on a WORKER thread. A device that is busy
        // blocks for minutes inside mfksproxy/KS activation (observed at
        // launch), and that ran on the UI thread - so the window stayed
        // unpainted, every control a white rectangle, until it returned. The
        // interface now stays live and the status line explains the wait.
        startCameraOpenAsync();
        return 0;
    }
    if (m == WM_TIMER) {
        if (w == 2) { trayFlashTick(hw); return 0; } // tray attention blink
        if (w == 4) { startTrayTick(hw); return 0; } // start-minimized icon retry
        if (w == 3) { // hotkey fallback notice had its time on screen
            KillTimer(hw, 3);
            g_hotLatchOn = false;
            if (!g_hasError) setStatus(true, L"Ready \u2014 no errors");
            g_hotLatch.clear();
            return 0;
        }
        g_tick++;
        // Release a held-back machine-setup offer as soon as the window is
        // really in front of the user. The WM_SHOWWINDOW hook covers tray show
        // and the first show; this also covers restore-from-minimized, which
        // never toggles WS_VISIBLE and so sends no WM_SHOWWINDOW.
        if (g_setupOfferPending && (g_tick % 30) == 0)
            PostMessage(hw, WM_SETUPOFFER, 0, 0);
        {   // Camera watchdog: an open that never returns is otherwise silent -
            // the status line just keeps saying "Opening X" while nothing is
            // streaming. Name the real state once (wedged device, or a dead
            // Windows camera service) instead of implying the camera is fine.
            LONG startMs = InterlockedCompareExchange(&g_camOpenStartMs, 0, 0);
            if (startMs == 0) {
                InterlockedExchange(&g_camOpenWarned, 0);
            } else if ((DWORD)(GetTickCount() - (DWORD)startMs) > 8000 &&
                    InterlockedCompareExchange(&g_camOpenWarned, 1, 0) == 0) {
                // Time first, THEN claim the flag: checking the flag first armed
                // it on the very first 33ms tick, so the 8s branch never ran.
                actLog(L"camera open blocked >8s: device not responding "
                       L"(Frame Server / driver stuck - see Camera_FrameServer log)");
                setStatusUi(false, L"Camera not responding \u2014 the device or the "
                    L"Windows camera service is stuck; press Retry camera (see action.log)");
            }
        }
        if ((g_tick % 300) == 0) { // ~10s heartbeat: bounds any silent exit
            // Talkback buffers the speaker device has released: a stuck 0/4
            // means the monitor is queued but nothing is consuming it.
            int monFree = -1;
            if (g_monOut.h) {
                monFree = 0;
                for (int i = 0; i < 4; ++i)
                    if (!(g_monOut.hdr[i].dwFlags & WHDR_INQUEUE)) ++monFree;
            }
            actLog(L"alive mic=%d spk=%d cam=%d vis=%d vmic=%d cap=%d src=%ls mon=%d/4",
                g_micOn ? 1 : 0, g_spkOn ? 1 : 0, g_camOn ? 1 : 0,
                (IsWindowVisible(hw) && !IsIconic(hw)) ? 1 : 0,
                (g_sess.cableLive() && g_vmicOut.h) ? 1 : 0, micCaptureOn() ? 1 : 0,
                g_auDevName.empty() ? L"-" : g_auDevName.c_str(), monFree);
        }
        syncUiToEngines();
        // Virtual-mic auto-feed: with CABLE Input selected as output, keep
        // the processed mic live (no babysitting) so CABLE Output is your
        // clean mic in OBS / Streamlabs / Messenger. Manual Test mode is
        // untouched; pressing the button during a feed holds it off.
        {
            // The virtual microphone is the product's core promise: feed CABLE
            // Input whenever the mic engine is on, whatever the Speaker box
            // says. No selection, no test mode, no user action required.
            bool wantCable = g_micOn && cableOutId() != kWaveNotFound;
            DWORD now0 = GetTickCount();
            // Disabled mid-test/feed (tray switch stops it instantly, but a
            // stuck session must never survive here either).
            if (!g_micOn && (g_sess.captureWanted() || micCaptureOn())) {
                g_sess.clearCapture();
                stopMicTest();
                syncTestBtn();
            }
            if (wantCable && !g_sess.feedPaused() && !g_sess.testing() &&
                    (g_sess.meterOnly() || !micCaptureOn()) &&
                    (now0 - g_cableFailAt > 5000 || g_cableFailAt == 0)) {
                if (g_sess.meterOnly()) { // the meter's capture cannot double as the feed
                    g_sess.stopMeter();
                    stopMicTest();
                }
                g_sess.feedArmed();
                syncTestBtn();
                startMicTest();
                if (!micCaptureOn()) {
                    g_sess.failCapture(); // refused to open: back off and retry
                    g_cableFailAt = now0;
                    syncTestBtn();
                } else {
                    setStatus(true, L"Virtual microphone live on CABLE Output");
                    actLog(L"vmic: virtual mic live on CABLE Output");
                }
            } else if (!wantCable && g_sess.cableLive()) {
                g_sess.failCapture();
                stopMicTest();
                actLog(L"vmic: feed stopped (mic=%d cable=%d)", g_micOn ? 1 : 0,
                    cableOutId() != kWaveNotFound ? 1 : 0);
                syncTestBtn();
                setStatus(true, L"Ready \u2014 no errors");
            }
            // Device nodes changed (see WM_DEVICECHANGE): re-enumerate at
            // most every 2s so install bursts settle before we rebuild.
            if (g_audioRescanReq && now0 - g_audioRescanAt > 2000) {
                g_audioRescanReq = false; g_audioRescanAt = now0;
                // Announce here: a fresh install (VB-CABLE) should visibly
                // clear the stale "not found" error on its own.
                if (refreshAudioDevs()) setStatus(true, L"Audio devices refreshed");
            }
            // Cameras get the same treatment: a webcam plugged in later, or a
            // driver repair that re-enables the one already attached, has to
            // show up without restarting the app.
            if (g_camRescanReq && now0 - g_camRescanAt > 2000) {
                g_camRescanReq = false; g_camRescanAt = now0;
                DWORD rc0 = GetTickCount();
                actLog(L"camera rescan: start");
                refreshCameraDevs();
                actLog(L"camera rescan: done in %lums", GetTickCount() - rc0);
            }
            pollWasapiCapture();
            // Capture recovery. A capture stream can die while the device is
            // still plugged in: the audio service restarts, the endpoint is
            // swapped, the driver re-initialises. Previously the app just
            // stopped hearing anything and kept warning - now it reopens,
            // bounded, and re-arms as soon as buffers flow again.
            {
                bool wantCap = g_micOn && g_sess.captureWanted();
                bool capOn = micCaptureOn();
                // Fresh clock: now0 was taken before this tick did any work, so
                // subtracting it from a g_lastAudioAt written later in the same
                // tick underflows into a giant "idle" figure.
                DWORD nowR = GetTickCount();
                DWORD idleMs = (capOn && g_lastAudioAt && nowR > g_lastAudioAt)
                    ? (DWORD)(nowR - g_lastAudioAt) : 0;
                if (!wantCap) {
                    g_micRestartTries = 0;
                    g_wasapiRetryAt = 0; g_wasapiRetryGap = 0;
                } else {
                    const wchar_t* why = nullptr;
                    if (g_auInvalid) {
                        g_auInvalid = false;
                        why = L"capture client invalid (endpoint swapped or audio service restarted)";
                    } else if (!capOn) {
                        // Capture died and stayed dead (a failed reopen, a
                        // device that vanished): retry, do not give up.
                        why = L"capture is not running";
                    } else if (idleMs > 3000) {
                        why = L"no buffers";
                    }
                    if (why && g_micRestartTries < 12 &&
                            (!g_micRestartAt || nowR - g_micRestartAt > 8000)) {
                        g_micRestartAt = nowR;
                        ++g_micRestartTries;
                        if (idleMs && why && wcscmp(why, L"no buffers") == 0)
                            actLog(L"mic: %ls for %lums - reopening (attempt %d)",
                                why, idleMs, g_micRestartTries);
                        else
                            actLog(L"mic: %ls - reopening (attempt %d)", why,
                                g_micRestartTries);
                        if (!g_sess.meterOnly()) setStatus(true, L"Reopening the microphone\u2026");
                        // Reopen the endpoint that was working, not whatever
                        // the (possibly reset) picker shows now.
                        g_micRecoverName = !g_auDevName.empty() ? g_auDevName : g_mmeDevName;
                        g_sess.recovering = true;
                        startMicTest();
                        g_sess.recovering = false;
                        if (micCaptureOn()) g_micRestartTries = 0; // reopened
                    } else if (capOn && idleMs < 1000 && g_micRestartTries) {
                        g_micRestartTries = 0; // audio is back: re-arm the budget
                    }
                }
            }
            // Live level meter, no session: the bar follows the selected
            // microphone whenever the Microphone page is on screen. Checking
            // that the input picks up sound is not a test (a test is about
            // hearing yourself and the feed), so the meter must not need one -
            // and it kept reading zero after Stop test, when the capture is
            // released on purpose. This capture feeds no output and leaves the
            // Windows mute alone: CABLE stays quiet and a muted endpoint is
            // never unmuted behind the user's back.
            {
                // Keep mic & camera powered: the capture stays open even when
                // the microphone page is not on screen, so Windows never idles
                // the endpoint down between calls.
                bool wantMeter = g_micOn && !g_sess.testing() && !g_sess.cableLive() &&
                    (g_keepPowered ||
                        (g_page == 0 && IsWindowVisible(hw) && !IsIconic(hw)));
                if (wantMeter && !micCaptureOn() &&
                        (!g_meterFailAt || now0 - g_meterFailAt > 5000)) {
                    g_sess.startMeter();
                    startMicTest();
                    if (!micCaptureOn()) {
                        g_sess.stopMeter();
                        g_meterFailAt = GetTickCount();
                    }
                } else if (g_sess.meterOnly() && !wantMeter) {
                    // Left the microphone page (or a session took over): the
                    // meter is not on screen, so let the device go.
                    g_sess.stopMeter();
                    stopMicTest();
                    syncTestBtn();
                }
            }
            // Come back off the MME fallback once WASAPI answers again. The
            // reopen above may have landed on MME only because the engine was
            // mid-restart at that instant; without this the session stayed on
            // the compatible stack until the app was restarted.
            if (g_wasapiRetryAt && g_hWaveIn && micCaptureOn() && !g_mConfirming &&
                    g_micOn && (g_sess.testing() || g_sess.cableLive())) {
                DWORD nowW = GetTickCount();
                if (nowW >= g_wasapiRetryAt) {
                    g_wasapiRetryAt = 0;
                    std::wstring dev = !g_auDevName.empty() ? g_auDevName : g_mmeDevName;
                    actLog(L"mic: trying WASAPI again - %ls", dev.c_str());
                    g_micRecoverName = dev;
                    g_sess.recovering = true;
                    startMicTest();
                    g_sess.recovering = false;
                    std::wstring key = micEpIdFor(dev);
                    if (key.empty()) key = L"(default)";
                    if (g_auRunning) {
                        actLog(L"mic: back on WASAPI - %ls", dev.c_str());
                        g_wasapiRetryGap = 0;
                        g_micRestartTries = 0;
                    } else if (g_badWasapi.count(key)) {
                        g_wasapiRetryGap = 0; // proven dead: MME is the answer
                    } else {
                        DWORD gap = g_wasapiRetryGap ? g_wasapiRetryGap * 2 : 10000;
                        if (gap > 120000) gap = 120000;
                        g_wasapiRetryGap = gap;
                        g_wasapiRetryAt = GetTickCount() + gap;
                        actLog(L"mic: WASAPI still unavailable - staying on MME, next try in %lus",
                            (unsigned long)(gap / 1000));
                    }
                }
            }
            // WASAPI-health fallback: exact zeros for 4s straight is never
            // a live room — this endpoint's WASAPI mode is dead air. Retry
            // it once over MME; announce only if MME actually hears audio
            // (otherwise it was just a quiet room — unflag silently).
            if (g_auRunning && g_wZeroSince && now0 - g_wZeroSince > 4000 &&
                    now0 - g_stallWarnAt > 4000) {
                // Zeros are only evidence about the STACK when the endpoint is
                // actually unmuted: a mic muted in Windows (or at 0% gain)
                // delivers exact digital silence through WASAPI and MME alike,
                // so falling back there swaps stacks for no reason - and the
                // fallback then sticks, which is exactly how a session ended up
                // on MME until it was restarted.
                float zvol = -1.f;
                int zmute = micMuteState(g_auDevName, &zvol);
                bool zerosExplained = (zmute == 1) || (zvol >= 0.f && zvol < 0.03f);
                if (zerosExplained) {
                    // Nothing to learn from this silence; let the notice lane
                    // cool down and stay on the primary (WASAPI) path.
                    g_stallWarnAt = now0;
                } else {
                    g_stallWarnAt = now0; // share the 10s lane: one notice max
                    actLog(L"mic: WASAPI delivered 4s of exact silence - testing the MME fallback");
                    if (g_badWasapi.insert(g_auEpKey).second) {
                        // stopMicTest (inside startMicTest) clears the confirm
                        // lane, so arm it after: only if MME actually started.
                        stopWasapi();
                        startMicTest();
                        g_mConfirming = micCaptureOn() && g_hWaveIn != nullptr;
                        g_mConfirmed = false; g_mZeroSince = 0;
                    }
                }
            }
            if (g_mConfirming && g_hWaveIn && g_capOn) {
                if (g_mConfirmed) {
                    g_mConfirming = false;
                    setStatus(true, L"This mic is silent in WASAPI mode \u2014 using compatible capture instead");
                } else if (g_mZeroSince && now0 - g_mZeroSince > 5000) {
                    // MME hears nothing either: inconclusive, probably just
                    // quiet. Drop the flag so next time prefers WASAPI again.
                    g_mConfirming = false;
                    g_badWasapi.erase(g_auEpKey);
                    // The reason for the fallback is gone, so go back to the
                    // stack this app is supposed to use.
                    if (!g_wasapiRetryAt) g_wasapiRetryAt = now0 + 3000;
                    g_wasapiRetryGap = 5000;
                }
            }
            // Dead-mic notice: the active path delivers exact digital zeros
            // for 6s straight while the user is testing/feeding. A live
            // room never reads exactly 0.0 (ADC noise), so this is mute or
            // no capsule — say which device, instead of silent confusion.
            {
                bool onMme = g_hWaveIn && g_capOn;
                DWORD zs = onMme ? g_mZeroSince : (g_auRunning ? g_wZeroSince : 0);
                // Only while this app is actually meant to be capturing: a
                // microphone switched off from the tray can never deliver
                // signal, and blaming the device for that is noise.
                // "Wanted", not "working": while a reopen is in flight there
                // are no buffers, and requiring micCaptureOn() here made the
                // app claim "signal no longer expected" / "Ready" during a
                // capture failure. Dead-stream diagnosis uses framesFlowing.
                bool wantsAudio = (g_sess.testing() || g_sess.cableLive()) && g_micOn;
                std::wstring dev = onMme ? g_mmeDevName : g_auDevName;
                if (dev.empty()) dev = L"the microphone";
                // Silence has exactly two causes worth naming, and the
                // endpoint knows which one applies - ask it rather than
                // telling the user to check both.
                float vol = -1.f;
                int mute = wantsAudio
                    ? micMuteState(onMme ? g_mmeDevName : g_auDevName, &vol) : -1;
                bool muted = (mute == 1);
                bool silentVol = vol >= 0.f && vol < 0.03f;
                // Is the device still HANDING US FRAMES? g_lastAudioAt moves
                // on every delivered buffer, silent or not, so this separates
                // "dead stream" from "live stream carrying silence". Mute may
                // only be blamed in the first case: some USB mics (this one
                // included) keep streaming with the endpoint muted, so a mute
                // claim over arriving frames would be a lie.
                bool framesFlowing = (DWORD)(now0 - g_lastAudioAt) < 1000;
                if (wantsAudio && zs && now0 - zs > 6000 && !g_noSigShown) {
                    // One notice per silence episode. Repeating it every 15s
                    // buried every other status line and told the user nothing
                    // new; the notice re-arms the moment a sample is heard.
                    g_noSigShown = true;
                    // Only claim a cause the stream does not contradict.
                    g_noSigMuted = !framesFlowing && muted;
                    if (!framesFlowing) {
                        // Nothing is being delivered at all: device gone, held
                        // by another app, or switched off at the endpoint.
                        actLog(L"mic: no frames (%ls - %ls)", dev.c_str(),
                            muted ? L"muted in Windows" : L"endpoint not muted");
                        setStatus(false, muted
                            ? L"No frames from " + dev + L" \u2014 Windows shows it muted and nothing is arriving; unmute it, or pick another input"
                            : L"No frames from " + dev + L" \u2014 unplugged or held by another app; check the connection, or pick another input");
                    } else {
                        // Frames ARE arriving, every sample is zero. The
                        // stream is alive, so mute/volume are suspects at most
                        // - say what is observed, not what is assumed.
                        actLog(L"mic: silent frames (%ls - %ls)", dev.c_str(),
                            silentVol && !muted ? L"input volume at 0%"
                            : muted ? L"muted in Windows, stream still running"
                            : L"not muted");
                        setStatus(false, silentVol && !muted
                            ? L"Silent input from " + dev + L" \u2014 frames arrive but every sample is zero, and its input volume is at 0%; raise it, or pick another input"
                            : L"Silent input from " + dev + L" \u2014 frames arrive but every sample is zero; check the hardware mute switch or the device's own gain");
                    }
                } else if (g_noSigShown &&
                        (!wantsAudio ||
                         ((!zs || (g_noSigMuted && mute == 0)) && framesFlowing))) {
                    // "Restored" needs frames to actually be arriving: when the
                    // stream dies, zeros stop for the worst reason, and the
                    // old condition announced a successful recovery mid-failure.
                    // Audio is back, the mic was switched off, or the endpoint
                    // was unmuted in Windows: drop the notice instead of
                    // leaving it on screen for the rest of the session. If it
                    // is still silent, the next evaluation names the real
                    // remaining cause.
                    bool unmuted = g_noSigMuted && mute == 0;
                    g_noSigShown = false;
                    g_noSigMuted = false;
                    actLog(L"mic: signal %ls", !wantsAudio ? L"no longer expected"
                        : unmuted ? L"unmuted in Windows" : L"restored");
                    setStatus(true, !wantsAudio ? L"Ready \u2014 no errors"
                        : unmuted ? L"Microphone unmuted"
                                  : L"Microphone signal restored");
                }
            }
            // TEMP-DEBUG per-second chain stats.
            // Stall watchdog: capture thread posted nothing for 2s. Latched
            // like the no-signal notice - one line per stall episode that
            // clears itself the moment buffers flow again, instead of
            // re-firing every 10s for the rest of the session.
            DWORD nowW = GetTickCount();
            bool capturing = micCaptureOn();
            // Only a session can stall: a meter-only capture has no listener to
            // promise audio to, and claiming "no audio" over it would replace
            // the status line for a check the user never asked for.
            bool stalled = capturing && (g_sess.testing() || g_sess.cableLive()) &&
                nowW - g_lastAudioAt > 2000;
            if (stalled && !g_stallShown) {
                g_stallShown = true;
                actLog(L"mic: capture stalled (%lums since the last buffer)",
                    nowW - g_lastAudioAt);
                setStatus(false, L"No audio from the mic input \u2014 check the mic isn't muted and try another input");
            } else if (g_stallShown && !stalled) {
                g_stallShown = false;
                actLog(L"mic: capture %ls", capturing ? L"flowing again" : L"stopped");
                setStatus(true, capturing ? L"Microphone input resumed"
                                          : L"Ready \u2014 no errors");
            }
            if (g_outMic) {
                const wchar_t* t = !g_micOn ? L"Mic out: disabled (tray)"
                    : g_sess.cableLive() ? L"Mic out: CABLE live"
                    : g_sess.testing() ? L"Mic out: testing" : L"Mic out: test mode only";
                wchar_t cur[64] = {};
                GetWindowText(g_outMic, cur, 64);
                if (wcscmp(cur, t)) SetWindowText(g_outMic, t);
            }
            if (g_outSpk) { // speaker master switch, next to the mic state
                const wchar_t* t = !g_spkOn ? L"Spk out: muted (tray)" : L"Spk out: live";
                wchar_t cur[64] = {};
                GetWindowText(g_outSpk, cur, 64);
                if (wcscmp(cur, t)) SetWindowText(g_outSpk, t);
            }
            if (g_outCam) { // persisted camera switch is applied at load;
                const wchar_t* t = g_camOn ? L"Output: Zanphar Camera (live)"
                                           : L"Output: Zanphar Camera (off)";
                wchar_t cur[64] = {};
                GetWindowText(g_outCam, cur, 64);
                if (wcscmp(cur, t)) SetWindowText(g_outCam, t);
            }
        }
        // Selected device's Windows properties, next to the meter
        // (throttled: the query walks the endpoint collection through COM).
        if (g_micProps && g_page == 0) {
            static DWORD s_propsAt = 0;
            static std::wstring s_propsText;
            DWORD nowP = GetTickCount();
            if (!s_propsAt || nowP - s_propsAt > 900) {
                s_propsAt = nowP;
                std::wstring dev = !g_auDevName.empty() ? g_auDevName
                    : !g_mmeDevName.empty() ? g_mmeDevName
                    : (g_micSrc ? goldComboTextW(g_micSrc) : L"");
                float vol = -1.f;
                int mute = micMuteState(dev, &vol);
                wchar_t buf[192];
                if (mute < 0 && vol < 0.f) {
                    swprintf(buf, 192, L"Windows input: state unavailable");
                } else {
                    wchar_t vbuf[32];
                    if (vol >= 0.f)
                        swprintf(vbuf, 32, L"%d%%", (int)(vol * 100.f + 0.5f));
                    else
                        wcscpy(vbuf, L"?");
                    swprintf(buf, 192, L"Windows input: %ls \u00b7 volume %ls",
                        mute == 1 ? L"MUTED"
                            : mute == 0 ? L"not muted" : L"state unknown",
                        vbuf);
                }
                if (s_propsText != buf) {
                    s_propsText = buf;
                    SetWindowText(g_micProps, buf);
                    InvalidateRect(g_micProps, nullptr, TRUE);
                }
                if (g_btnUnmute) {
                    // A toggle, not a one-way repair. It used to appear only
                    // while the device was muted, so the app could unmute but
                    // never mute, and the control vanished the moment it
                    // worked. Shown whenever the state is known, labelled with
                    // the action a click will take.
                    const wchar_t* want = (mute == 1) ? L"Unmute in Windows" : L"Mute in Windows";
                    wchar_t cur[64] = {};
                    GetWindowText(g_btnUnmute, cur, 64);
                    if (wcscmp(cur, want) != 0) {
                        SetWindowText(g_btnUnmute, want);
                        InvalidateRect(g_btnUnmute, nullptr, TRUE);
                    }
                    bool show = (mute >= 0); // unknown endpoint: no action to offer
                    bool shown =
                        (GetWindowLong(g_btnUnmute, GWL_STYLE) & WS_VISIBLE) != 0;
                    if (show != shown)
                        ShowWindow(g_btnUnmute, show ? SW_SHOW : SW_HIDE);
                }
            }
        }
        // Live capture: 30 fps release smoothing + repaint so the bar feels
        // instant. Attack already happened in MM_WIM_DATA; here we release
        // toward the latest reading and fade to zero when input stalls.
        if (micCaptureOn()) {
            DWORD now = GetTickCount();
            if (now - g_lastAudioAt > 120) {
                g_level *= 0.78f; // input stalled: fast fade to zero
                if (g_level < 0.004f) g_level = 0.f;
            } else {
                g_level += (g_instPeak - g_level) * 0.45f;
                if (g_level < 0) g_level = 0; if (g_level > 1) g_level = 1;
            }
            if (now - g_peakHoldAt > 700) {
                g_peakHold *= 0.92f;
                if (g_peakHold < 0.01f) { g_peakHold = 0.f; g_peakHoldAt = now; }
            }
            InvalidateRect(g_meter, nullptr, FALSE);
        }
        if (!micCaptureOn()) {
        // Idle: no mic open, so there is no signal — decay to true zero.
        // (This used to animate a fake sine here, which parked the meter
        // around 20% and read as phantom noise in a silent room.)
        g_instPeak = 0.f;
        g_level *= 0.7f;
        if (g_level < 0.004f) g_level = 0.f;
        g_peakHold *= 0.9f;
        if (g_peakHold < 0.01f) { g_peakHold = 0.f; g_peakHoldAt = GetTickCount(); }
        if (g_level != 0.f || g_peakHold != 0.f) InvalidateRect(g_meter, nullptr, FALSE);
        }
        // DirectShow frames first, then VFW. A single empty tick must
        // re-show the last live frame (never flash the animated pattern:
        // the pattern advances every tick, so alternating = flicker).
        // The engine runs on EVERY page and while minimized/hidden/trayed:
        // OBS / Streamlabs / Messenger consume the virtual camera even when
        // our preview is not on screen, so capture + publish must never
        // stop. Only the on-screen repaint is gated on visibility below.
        {
        bool canPaint = (g_preview && IsWindowVisible(g_preview) && !IsIconic(hw));
        cameraSharingTick(canPaint); // release/reacquire before the capture step
        // The test pattern shows only when explicitly selected. A chosen
        // camera that yields nothing publishes black + a throttled "No
        // signal" status (never the pattern: it must not leak to
        // Messenger/OBS as if it were the feed).
        static gtx::Image s_lastLive;   // whatever we last showed
        static gtx::Image s_lastGood;   // last NON-black frame (the hold basis)
        static LONG s_procDs = -1, s_procCam = -1;
        static std::string s_procKey;
        static int s_blackHold = 0; // consecutive blackout ticks this episode
        static int s_greenKind = 0;    // last LOGGED state (1 held, 2 black)
        static int s_greenState = 0;   // current state this tick (1 held, 2 black)
        static int s_greenTicks = 0;   // ticks in the current flat-green episode
        static DWORD s_greenSince = 0; // when the episode started
        static DWORD s_greenLogAt = 0; // last green notice (throttle)
        static DWORD s_camEmptySince = 0; // first tick with zero frames (open grace)
        static bool s_wasCamOff = false; // latched black already served once
        static DWORD s_lastCamReopenAt = 0; // stall-watchdog cooldown
        static int s_camReopenTries = 0;    // give up after 3 in one stall run
        static LONG s_seqSeen = -1;         // producer sequence last observed
        static DWORD s_seqSameSince = 0;    // when it last changed
        // Close a flat-green episode exactly once, from whichever tick first
        // stops seeing green: one action.log line with the duration and the
        // state it ended in, and the status line released back to normal news
        // (the holding note used to stay up for the rest of the session).
        auto endGreenEpisode = [&](const wchar_t* why, bool restoreStatus) {
            if (!s_greenTicks) return;
            g_greenNoteOn = false; // the line is free again
            g_greenNote.clear();
            DWORD dur = GetTickCount() - s_greenSince;
            const wchar_t* state = s_greenState == 2 ? L"black" : L"held";
            actLog(L"camera: flat green episode ended after %lu ms (%d ticks, last state %ls)%ls",
                   (unsigned long)dur, s_greenTicks, state, why ? why : L"");
            s_greenTicks = 0; s_greenState = 0; s_greenKind = 0;
            if (!restoreStatus) return;
            // Another message may have taken the line while we held - only
            // release a status that still shows OUR note.
            wchar_t cur[512] = {};
            if (g_status) GetWindowText(g_status, cur, 512);
            if (std::wstring(cur).find(L"flat green frame") != std::wstring::npos)
                setStatus(true, L"Camera picture restored");
        };
        if (!g_camOn) {
            // Tray master switch: serve solid black to the preview AND the
            // virtual camera (consumers must see the camera go off, never a
            // frozen last frame). Drivers keep buffering underneath, so
            // re-enabling resumes on fresh frames with a cleared config key.
            s_lastLive = gtx::Image{}; s_lastGood = gtx::Image{};
            endGreenEpisode(L" - camera switched off", false);
            s_blackHold = 0; s_camEmptySince = 0; s_procKey.clear();
            if (!s_wasCamOff) {
                s_wasCamOff = true;
                gtx::Image black; black.w = 640; black.h = 360;
                black.px.assign((size_t)640 * 360 * 3, 0);
                g_frame = black;
                g_lastWm = gtx::RectI{};
                g_lastWmText = gtx::RectI{};
                if (canPaint) InvalidateRect(g_preview, nullptr, FALSE);
                publishVcamFrame();
            }
        } else if (g_camReleased) {
            // Sharing: the device belongs to another app right now. Keep the
            // bus alive on the black frame published at release; the "no
            // signal" verdict and the stall watchdog stay quiet because
            // nothing is open (g_camLive == 0).
            s_wasCamOff = false;
            publishVcamTick();
        } else {
        s_wasCamOff = false;
        // Test pattern replaces live video: drop the stale frame so the
        // pattern actually appears (otherwise the last live frame sticks).
        if (wantTestPattern()) { s_lastLive = gtx::Image{}; s_lastGood = gtx::Image{}; }
        gtx::Image raw = grabDsFrame();
        bool fromVfw = false;
        if (raw.empty()) { raw = grabVfwFrame(); fromVfw = !raw.empty(); }
        // Producers bump g_dsSeq / g_camSeq whenever they store a frame, so a
        // sequence that stops moving means the source stopped DELIVERING -
        // even if the driver keeps handing back the same buffered image. That
        // last case is the frozen preview a pixel check cannot see.
        {
            DWORD nowSeq = GetTickCount();
            LONG seqNow = InterlockedCompareExchange(&g_dsSeq, 0, 0) +
                          InterlockedCompareExchange(&g_camSeq, 0, 0);
            if (seqNow != s_seqSeen) {
                s_seqSeen = seqNow; s_seqSameSince = nowSeq; s_camReopenTries = 0;
            }
        }
        // Stall state, decided BEFORE the hold below substitutes pixels:
        // stalledBlack = the driver handed us blackout this tick.
        // heldStall = we are re-showing the frozen good frame instead.
        // acceptedBlack = blackout sustained past the cap: black is real
        // (privacy shield closed). Both must skip the 30fps reprocess +
        // repaint churn that made the preview tear mid-paint (flicker).
        bool stalledBlack = !raw.empty() && isBlackFrame(raw);
        // Flat green is the same class of glitch as blackout, but it is never
        // legitimate picture, so it is never accepted as-is: hold the last
        // good frame for the usual ~4s and then serve black (an obvious "no
        // video") instead of leaving a green screen or a permanent freeze.
        bool stalledGreen = !raw.empty() && !stalledBlack && isGlitchGreenFrame(raw);
        bool heldStall = false;
        bool acceptedBlack = false;
        if (!raw.empty()) {
            // Dropout guard: UVC/virtual drivers hand us fully black frames
            // during re-init/exposure swings, and those stalls can last
            // SECONDS (measured >=3s live here) - the old 10-tick (~0.3s)
            // cap accepted blackness mid-stall and the preview blinked for
            // the rest of it. Hold the LAST GOOD frame for the whole episode
            // (separate s_lastGood: the old code overwrote its own hold basis
            // with the accepted black frame, permanently disarming itself).
            // Cap ~4s so a truly dead camera shows black instead of a freeze;
            // a genuinely dark room is unaffected (isBlackFrame only trips on
            // ~all-zero frames - sensor noise never qualifies). The counter
            // resets on the first good frame, so every episode re-arms and
            // alternating good/black traffic can never oscillate visibly.
            if (stalledGreen) {
                if (!s_greenTicks) {
                    s_greenSince = GetTickCount();
                    s_greenKind = 0; // this episode reports its first line at once
                }
                ++s_greenTicks;
                ++s_blackHold;
                bool held = !s_lastGood.empty() && s_blackHold < 120;
                if (held) {
                    raw = s_lastGood;
                    heldStall = true;
                } else {
                    raw.w = 640; raw.h = 360;
                    raw.px.assign((size_t)640 * 360 * 3, 0);
                    acceptedBlack = true;
                }
                // Leave a trail: the guard used to act silently, so there was
                // no way to tell whether it ever fired. One line per state
                // change (held vs black), at most every 10s while it persists,
                // and never more than once per 2s so a flapping glitch cannot
                // flood action.log. The status line carries the same news.
                int kind = held ? 1 : 2;
                bool noteChanged = (kind != s_greenState);
                s_greenState = kind;
                g_greenNote = held
                    ? L"Camera glitch: flat green frame \u2014 holding last good picture"
                    : L"Camera glitch: flat green frame \u2014 holding black until video returns";
                g_greenNoteOn = true;
                if (noteChanged) setStatus(true, g_greenNote);
                DWORD nowG = GetTickCount();
                if ((kind != s_greenKind && nowG - s_greenLogAt >= 2000) ||
                    nowG - s_greenLogAt >= 10000) {
                    s_greenKind = kind; s_greenLogAt = nowG;
                    if (held) {
                        actLog(L"camera: flat green frame held (%d ticks, showing last good frame)",
                               s_blackHold);
                        setStatus(true, L"Camera glitch: flat green frame \u2014 holding last good picture");
                    } else {
                        actLog(L"camera: flat green frames not clearing - serving black (%d ticks)",
                               s_blackHold);
                        setStatus(true, L"Camera glitch: flat green frame \u2014 holding black until video returns");
                    }
                }
            } else if (stalledBlack) {
                ++s_blackHold;
                if (!s_lastGood.empty() && s_blackHold < 120) {
                    raw = s_lastGood;
                    heldStall = true;
                } else {
                    s_lastLive = raw; // sustained blackout: accept as real
                    acceptedBlack = true;
                }
            } else {
                endGreenEpisode(L"", true); // first clean frame: close the book
                s_blackHold = 0;
                s_greenKind = 0; // next episode reports its first line at once
                s_lastGood = raw;
                s_lastLive = raw;
            }
        }
        else if (!s_lastLive.empty()) raw = s_lastLive;
        bool isPattern = false;
        if (raw.empty()) {
            if (wantTestPattern()) {
                raw = testPattern(640, 360, g_tick / 4); isPattern = true;
                s_camEmptySince = 0; s_camReopenTries = 0;
            } else {
                // Selected camera, zero frames: publish black (engine-off
                // behavior) and, after a 3s open grace, name the silent
                // device in the status (throttled like the mic notice).
                // This used to fall through to the test pattern, so a dead
                // camera showed "test" pixels in Messenger/OBS/Streamlabs.
                if (!s_camEmptySince) s_camEmptySince = GetTickCount();
                raw.w = 640; raw.h = 360;
                raw.px.assign((size_t)640 * 360 * 3, 0);
                DWORD nowNs = GetTickCount();
                // An open still in flight has not failed yet: the 8s watchdog
                // below owns that verdict ("Camera not responding..."). This
                // branch used to fire regardless, so a blocked open was
                // reported as a dead device at 3s with advice that could not
                // be acted on - the list offered nothing else to pick.
                bool openPending =
                    InterlockedCompareExchange(&g_camOpenStartMs, 0, 0) != 0;
                // Nothing open at all: the worker's own line is the truth
                // ("Opening X...", the preflight refusal, or a failed open).
                // Without this the 3s timer overwrote a precise failure with a
                // generic "no signal" verdict while the app already knew the
                // camera was never opened - e.g. it reported "No signal from
                // USB Webcam - check it isn't in use elsewhere" three seconds
                // after logging that Frame Server could not start.
                bool sourceOpen =
                    InterlockedCompareExchange(&g_camLive, 0, 0) != 0;
                if (!openPending && sourceOpen && nowNs - s_camEmptySince > 3000 &&
                        nowNs - g_camNoSigWarnAt > 15000) {
                    g_camNoSigWarnAt = nowNs;
                    std::wstring dev = goldComboTextW(g_camSrc);
                    if (dev.empty()) dev = L"the camera";
                    // VfW publishes ONE generic wrapper for every camera, so
                    // its name identifies no device: VfW picks whichever KS
                    // video device answers first. Blaming "that camera" and
                    // suggesting the user swap it in the list was wrong twice
                    // over - the wrapper is not a camera, and on a machine
                    // whose DirectShow/MF enumeration failed it is the only
                    // entry there is.
                    bool genericVfw = isVfwEntry(dev);
                    setStatus(false, genericVfw
                        ? L"VfW sent no frames through its driver entry \u2014 "
                          L"that entry names no camera, so there is nothing to "
                          L"swap in the list; Windows' capture stack is failing "
                          L"(see action.log)"
                        : L"No signal from " + dev +
                          L" \u2014 check it isn't in use elsewhere or unplugged, "
                          L"or pick another source");
                }
            }
        } else s_camEmptySince = 0;
        // Stall watchdog: a camera that is STILL LISTED and was open, but has
        // delivered no new frame for 6 s, is reopened instead of leaving a
        // frozen preview. Device Manager disable/enable keeps the instance
        // path, so the identity check cannot see it. Bounded: 3 attempts per
        // stall run, 15 s apart, never while an open is queued, and the count
        // resets the moment a frame arrives.
        if (s_camReopenTries < 3 && !wantTestPattern() && s_seqSameSince &&
                InterlockedCompareExchange(&g_camLive, 0, 0) &&
                !InterlockedCompareExchange(&g_camOpenStartMs, 0, 0)) {
            DWORD stalled = GetTickCount() - s_seqSameSince;
            if (stalled > 6000 && GetTickCount() - s_lastCamReopenAt > 15000) {
                s_lastCamReopenAt = GetTickCount();
                ++s_camReopenTries;
                std::wstring dev = goldComboTextW(g_camSrc);
                actLog(L"camera \"%ls\" stopped delivering frames for %lus - reopening (attempt %d)",
                    dev.c_str(), stalled / 1000, s_camReopenTries);
                setStatus(true, L"Camera stopped sending frames - reopening");
                requestCameraOpen(dev, false);
            }
        }
        // Process at the size the camera delivered, capped at the chosen
        // preset. The old fixed 720p cap made a 1080p pick meaningless; the
        // cost of the bigger chain is now the user's call in the Resolution
        // combo (1080p is ~2.25x the pixels of 720p). Aspect is preserved and
        // the letterboxed paint handles display fitting.
        const CamPreset& cp = camPreset();
        int pw = raw.w, ph = raw.h;
        if (pw > cp.w || ph > cp.h) {
            double k = std::min((double)cp.w / pw, (double)cp.h / ph);
            pw = std::max(1, (int)(pw * k)); ph = std::max(1, (int)(ph * k));
        }
        gtx::VideoConfig vc;
        vc.width = pw; vc.height = ph;
        vc.backgroundMode = comboText(g_bgMode);
        if (vc.backgroundMode.empty()) vc.backgroundMode = "off";
        // 6..40: the old 3..23 range made a low slider position look like the
        // effect was off entirely (radius 3 is ~1 px at the quarter-res blur).
        vc.blurRadius = 6 + (int)(slider01(g_blurStr) * 34);
        vc.autoFrame = checkOn(g_af);
        vc.denoise = checkOn(g_dn);
        vc.eyeContactLite = checkOn(g_ec);
        vc.vignette = checkOn(g_vg);
        vc.keyLight = checkOn(g_kl);
        vc.keyLightStrength = slider01(g_klStr);
        vc.colorFilter = comboText(g_filterMode);
        if (vc.colorFilter.empty()) vc.colorFilter = "none";
        vc.filterStrength = slider01(g_filterStr);
        vc.lens = comboText(g_lensMode);
        if (vc.lens.empty()) vc.lens = "none";
        vc.lensStrength = slider01(g_lensStr);
        vc.background = g_bgImage;
        vc.watermark = g_wmImage;
        vc.wmOpacity = g_wmOp ? slider01(g_wmOp) : 0.85f;
        vc.wmScale = 0.05f + (g_wmSz ? slider01(g_wmSz) : 0.52f) * 0.25f;
        vc.wmX = g_wmX; vc.wmY = g_wmY;
        vc.wmText = g_wmTextImage;
        vc.wmTextX = g_wmTextX; vc.wmTextY = g_wmTextY;
        std::string key = std::to_string(pw) + "x" + std::to_string(ph) + "|" +
            vc.backgroundMode + "|" + std::to_string(vc.blurRadius) +
            (vc.autoFrame ? "A" : "") + (vc.denoise ? "D" : "") +
            (vc.eyeContactLite ? "E" : "") + (vc.vignette ? "V" : "") +
            (vc.keyLight ? "K" : "") + "|" + std::to_string((int)(vc.keyLightStrength * 100)) +
            "|fx" + vc.colorFilter + std::to_string((int)(vc.filterStrength * 100)) +
            "|lens" + vc.lens + std::to_string((int)(vc.lensStrength * 100)) +
            "|bg" + std::to_string(vc.background.w) + "x" + std::to_string(vc.background.h) +
            "|wm" + std::to_string(vc.watermark.w) + "x" + std::to_string(vc.watermark.h) +
            "|" + std::to_string((int)(vc.wmOpacity * 100)) +
            "|" + std::to_string((int)(vc.wmScale * 1000)) +
            "|" + std::to_string((int)(vc.wmX * 1000)) +
            "|" + std::to_string((int)(vc.wmY * 1000)) +
            "|wt" + std::to_string(vc.wmText.w) + "x" + std::to_string(vc.wmText.h) +
            "|" + std::to_string((int)(vc.wmTextX * 1000)) +
            "|" + std::to_string((int)(vc.wmTextY * 1000));
        // New frame, new settings, or first paint: process. Otherwise skip:
        // re-running the chain on identical pixels only burns CPU (heat +
        // dropped frames) and can never change what is on screen.
        LONG needDs = fromVfw ? s_procDs : g_dsGrabSeq;
        LONG needCam = fromVfw ? g_camGrabSeq : s_procCam;
        if (heldStall) {
            // Frozen good frame: the grab seq still advances (the driver
            // keeps stamping black frames we refuse to show), so pin the
            // seq to what we processed - the pixels are identical anyway.
            needDs = s_procDs; needCam = s_procCam;
        }
        if (acceptedBlack && !g_frame.empty() && isBlackFrame(g_frame) &&
                key == s_procKey) {
            // Privacy shield closed (or dead camera): keep showing the black
            // we already painted. Re-running the DSP + repaint at 30fps on
            // identical black pixels is what tore mid-paint (flicker).
            // Still absorb the seq so the guard below stays quiet.
            s_procDs = needDs; s_procCam = needCam;
        } else if (acceptedBlack && (g_frame.empty() || !isBlackFrame(g_frame) ||
                key != s_procKey)) {
            // First black frame of a real blackout: no DSP needed, black
            // in gives black out. Paint once, then the branch above holds.
            g_frame = raw;
            g_lastWm = gtx::RectI{}; // raw bypasses the DSP: no mark painted
            g_lastWmText = gtx::RectI{};
            s_procDs = needDs; s_procCam = needCam; s_procKey = key;
            if (canPaint) InvalidateRect(g_preview, nullptr, FALSE);
            publishVcamFrame(); // changed pixels -> virtual camera output
        } else if (isPattern || g_frame.empty() ||
                needDs != s_procDs || needCam != s_procCam || key != s_procKey) {
            // Real person segmentation + face-follow framing. Both are optional:
            // without the runtime or the models the chain keeps its ellipse and
            // centred zoom, so the app behaves exactly as before on a machine
            // where only the exe was copied.
            static bool s_visTried = false;
            bool wantMask = vc.backgroundMode != "off";
            bool wantTrack = vc.autoFrame;
            if ((wantMask || wantTrack) && !s_visTried) {
                s_visTried = true;
                g_vision.load(exeFolder());
                actLog(L"%ls", g_vision.note().c_str());
            }
            if (wantMask) {
                if (!raw.empty() && g_vision.segment(raw.px.data(), raw.w, raw.h))
                    g_video->setMask(g_vision.mask(), gtx::AiVision::kMaskW, gtx::AiVision::kMaskH);
                else g_video->clearMask();
            } else g_video->clearMask();
            if (wantTrack) {
                float fx = 0.f, fy = 0.f, fs = 0.f;
                // Crop about three face-widths across: head and shoulders with
                // a little air above the head (the box includes the hair).
                if (!raw.empty() && g_vision.face(raw.px.data(), raw.w, raw.h, fx, fy, fs))
                    g_video->setAutoFrameTarget(fx, fy - 0.03f, std::clamp(fs * 3.0f, 0.5f, 0.95f));
                else g_video->clearAutoFrameTarget();
            } else g_video->clearAutoFrameTarget();
            g_video->configure(vc);
            g_frame = g_video->process(raw);
            g_lastWm = gtx::wmRectFor(g_frame.w, g_frame.h, vc);
            g_lastWmText = gtx::wmTextRectFor(g_frame.w, g_frame.h, vc);
            s_procDs = needDs; s_procCam = needCam; s_procKey = key;
            if (canPaint) InvalidateRect(g_preview, nullptr, FALSE);
            publishVcamFrame(); // changed pixels -> virtual camera output
        }
        } // else (camera enabled): normal capture -> process -> publish
        }
        // Keep the camera bus fresh even when the picture is static (or the app
        // is minimized): the camera DLLs treat a stale frame as a dead source
        // and would serve black.
        publishVcamTick();
        // fake GPU meter: base load + per-effect cost (like Broadcast's meter)
        int gpu = 8 + (checkOn(g_nr) ? 6 : 0) + (checkOn(g_dn) ? 9 : 0)
            + (comboText(g_bgMode) != "off" ? 12 : 0) + (checkOn(g_kl) ? 7 : 0)
            + (comboText(g_filterMode) != "none" ? 4 : 0)
            + (comboText(g_lensMode) != "none" ? 8 : 0);
        wchar_t gb[64]; swprintf(gb, 64, L"GPU: %d%% | GTX-safe", gpu);
        SetWindowText(g_gpu, gb);
        return 0;
    }
    if (m == WM_PAINT) {
        PAINTSTRUCT ps; HDC hdc = BeginPaint(hw, &ps);
        HPEN pen = CreatePen(PS_SOLID, 1, COL_YELLOW);
        HPEN old = (HPEN)SelectObject(hdc, pen);
        MoveToEx(hdc, 0, S(56), nullptr); LineTo(hdc, 3000, S(56));
        SelectObject(hdc, old); DeleteObject(pen);
        EndPaint(hw, &ps);
        return 0;
    }
    if (s_taskbarMsg && m == s_taskbarMsg) {
        // Explorer restarted: every tray icon died with it. Ours is permanent
        // for the app's lifetime, so re-register (the menu + toggles live on).
        g_inTray = false;
        if (g_mainWnd) trayEnsure(g_mainWnd);
        actLog(L"explorer restarted: tray icon re-registered");
        return 0;
    }
    if (m == WM_TRAY) {
        // Explorer packs the tray event in LOWORD(lParam) with a nonzero
        // HIWORD (observed 0x1: NIN_SELECT arrives as 0x10400, WM_CONTEXTMENU
        // as 0x1007b), and every v4 click is ALSO followed by its legacy
        // button pair (WM_LBUTTONDOWN/UP, ...). Comparing the full lParam
        // missed every real click (synthetic PostMessage with HIWORD=0 is
        // why the tray "worked" in tests but was dead under a real mouse),
        // and once masked, the legacy UP tail of the same physical click
        // must not count as a "second click" or single clicks can never
        // show the window. Mask once, use ev below.
        UINT ev = (UINT)(LOWORD(l));
        static DWORD s_lastSelAt = 0, s_shownAt = 0, s_selectAt = 0;
        if (ev == NIN_SELECT || ev == NIN_KEYSELECT || ev == WM_LBUTTONDBLCLK) {
            // The icon is always present (toggles live here), so restoring
            // must NOT delete it — just bring the window back when it is
            // hidden in the tray or sitting minimized.
            DWORD now = GetTickCount();
            bool vis = IsWindowVisible(hw) != FALSE && !IsIconic(hw);
            if (ev == WM_LBUTTONDBLCLK) {
                // Pre-v4 double-click tail: ignore it when it merely follows
                // a show the click above just performed (same gesture).
                if (now - s_shownAt < GetDoubleClickTime()) return 0;
                if (vis) {
                    if (trayEnsure(hw)) { ShowWindow(hw, SW_HIDE); trayHiddenNote(hw, L"double-click"); }
                } else {
                    if (IsIconic(hw)) ShowWindow(hw, SW_RESTORE);
                    else ShowWindow(hw, SW_SHOW);
                    SetForegroundWindow(hw);
                }
                return 0;
            }
            if (!vis) {
                if (IsIconic(hw)) ShowWindow(hw, SW_RESTORE);
                else ShowWindow(hw, SW_SHOW);
                SetForegroundWindow(hw);
                s_shownAt = now;                s_selectAt = now; // arm: the legacy UP tail must not re-hide
                s_lastSelAt = 0;  //...nor count as a first click
                actLog(L"tray show (click)");
            } else if (ev != NIN_KEYSELECT && now - s_lastSelAt < GetDoubleClickTime()) {
                // Fast second click on a visible window = double-click:
                // back to the tray (single clicks never hide).
                s_lastSelAt = 0;
                if (trayEnsure(hw)) { ShowWindow(hw, SW_HIDE); trayHiddenNote(hw, L"double-click"); }
                return 0;
            } else {
                SetForegroundWindow(hw); // already up: bring to front
                s_lastSelAt = now; // first click of a possible double-click
            }
            return 0;
        }
        if (ev == WM_LBUTTONUP) {
            // Legacy tail of a v4 click (or the whole click on pre-v4
            // systems): never toggles. Shows only when no v4 SELECT just
            // handled this gesture, otherwise this same click would undo
            // the show above (or undo a double-click hide).
            DWORD now = GetTickCount();
            bool vis = IsWindowVisible(hw) != FALSE && !IsIconic(hw);
            if (!vis && now - s_selectAt > (DWORD)GetDoubleClickTime()) {
                if (IsIconic(hw)) ShowWindow(hw, SW_RESTORE);
                else ShowWindow(hw, SW_SHOW);
                SetForegroundWindow(hw);
                s_shownAt = now;
                actLog(L"tray show (click tail)");
            } else if (vis) {
                SetForegroundWindow(hw);
            }
            return 0;
        }
        if (ev == WM_CONTEXTMENU || ev == WM_RBUTTONUP) {
            HMENU menu = CreatePopupMenu();
            wchar_t hk[64]; hotkeyShort(hk, 64);
            wchar_t mi[128]; swprintf(mi, 128, L"Microphone enabled\t%ls", hk);
            AppendMenu(menu, MF_STRING | (g_micOn ? MF_CHECKED : MF_UNCHECKED),
                ID_TRAY_MIC, mi);
            wchar_t shk[64]; spkHotkeyShort(shk, 64);
            wchar_t si[128]; swprintf(si, 128, L"Speakers enabled\t%ls", shk);
            AppendMenu(menu, MF_STRING | (g_spkOn ? MF_CHECKED : MF_UNCHECKED),
                ID_TRAY_SPK, si);
            AppendMenu(menu, MF_STRING | (g_camOn ? MF_CHECKED : MF_UNCHECKED),
                ID_TRAY_CAM, L"Camera enabled");
            AppendMenu(menu, MF_STRING | (g_camShareIdle ? MF_CHECKED : MF_UNCHECKED),
                ID_TRAY_SHARE, L"Free the camera when it isn't in use");
            AppendMenu(menu, MF_SEPARATOR, 0, nullptr);
            AppendMenu(menu, MF_STRING, ID_TRAY_OPEN, L"Show Zanphar's Broadcaster");
            AppendMenu(menu, MF_STRING, ID_TRAY_QUIT, L"Quit");
            POINT pt{}; GetCursorPos(&pt);
            SetForegroundWindow(hw);
            // RETURNCMD reads the pick synchronously: async WM_COMMAND
            // delivery from tray menus is unreliable (menu can lose the
            // foreground while hidden in the tray), which left item clicks
            // dead. NONOTIFY suppresses the async post; the PostMessage
            // flush afterwards is the documented menu-teardown pairing.
            UINT cmd = TrackPopupMenu(menu, TPM_LEFTALIGN | TPM_BOTTOMALIGN |
                TPM_RETURNCMD | TPM_NONOTIFY, pt.x, pt.y, 0, hw, nullptr);
            PostMessage(hw, WM_NULL, 0, 0);
            DestroyMenu(menu);
            if (cmd) trayCommand(hw, cmd);
            return 0;
        }
    }
    if (m == WM_HOTKEY && (w == HOT_MIC_ID || w == HOT_SPK_ID)) {
        if (w == HOT_MIC_ID) { // global push-to-mute, tray or not
            setMicOn(hw, !g_micOn, true);
            actLog(L"hotkey: mic %ls", g_micOn ? L"on" : L"off");
        } else {
            setSpkOn(hw, !g_spkOn, true);
            actLog(L"hotkey: spk %ls", g_spkOn ? L"on" : L"off");
        }
        return 0;
    }
    if (m == WM_COMMAND && (HWND)l == nullptr) {
        // Tray menu commands carry IDs in wParam (same dispatch as the
        // synchronous TPM_RETURNCMD popup path).
        if (LOWORD(w) == ID_TRAY_OPEN || LOWORD(w) == ID_TRAY_QUIT ||
            LOWORD(w) == ID_TRAY_MIC || LOWORD(w) == ID_TRAY_SPK ||
            LOWORD(w) == ID_TRAY_CAM || LOWORD(w) == ID_TRAY_SHARE) {
            trayCommand(hw, LOWORD(w));
            return 0;
        }
        if (LOWORD(w) == ID_GEAR_SETTINGS || LOWORD(w) == ID_GEAR_SPECS) {
            if (LOWORD(w) == ID_GEAR_SPECS) openSpecDlg(hw);
            else showPage(3);
            return 0;
        }
    }
    if (m == WM_RESTOREAPP) {
        // Second launch while we were in the tray (or minimized): come back.
        // The icon stays: it is permanent for the app's lifetime now.
        if (IsIconic(hw)) ShowWindow(hw, SW_RESTORE);
        else ShowWindow(hw, SW_SHOW);
        SetForegroundWindow(hw);
        actLog(L"tray show (second-launch handoff)");
        return 0;
    }
    if (m == WM_DEVICECHANGE && w == DBT_DEVNODES_CHANGED) {
        // Audio/USB device arrived or left (VB-CABLE just installed, headset
        // plugged in, webcam unplugged or repaired...). Don't rescan
        // synchronously — these arrive in bursts mid-install. The timer picks
        // it up, debounced.
        // Log the first message of a burst only: Windows sends these in
        // groups and the debounce turns each group into one rescan.
        if (!g_camRescanReq) actLog(L"device change: DBT_DEVNODES_CHANGED - rescan queued");
        g_audioRescanReq = true;
        g_camRescanReq = true;
        return 0;
    }
    if (m == WM_HOTNOTE) {
        std::wstring* p = (std::wstring*)l;
        if (p) {
            g_hotLatch = *p; // held until timer 3 so launch chatter cannot bury it
            g_hotLatchOn = true;
            setStatus(true, *p);
            SetTimer(hw, 3, 9000, nullptr);
            delete p;
        }
        return 0;
    }
    if (m == WM_FSRESET) {
        // Elevated Frame Server restart finished (see resetFrameServer).
        g_fsResetBusy = false;
        if (g_btnFsReset) {
            SetWindowText(g_btnFsReset, L"Reset Frame Server");
            InvalidateRect(g_btnFsReset, nullptr, TRUE);
        }
        if (w == 1) {
            actLog(L"frame server: restarted");
            setStatus(true, L"Windows camera service restarted");
            retryCameraOpen(); // the old graph went down with the service
        } else if (w == 2) {
            actLog(L"frame server: reset cancelled at the administrator prompt");
            setStatus(true, L"Camera service restart cancelled");
            retryCameraOpen();
        } else {
            actLog(L"frame server: restart failed (sc.exe did not report success)");
            setStatus(false, L"Could not restart the Windows camera service \u2014 "
                L"run one sc stop/start FrameServer as administrator");
        }
        return 0;
    }
    if (m == WM_CABLE) {
        // Background VB-CABLE installer progress (see cableInstallThread).
        // w: 1=downloading 2=download failed 3=extracting 4=setup failed
        //    5=setup launched 6=installed 7=not found/cancelled
        //    8=the download is not trusted (no pinned hash, no VB-Audio signature).
        switch ((int)w) {
        case 1: setStatus(true, L"Downloading VB-CABLE\u2026"); break;
        case 2:
            g_cableBusy = false; updateCableButton();
            setStatus(false, L"Download failed \u2014 check internet, or get it at vb-audio.com/Cable");
            ShellExecute(hw, L"open", L"https://vb-audio.com/Cable/", nullptr, nullptr, SW_SHOWNORMAL);
            break;
        case 3: setStatus(true, L"Extracting VB-CABLE\u2026"); break;
        case 4:
            g_cableBusy = false; updateCableButton();
            setStatus(false, L"VB-CABLE setup failed \u2014 try Reinstall, or get it at vb-audio.com/Cable");
            break;
        case 5: setStatus(true, L"VB-CABLE setup running \u2014 click Install Driver, then reboot"); break;
        case 6:
            g_cableBusy = false;
            refreshAudioDevs(); updateCableButton();
            setStatus(true, L"VB-CABLE installed \u2014 reboot, then pick CABLE Input");
            break;
        case 7:
            g_cableBusy = false;
            refreshAudioDevs(); updateCableButton();
            setStatus(true, L"VB-CABLE not detected yet \u2014 reboot, then press Rescan");
            break;
        case 8:
            g_cableBusy = false; updateCableButton();
            setStatus(false, L"VB-CABLE download is neither the file this build expects nor "
                L"signed by VB-Audio \u2014 install it from vb-audio.com/Cable (see action.log)");
            break;
        }
        return 0;
    }
    if (m == WM_DRVPROG) {
        int stage = (int)LOWORD(w), op = (int)HIWORD(w);
        g_drvMsg = drvStageText(stage, op);
        drvDialogRefresh();
        setStatus(true, g_drvMsg);
        return 0;
    }
    if (m == WM_DRVDONE) {
        int op = (int)w, result = (int)l;
        g_drvBusy = false;
        g_drvMsg = drvDoneText(op, result);
        // A finished job changed devices: re-enumerate live so the pickers
        // and the left-rail output states tell the truth immediately.
        refreshAudioDevs(); updateCableButton();
        drvDialogRefresh();
        setStatus(result == kDrvOk, g_drvMsg);
        actLog(L"drivers: op=%d result=%d", op, result);
        return 0;
    }
    if (m == WM_SIZE) {
        if (w == SIZE_MINIMIZED && g_trayBehavior == 1) {
            if (!trayEnsure(hw)) return 0; // no icon: stay minimized, visible
            ShowWindow(hw, SW_HIDE);
            trayHiddenNote(hw, L"minimize");
            return 0;
        }
        if (w != SIZE_MINIMIZED) {
            // Anchors moved: dismiss popups positioned under the old layout.
            goldComboCloseAll();
            layoutWindow(hw);
        }
        return 0;
    }
    if (m == WM_DPICHANGED) { // dragged onto a monitor with another DPI
        rescaleForDpi(hw, (int)HIWORD(w), (const RECT*)l);
        return 0;
    }
    if (m == WM_GETMINMAXINFO) {
        MINMAXINFO* mi = (MINMAXINFO*)l;
        LONG mw = S(1120), mh = S(680);
        clientToWindow(&mw, &mh);
        mi->ptMinTrackSize.x = mw; mi->ptMinTrackSize.y = mh;
        return 0;
    }
    if (m == WM_QUERYENDSESSION || m == WM_ENDSESSION) {
        // Windows restart / shutdown / logoff. This is the one ending the app
        // cannot record from WM_DESTROY: the session is torn down around the
        // process, so the only trace used to be a log that just stopped. Naming
        // it here is what separates "Windows stopped it" from "something killed
        // it" (a power cut sends neither message, and then the run.marker left
        // for the next start is the evidence - see checkRunMarker).
        const DWORD flags = (DWORD)(ULONG_PTR)l;
        const wchar_t* kind = (flags & 0x80000000u) ? L"logoff" // ENDSESSION_LOGOFF
            : (flags & 0x40000000u) ? L"critical shutdown"     // ENDSESSION_CRITICAL
            : L"shutdown or restart";
        if (m == WM_QUERYENDSESSION) {
            actLog(L"session end: %ls requested (flags=0x%lx) - allowing it",
                kind, (unsigned long)flags);
            return TRUE; // never block: Windows kills apps that delay this
        }
        if (w) {
            actLog(L"session end: Windows is ending this session (%ls, flags=0x%lx) "
                L"- the app is being stopped by Windows, not quitting", kind,
                (unsigned long)flags);
        } else {
            actLog(L"session end: %ls was cancelled (flags=0x%lx)", kind,
                (unsigned long)flags);
        }
        return 0;
    }
    if (m == WM_CLOSE) {
        // X only hides when the user asked for it ("Close to system tray").
        // The default ("Keep in taskbar") and "Minimize to system tray" both
        // quit here, with the confirm dialog when enabled: closing a window
        // must never leave the app running invisibly unless that was chosen.
        if (g_trayBehavior == 2) {
            if (!trayEnsure(hw)) { // no icon: cancelling close beats vanishing
                actLog(L"close: cancelled (no tray icon)");
                setStatus(false, L"System tray unavailable \u2014 close cancelled so the window stays reachable");
                return 0;
            }
            ShowWindow(hw, SW_HIDE);
            trayHiddenNote(hw, L"close button");
            return 0;
        }
        if (!confirmQuitAllowed(hw)) { actLog(L"close: quit cancelled"); return 0; }
        actLog(L"close: quit confirmed");
    }
    if (m == WM_DESTROY) {
        UnregisterHotKey(hw, HOT_MIC_ID);
        UnregisterHotKey(hw, HOT_SPK_ID);
        if (g_hotHook) { UnhookWindowsHookEx(g_hotHook); g_hotHook = nullptr; }
        trayRemove();
        actLog(L"exit");
        // Last: only a real teardown clears the "did the last run finish?"
        // marker, so a kill/Windows shutdown/crash stays visible next start.
        clearRunMarker();
        savePrefs(); // persist background/watermark/slider choices too
        stopMicTest();
        dsShutdown();
        // g_cap is a top-level hidden window (see WinMain): unlike a
        // WS_CHILD it is NOT destroyed with hw, so destroy it explicitly.
        if (g_cap) { DestroyWindow(g_cap); g_cap = nullptr; }
        if (g_instMutex) { CloseHandle(g_instMutex); g_instMutex = nullptr; }
        PostQuitMessage(0); return 0;
    }
    return DefWindowProc(hw, m, w, l);
}

// ---- System specs (CPU/GPU/RAM/RAM type/OS) via registry + Win32 APIs ----
static std::wstring regStr(HKEY root, const wchar_t* key, const wchar_t* val) {
    uint8_t buf[1024] = {};
    DWORD n = sizeof buf;
    HKEY h{};
    if (RegOpenKeyEx(root, key, 0, KEY_READ, &h) != ERROR_SUCCESS) return L"";
    DWORD t = 0;
    LONG r = RegQueryValueEx(h, val, nullptr, &t, buf, &n);
    RegCloseKey(h);
    if (r != ERROR_SUCCESS) return L"";
    // Firmware/driver strings can carry stray control chars (a volume label
    // or BIOS field with a lone CR rewinds the specs EDIT caret and piles
    // text over itself). Flatten anything below space to a plain space.
    std::wstring out = (t == REG_SZ || t == REG_EXPAND_SZ)
        ? std::wstring((wchar_t*)buf)
        : std::wstring((wchar_t*)buf); // REG_MULTI_SZ or other: up to first NUL
    for (auto& c : out) if (c < 32) c = L' ';
    // Collapse padding runs so fixed-width firmware fields read cleanly.
    std::wstring terse;
    bool wasSpace = true; // also trims leading space
    for (auto c : out) {
        bool sp = (c == L' ');
        if (sp && wasSpace) continue;
        terse.push_back(c); wasSpace = sp;
    }
    if (!terse.empty() && terse.back() == L' ') terse.pop_back();
    return terse;
}
// Same flattening for non-registry strings (volume/filesystem labels,
// display/DXGI descriptions, computer name) before the specs report.
static std::wstring flatStr(std::wstring s) {
    for (auto& c : s) if (c < 32) c = L' ';
    return s;
}
// Memory sticks via WMI (works even when the firmware table is blocked).
// Fills type (DDR3/DDR4/DDR5...), max speed, stick count, total bytes.
static bool queryWmiMemory(std::wstring& type, int& speedMTs, int& sticks, unsigned long long& bytes) {
    type.clear(); speedMTs = 0; sticks = 0; bytes = 0;
    IWbemLocator* loc = nullptr;
    if (FAILED(CoCreateInstance(CLSID_WbemLocator, nullptr, CLSCTX_INPROC_SERVER, IID_IWbemLocator, (void**)&loc)) || !loc)
        return false;
    IWbemServices* svc = nullptr;
    bool ok = false;
    BSTR ns = SysAllocString(L"ROOT\\CIMV2");
    BSTR lang = SysAllocString(L"WQL");
    BSTR query = SysAllocString(L"SELECT SMBIOSMemoryType, Speed, Capacity FROM Win32_PhysicalMemory");
    if (SUCCEEDED(loc->ConnectServer(ns, nullptr, nullptr, nullptr, 0, nullptr, nullptr, &svc)) && svc) {
        CoSetProxyBlanket(svc, RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, nullptr,
            RPC_C_AUTHN_LEVEL_CALL, RPC_C_IMP_LEVEL_IMPERSONATE, nullptr, EOAC_NONE);
        IEnumWbemClassObject* en = nullptr;
        if (SUCCEEDED(svc->ExecQuery(lang, query,
                WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, nullptr, &en)) && en) {
            static const wchar_t* names[] = {L"",L"",L"",L"",L"",L"",L"",L"",L"",L"",L"",
                L"",L"",L"",L"",L"",L"",L"",L"",L"",L"",L"",L"",L"",
                L"DDR3",L"",L"DDR4",L"LPDDR",L"LPDDR2",L"LPDDR3",L"LPDDR4",L"",L"",L"",
                L"DDR5",L"LPDDR5"};
            IWbemClassObject* o = nullptr; ULONG n = 0;
            while (en->Next(WBEM_INFINITE, 1, &o, &n) == S_OK && n) {
                VARIANT v{};
                unsigned long long cap = 0; int mt = 0, sp = 0;
                if (SUCCEEDED(o->Get(L"Capacity", 0, &v, nullptr, nullptr)) && v.vt == VT_BSTR)
                    cap = _wtoi64(v.bstrVal);
                VariantClear(&v);
                if (SUCCEEDED(o->Get(L"SMBIOSMemoryType", 0, &v, nullptr, nullptr)) &&
                    (v.vt == VT_I4 || v.vt == VT_UI4 || v.vt == VT_I2)) mt = (int)v.lVal;
                VariantClear(&v);
                if (SUCCEEDED(o->Get(L"Speed", 0, &v, nullptr, nullptr)) &&
                    (v.vt == VT_I4 || v.vt == VT_UI4)) sp = (int)v.ulVal;
                VariantClear(&v);
                if (cap > 0) { ++sticks; bytes += cap; }
                if (mt > 0 && mt < (int)(sizeof(names)/sizeof(names[0])) && names[mt][0]) type = names[mt];
                if (sp > speedMTs) speedMTs = sp;
                o->Release();
            }
            en->Release();
            ok = sticks > 0;
        }
        svc->Release();
    }
    SysFreeString(ns); SysFreeString(lang); SysFreeString(query);
    loc->Release();
    return ok;
}

// Detailed hardware report: CPU, GPU (+VRAM via DXGI), memory (SMBIOS table
// first, WMI second - never punts to Task Manager), mainboard, BIOS, storage, OS.
// WMI on a worker thread with its own COM apartment. The UI thread can be
// dispatching an input-synchronous call (cross-process SendMessage, some
// automation) where outgoing COM is refused with RPC_E_CANTCALLOUT_ -
// ININPUTSYNCCALL; a fresh MTA thread is never in that state, so memory
// detection succeeds from every call path. Bounded wait keeps a wedged
// provider from freezing the UI (detached thread just exits on its own).
struct WmiMemResult { std::wstring type; int speed = 0; int sticks = 0; unsigned long long bytes = 0; bool ok = false; };
static bool queryWmiMemoryThreaded(std::wstring& type, int& speedMTs, int& sticks, unsigned long long& bytes) {
    auto prom = std::make_shared<std::promise<WmiMemResult>>();
    std::future<WmiMemResult> fut = prom->get_future();
    std::thread([prom] {
        HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        bool needUninit = SUCCEEDED(hr);
        WmiMemResult r;
        r.ok = queryWmiMemory(r.type, r.speed, r.sticks, r.bytes);
        if (needUninit) CoUninitialize();
        try { prom->set_value(std::move(r)); } catch (...) {}
    }).detach();
    if (fut.wait_for(std::chrono::seconds(10)) != std::future_status::ready)
        return false;
    WmiMemResult r = fut.get();
    if (!r.ok) return false;
    type = r.type; speedMTs = r.speed; sticks = r.sticks; bytes = r.bytes;
    return true;
}
static std::wstring sysSpecs() {
    std::wstring s;
    wchar_t tmp[512];
    constexpr DWORD SMB_RSMB = ((DWORD)'R' | ((DWORD)'S' << 8) | ((DWORD)'M' << 16) | ((DWORD)'B' << 24));

    // ---- CPU ----
    s += L"===== CPU =====\r\n";
    std::wstring cpu = regStr(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", L"ProcessorNameString");
    s += L"Name: " + (cpu.empty() ? L"Unknown" : flatStr(cpu)) + L"\r\n";
    SYSTEM_INFO si{}; GetSystemInfo(&si);
    DWORD threads = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
    // Real physical core count (dwNumberOfProcessors is logical, not physical).
    DWORD physical = 0;
    {
        DWORD len = 0;
        GetLogicalProcessorInformation(nullptr, &len);
        if (GetLastError() == ERROR_INSUFFICIENT_BUFFER && len) {
            std::vector<uint8_t> buf(len);
            auto* info = (SYSTEM_LOGICAL_PROCESSOR_INFORMATION*)buf.data();
            if (GetLogicalProcessorInformation(info, &len)) {
                DWORD n = len / sizeof(*info);
                for (DWORD i = 0; i < n; ++i)
                    if (info[i].Relationship == RelationProcessorCore) ++physical;
            }
        }
    }
    if (!physical) physical = si.dwNumberOfProcessors; // fallback, not fatal
    const wchar_t* arch = L"Unknown";
    if (si.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_AMD64) arch = L"x64";
    else if (si.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_ARM64) arch = L"ARM64";
    else if (si.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_INTEL) arch = L"x86";
    // max clock from registry (~MHz)
    HKEY hk{};
    std::wstring mhzStr;
    if (RegOpenKeyEx(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", 0, KEY_READ, &hk) == ERROR_SUCCESS) {
        DWORD v = 0; DWORD n = sizeof v;
        if (RegQueryValueEx(hk, L"~MHz", nullptr, nullptr, (BYTE*)&v, &n) == ERROR_SUCCESS && v)
            mhzStr = std::to_wstring(v) + L" MHz";
        RegCloseKey(hk);
    }
    swprintf(tmp, 512, L"Cores: %lu physical / %lu logical  |  Arch: %ls  |  Speed: %ls\r\n",
        (unsigned long)physical, (unsigned long)(threads ? threads : si.dwNumberOfProcessors),
        arch, mhzStr.empty() ? L"-" : mhzStr.c_str());
    s += tmp;

    // ---- GPU (DXGI: real names + dedicated VRAM; fallback: display devices) ----
    s += L"\r\n===== GPU =====\r\n";
    bool gotDxgi = false;
    if (HMODULE dx = LoadLibrary(L"dxgi.dll")) {
        typedef HRESULT (WINAPI *PFN)(REFIID, void**);
        PFN create = (PFN)GetProcAddress(dx, "CreateDXGIFactory");
        IDXGIFactory* fac = nullptr;
        if (create && SUCCEEDED(create(__uuidof(IDXGIFactory), (void**)&fac))) {
            for (UINT i = 0;; ++i) {
                IDXGIAdapter* ad = nullptr;
                if (fac->EnumAdapters(i, &ad) != S_OK || !ad) break;
                DXGI_ADAPTER_DESC d{};
                if (SUCCEEDED(ad->GetDesc(&d))) {
                    // skip the software (WARP) adapter
                    if (d.VendorId != 0x1414) {
                        double vram = d.DedicatedVideoMemory / 1073741824.0;
                        swprintf(tmp, 512, L"%ls  |  VRAM: %.1f GB dedicated  |  Shared: %.1f GB\r\n",
                            flatStr(d.Description).c_str(), vram, d.SharedSystemMemory / 1073741824.0);
                        s += tmp;
                        gotDxgi = true;
                    }
                }
                ad->Release();
            }
            fac->Release();
        }
        FreeLibrary(dx);
    }
    if (!gotDxgi) {
        std::vector<std::wstring> seen;
        for (int i = 0; ; ++i) {
            DISPLAY_DEVICE dd{}; dd.cb = sizeof dd;
            if (!EnumDisplayDevices(nullptr, i, &dd, 0)) break;
            if (!(dd.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP)) continue;
            std::wstring desc = flatStr(dd.DeviceString);
            bool dup = false;
            for (auto& p : seen) if (p == desc) { dup = true; break; }
            if (dup) continue;
            seen.push_back(desc);
            s += desc + L"\r\n";
        }
    }
    // primary display mode
    DEVMODE dm{}; dm.dmSize = sizeof dm;
    if (EnumDisplaySettings(nullptr, ENUM_CURRENT_SETTINGS, &dm) && dm.dmPelsWidth) {
        swprintf(tmp, 512, L"Display: %lux%lu @ %lu Hz\r\n", dm.dmPelsWidth, dm.dmPelsHeight, dm.dmDisplayFrequency);
        s += tmp;
    }

    // ---- Memory (SMBIOS type 17: per-stick size/type/speed) ----
    s += L"\r\n===== MEMORY =====\r\n";
    MEMORYSTATUSEX ms{}; ms.dwLength = sizeof ms;
    if (GlobalMemoryStatusEx(&ms)) {
        swprintf(tmp, 512, L"Installed: %.1f GB  |  Free: %.1f GB  |  In use: %lu%%\r\n",
            ms.ullTotalPhys / 1073741824.0, ms.ullAvailPhys / 1073741824.0, ms.dwMemoryLoad);
        s += tmp;
    }
    {
        DWORD sz = GetSystemFirmwareTable(SMB_RSMB, 0, nullptr, 0);
        // SMBIOS Memory Device Type values: 21-23 are reserved, so DDR3
        // sits at 24 (an older revision of this table missed one reserved
        // slot and reported every DDR4 stick as LPDDR). DDR5 = 34.
        const wchar_t* memTypes[] = {L"Unknown",L"Other",L"Unknown",L"DRAM",L"EDRAM",L"VRAM",L"SRAM",L"RAM",L"ROM",L"FLASH",L"EEPROM",L"FEPROM",L"EPROM",L"CDRAM",L"3DRAM",L"SDRAM",L"SGRAM",L"RDRAM",L"DDR",L"DDR2",L"DDR2 FB-DIMM",L"",L"",L"",L"DDR3",L"FBD2",L"DDR4",L"LPDDR",L"LPDDR2",L"LPDDR3",L"LPDDR4",L"Logical non-volatile",L"HBM",L"HBM2",L"DDR5",L"LPDDR5"};
        int sticks = 0;
        std::wstring found; int speed = 0; unsigned long long stickBytes = 0;
        if (sz > 8) {
            std::vector<uint8_t> buf(sz);
            if (GetSystemFirmwareTable(SMB_RSMB, 0, buf.data(), sz) == sz) {
                size_t off = 8;
                while (off + 4 < buf.size()) {
                    uint8_t t = buf[off], len = buf[off + 1];
                    if (t == 127 || len == 0) break;
                    if (t == 17 && len >= 0x28 && off + len <= buf.size()) {
                        uint32_t sizeMB = buf[off + 0x0C] | (buf[off + 0x0D] << 8);
                        // 0xFFFF (like 0x7FFF) means "see Extended Size"; bit 15
                        // set otherwise means the value is in KB, not MB.
                        // Ignoring either drops sticks or inflates sizes 1024x.
                        unsigned long long stickB = 0;
                        if (sizeMB == 0x7FFF || sizeMB == 0xFFFF) { // extended size in bytes at 0x1C
                            uint64_t eb = 0;
                            for (int b = 0; b < 8; ++b) eb |= (uint64_t)buf[off + 0x1C + b] << (8 * b);
                            stickB = eb;
                        } else if (sizeMB != 0) {
                            if (sizeMB & 0x8000) stickB = (unsigned long long)(sizeMB & 0x7FFF) * 1024ULL;
                            else stickB = (unsigned long long)sizeMB * 1048576ULL;
                        }
                        if (stickB) {
                            stickBytes += stickB;
                            ++sticks;
                            uint8_t mt = buf[off + 0x12];
                            int sp = buf[off + 0x15] | (buf[off + 0x16] << 8);
                            if (mt < sizeof(memTypes)/sizeof(memTypes[0]) && memTypes[mt][0]) found = memTypes[mt];
                            if (sp > 0) speed = sp;
                        }
                    }
                    off += len;
                    while (off + 1 < buf.size() && !(buf[off] == 0 && buf[off+1] == 0)) ++off;
                    off += 2;
                }
            }
        }
        if (!found.empty() || speed || sticks) {
            swprintf(tmp, 512, L"Type: %ls  |  Speed: %ls  |  Sticks: %d (%.1f GB)\r\n",
                found.empty() ? L"Unknown" : found.c_str(),
                speed ? (std::to_wstring(speed) + L" MT/s").c_str() : L"-",
                sticks, stickBytes / 1073741824.0);
            s += tmp;
        } else {
            // Firmware table blocked: fall back to WMI (worker thread, so it
            // works even under input-synchronous dispatch), never Task Manager.
            std::wstring wt; int wsp = 0, wsticks = 0; unsigned long long wbytes = 0;
            if (queryWmiMemoryThreaded(wt, wsp, wsticks, wbytes)) {
                swprintf(tmp, 512, L"Type: %ls  |  Speed: %ls  |  Sticks: %d (%.1f GB)\r\n",
                    wt.empty() ? L"Unknown" : wt.c_str(),
                    wsp ? (std::to_wstring(wsp) + L" MT/s").c_str() : L"-",
                    wsticks, wbytes / 1073741824.0);
                s += tmp;
            } else s += L"Type: Unknown (detection blocked on this machine)\r\n";
        }
    }

    // ---- Mainboard + BIOS ----
    s += L"\r\n===== MAINBOARD / BIOS =====\r\n";
    std::wstring bman = regStr(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\BIOS", L"BaseBoardManufacturer");
    std::wstring bprod = regStr(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\BIOS", L"BaseBoardProduct");
    std::wstring sysman = regStr(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\BIOS", L"SystemManufacturer");
    std::wstring sysprod = regStr(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\BIOS", L"SystemProductName");
    std::wstring bios = regStr(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\BIOS", L"BIOSVersion");
    std::wstring biosdate = regStr(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\BIOS", L"BIOSReleaseDate");
    auto placeholder = [](const std::wstring& v) {
        std::wstring l = v;
        for (auto& c : l) c = (wchar_t)towlower(c);
        return l.empty() || l == L"system manufacturer" || l == L"system product name" ||
               l == L"to be filled by o.e.m." || l == L"default string" ||
               l == L"not specified" || l == L"unknown" || l == L"none";
    };
    if (!bman.empty() || !bprod.empty()) s += L"Board: " + bman + (bman.empty() || bprod.empty() ? L"" : L" ") + bprod + L"\r\n";
    if ((!sysman.empty() && !placeholder(sysman)) || (!sysprod.empty() && !placeholder(sysprod))) {
        std::wstring sys;
        if (!sysman.empty() && !placeholder(sysman)) sys = sysman;
        if (!sysprod.empty() && !placeholder(sysprod)) sys += (sys.empty() ? L"" : L" ") + sysprod;
        if (!sys.empty()) s += L"System: " + sys + L"\r\n";
    }
    if (!bios.empty()) s += L"BIOS: " + bios + (biosdate.empty() ? L"" : L" (" + biosdate + L")") + L"\r\n";
    if (bman.empty() && sysman.empty() && bios.empty()) s += L"(unavailable)\r\n";

    // ---- Storage: every mounted volume (internal, external/USB, network, optical) ----
    s += L"\r\n===== STORAGE =====\r\n";
    // Suppress "No disk" system dialogs from empty optical drives / offline volumes.
    UINT oldMode = SetErrorMode(SEM_FAILCRITICALERRORS);
    DWORD drives = GetLogicalDrives();
    bool anyDrive = false;
    for (wchar_t L = L'A'; L <= L'Z'; ++L) {
        if (!(drives & (1u << (L - L'A')))) continue;
        wchar_t root[4] = {L, L':', L'\\', 0};
        UINT dt = GetDriveType(root);
        if (dt == DRIVE_NO_ROOT_DIR || dt == DRIVE_UNKNOWN) continue;
        const wchar_t* kind = L"Drive";
        if (dt == DRIVE_FIXED) kind = L"Internal";
        else if (dt == DRIVE_REMOVABLE) kind = L"External";
        else if (dt == DRIVE_REMOTE) kind = L"Network";
        else if (dt == DRIVE_CDROM) kind = L"Optical";
        else if (dt == DRIVE_RAMDISK) kind = L"RAM disk";
        ULARGE_INTEGER freeB{}, totalB{};
        wchar_t vol[128] = {}, fs[32] = {};
        GetVolumeInformation(root, vol, 128, nullptr, nullptr, nullptr, fs, 32);
        std::wstring vlabel = flatStr(vol[0] ? vol : L"Local Disk");
        std::wstring vfs = flatStr(fs[0] ? fs : L"?");
        if (GetDiskFreeSpaceEx(root, &freeB, &totalB, nullptr) && totalB.QuadPart) {
            swprintf(tmp, 512, L"%ls  %ls (%ls) [%ls]: %.1f GB free of %.1f GB\r\n", root,
                vlabel.c_str(), vfs.c_str(), kind,
                freeB.QuadPart / 1073741824.0, totalB.QuadPart / 1073741824.0);
        } else {
            // Present but not ready (empty optical drive, locked volume...).
            swprintf(tmp, 512, L"%ls  %ls (%ls) [%ls]: not ready\r\n", root,
                vlabel.c_str(), vfs.c_str(), kind);
        }
        s += tmp;
        anyDrive = true;
    }
    SetErrorMode(oldMode);
    if (!anyDrive) s += L"(no volumes found)\r\n";

    // ---- OS ----
    s += L"\r\n===== OS =====\r\n";
    std::wstring os = regStr(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", L"ProductName");
    std::wstring build = regStr(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", L"CurrentBuildNumber");
    s += (os.empty() ? L"Windows" : flatStr(os)) + (build.empty() ? L"" : L" (build " + flatStr(build) + L")") + L"\r\n";
    wchar_t hn[128] = {}; DWORD hnN = 128;
    if (GetComputerName(hn, &hnN)) s += L"PC: " + flatStr(hn) + L"\r\n";
    return s;
}

// ---- System specs dialog (modal popup, themed like the main window) ----
// The report used to live embedded at the bottom of Settings; it now opens
// on demand so the page stays compact. Modal = owner disabled while open.
static HWND g_specDlg = nullptr, g_specEdit = nullptr;
static HWND g_specDlgRefresh = nullptr, g_specDlgClose = nullptr;
static HWND g_specOwner = nullptr;
static void closeSpecDlg() {
    if (g_specDlg) { DestroyWindow(g_specDlg); g_specDlg = nullptr; }
    g_specEdit = g_specDlgRefresh = g_specDlgClose = nullptr;
    if (g_specOwner) {
        EnableWindow(g_specOwner, TRUE);
        SetForegroundWindow(g_specOwner);
        SetFocus(g_specOwner);
        g_specOwner = nullptr;
    }
}
// Plain popups have no dialog manager: Esc pressed in a child (edit box,
// button) would die there. Forward it so the dialog always closes on Esc.
static LRESULT CALLBACK SpecChildProc(HWND hw, UINT m, WPARAM w, LPARAM l,
        UINT_PTR, DWORD_PTR) {
    if ((m == WM_KEYDOWN || m == WM_SYSKEYDOWN) && w == VK_ESCAPE) {
        if (HWND dlg = GetParent(hw)) SendMessage(dlg, WM_KEYDOWN, w, l);
        return 0;
    }
    return DefSubclassProc(hw, m, w, l);
}
static LRESULT CALLBACK SpecDlgProc(HWND hw, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_DRAWITEM) {
        DRAWITEMSTRUCT* d = (DRAWITEMSTRUCT*)l;
        if (d->hwndItem == g_specDlgRefresh || d->hwndItem == g_specDlgClose) {
            wchar_t t[64] = {};
            GetWindowText(d->hwndItem, t, 64);
            drawGoldButton(d, t[0] ? t : L"Action", false);
            return TRUE;
        }
    }
    if (m == WM_CTLCOLOREDIT || m == WM_CTLCOLORSTATIC) {
        HDC hdc = (HDC)w;
        SetBkColor(hdc, COL_BG); SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, COL_TEXT);
        return (LRESULT)g_bgBrush;
    }
    if (m == WM_COMMAND) {
        HWND src = (HWND)l;
        if (src == g_specDlgRefresh) {
            if (g_specEdit) {
                std::wstring s = sysSpecs();
                SetWindowText(g_specEdit, s.c_str());
            }
            return 0;
        }
        if (src == g_specDlgClose) { closeSpecDlg(); return 0; }
    }
    if (m == WM_KEYDOWN && w == VK_ESCAPE) { closeSpecDlg(); return 0; }
    if (m == WM_CLOSE) { closeSpecDlg(); return 0; }
    return DefWindowProc(hw, m, w, l);
}
static void openSpecDlg(HWND owner) {
    if (g_specDlg) { // already open: just bring it forward
        SetForegroundWindow(g_specDlg);
        return;
    }
    static bool clsReg = false;
    if (!clsReg) {
        WNDCLASSEX wc{}; wc.cbSize = sizeof wc;
        wc.lpfnWndProc = SpecDlgProc;
        wc.hInstance = GetModuleHandle(nullptr);
        wc.lpszClassName = L"GTXSpecDlg";
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        wc.hbrBackground = g_bgBrush ? g_bgBrush : (HBRUSH)GetStockObject(BLACK_BRUSH);
        if (!RegisterClassEx(&wc)) return;
        clsReg = true;
    }
    RECT orc{}; GetWindowRect(owner, &orc);
    const int DW = 620, DH = 540;
    int dx = orc.left + ((orc.right - orc.left) - DW) / 2;
    int dy = orc.top + ((orc.bottom - orc.top) - DH) / 2;
    if (dx < 0) dx = 0; if (dy < 0) dy = 0;
    HINSTANCE hi = (HINSTANCE)(LONG_PTR)GetWindowLongPtr(owner, GWLP_HINSTANCE);
    HWND dlg = CreateWindowEx(WS_EX_DLGMODALFRAME, L"GTXSpecDlg", L"System Specifications",
        WS_POPUPWINDOW | WS_CAPTION | WS_VISIBLE | WS_CLIPSIBLINGS,
        dx, dy, DW, DH, owner, nullptr, hi, nullptr);
    if (!dlg) return;
    g_specDlg = dlg; g_specOwner = owner;
    SendMessage(dlg, WM_SETICON, ICON_SMALL,
        (LPARAM)LoadIcon(GetModuleHandle(nullptr), MAKEINTRESOURCE(IDI_APPICON)));
    // Children are placed in client space, so the margins come off the client
    // rect, not DW/DH: the caption is ~11 px of a 540 px window, and using the
    // window height put the button row past the bottom of the client at every
    // scale (which nothing could see - PrintWindow is blank for these popups).
    RECT cr{}; GetClientRect(dlg, &cr);
    const int CW = cr.right, CH = cr.bottom;
    std::wstring s = sysSpecs();
    g_specEdit = CreateWindow(L"EDIT", s.c_str(),
        WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_LEFT | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
        16, 14, CW - 32, CH - 96, dlg, nullptr, hi, nullptr);
    SendMessage(g_specEdit, WM_SETFONT, (WPARAM)uiFontShared(kTextSz, false), TRUE);
    g_specDlgRefresh = CreateWindow(L"BUTTON", L"Refresh", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
        16, CH - 68, 150, 28, dlg, nullptr, hi, nullptr);
    g_specDlgClose = CreateWindow(L"BUTTON", L"Close", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
        CW - 166, CH - 68, 150, 28, dlg, nullptr, hi, nullptr);
    SetWindowSubclass(g_specEdit, SpecChildProc, 0, 0);
    SetWindowSubclass(g_specDlgRefresh, SpecChildProc, 0, 0);
    SetWindowSubclass(g_specDlgClose, SpecChildProc, 0, 0);
    scaleDialog(dlg);
    EnableWindow(owner, FALSE); // modal: main window waits for the dialog
    SetForegroundWindow(dlg);
    SetFocus(g_specDlgClose);
}

// ---- Diagnostics dialog (status history + action.log tail) ----
// The Settings page has no room left for an embedded log box, so the recent
// status messages and the last actions surface here on demand: same modal
// pattern as System specs.
static HWND g_diagDlg = nullptr, g_diagEdit = nullptr;
static HWND g_diagDlgRefresh = nullptr, g_diagDlgCopy = nullptr, g_diagDlgClose = nullptr;
static HWND g_diagOwner = nullptr;
static void closeDiagDlg() {
    if (g_diagDlg) { DestroyWindow(g_diagDlg); g_diagDlg = nullptr; }
    g_diagEdit = g_diagDlgRefresh = g_diagDlgCopy = g_diagDlgClose = nullptr;
    if (g_diagOwner) {
        EnableWindow(g_diagOwner, TRUE);
        SetForegroundWindow(g_diagOwner);
        SetFocus(g_diagOwner);
        g_diagOwner = nullptr;
    }
}
// Last ~40 lines of the action trail (UTF-8 on disk -> wide for the edit).
static std::wstring diagTailText() {
    std::wstring lp = actLogPath();
    if (lp.empty()) return L"No log location available.";
    std::wstring t = readLogTail(lp, 6144, 40);
    return t.empty() ? L"No actions logged yet." : t;
}
// The status line's own history, read back from status.log: every line already
// carries its date and time, so messages from the previous run read the same
// way as this run's and survive the message being replaced or the app exiting.
static std::wstring diagStatusText() {
    std::wstring t = readLogTail(statusLogPath(), 8192, 40);
    std::wstring out = L"Status messages \u2014 newest last (date, time; previous runs included)\r\n";
    out += t.empty() ? std::wstring(L"  (none recorded yet)\r\n") : t;
    out += L"\r\n";
    return out;
}
// The box's full text: what the status line showed (with timestamps) and then
// the action trail. Both go into the same read-only edit, so "Copy" hands over
// the message that was missed together with the actions that produced it.
static std::wstring diagBodyText() {
    std::wstring out = diagStatusText();
    out += L"Recent actions (action.log)\r\n";
    out += diagTailText();
    return out;
}
// A status landed while the dialog is open: rebuild it in place, keeping the
// scroll position so a message arriving does not yank the view. EM_GETSCROLLPOS
// and EM_SETSCROLLPOS are honoured by a multiline edit; if they are not, the
// rebuild simply scrolls back to the top and Refresh is still available.
static void diagStatusChanged() {
    if (!g_diagEdit) return;
    POINT sp{};
    SendMessage(g_diagEdit, WM_USER + 221, 0, (LPARAM)&sp);
    std::wstring s = diagBodyText();
    SetWindowText(g_diagEdit, s.c_str());
    SendMessage(g_diagEdit, WM_USER + 222, 0, (LPARAM)&sp);
}
static LRESULT CALLBACK DiagDlgProc(HWND hw, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_DRAWITEM) {
        DRAWITEMSTRUCT* d = (DRAWITEMSTRUCT*)l;
        if (d->hwndItem == g_diagDlgRefresh || d->hwndItem == g_diagDlgCopy ||
            d->hwndItem == g_diagDlgClose) {
            wchar_t t[64] = {};
            GetWindowText(d->hwndItem, t, 64);
            drawGoldButton(d, t[0] ? t : L"Action", false);
            return TRUE;
        }
    }
    if (m == WM_CTLCOLOREDIT || m == WM_CTLCOLORSTATIC) {
        HDC hdc = (HDC)w;
        SetBkColor(hdc, COL_BG); SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, COL_TEXT);
        return (LRESULT)g_bgBrush;
    }
    if (m == WM_COMMAND) {
        HWND src = (HWND)l;
        if (src == g_diagDlgRefresh) {
            diagStatusChanged();
            return 0;
        }
        if (src == g_diagDlgCopy) {
            std::wstring s = diagBodyText();
            bool ok = false;
            if (OpenClipboard(hw)) {
                EmptyClipboard();
                size_t bytes = (s.size() + 1) * sizeof(wchar_t);
                HGLOBAL hg = GlobalAlloc(GMEM_MOVEABLE, bytes);
                if (hg) {
                    wchar_t* dst = (wchar_t*)GlobalLock(hg);
                    if (dst) {
                        memcpy(dst, s.c_str(), bytes);
                        GlobalUnlock(hg);
                        ok = SetClipboardData(CF_UNICODETEXT, hg) != nullptr;
                    }
                    if (!ok) GlobalFree(hg); // owned by clipboard on success
                }
                CloseClipboard();
            }
            actLog(L"diag copied (%ls)", ok ? L"ok" : L"failed");
            MessageBox(hw, ok ? L"Diagnostics copied \u2014 paste into your bug report."
                              : L"Copy failed \u2014 clipboard is busy, try again.",
                L"Diagnostics", MB_OK | (ok ? MB_ICONINFORMATION : MB_ICONWARNING));
            return 0;
        }
        if (src == g_diagDlgClose) { closeDiagDlg(); return 0; }
    }
    if (m == WM_KEYDOWN && w == VK_ESCAPE) { closeDiagDlg(); return 0; }
    if (m == WM_CLOSE) { closeDiagDlg(); return 0; }
    return DefWindowProc(hw, m, w, l);
}
static void openDiagDlg(HWND owner) {
    if (g_diagDlg) { // already open: just bring it forward
        SetForegroundWindow(g_diagDlg);
        return;
    }
    static bool clsReg = false;
    if (!clsReg) {
        WNDCLASSEX wc{}; wc.cbSize = sizeof wc;
        wc.lpfnWndProc = DiagDlgProc;
        wc.hInstance = GetModuleHandle(nullptr);
        wc.lpszClassName = L"GTXDiagDlg";
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        wc.hbrBackground = g_bgBrush ? g_bgBrush : (HBRUSH)GetStockObject(BLACK_BRUSH);
        if (!RegisterClassEx(&wc)) return;
        clsReg = true;
    }
    RECT orc{}; GetWindowRect(owner, &orc);
    const int DW = 620, DH = 480;
    int dx = orc.left + ((orc.right - orc.left) - DW) / 2;
    int dy = orc.top + ((orc.bottom - orc.top) - DH) / 2;
    if (dx < 0) dx = 0; if (dy < 0) dy = 0;
    HINSTANCE hi = (HINSTANCE)(LONG_PTR)GetWindowLongPtr(owner, GWLP_HINSTANCE);
    HWND dlg = CreateWindowEx(WS_EX_DLGMODALFRAME, L"GTXDiagDlg", L"Diagnostics \u2014 recent status and actions",
        WS_POPUPWINDOW | WS_CAPTION | WS_VISIBLE | WS_CLIPSIBLINGS,
        dx, dy, DW, DH, owner, nullptr, hi, nullptr);
    if (!dlg) return;
    g_diagDlg = dlg; g_diagOwner = owner;
    SendMessage(dlg, WM_SETICON, ICON_SMALL,
        (LPARAM)LoadIcon(GetModuleHandle(nullptr), MAKEINTRESOURCE(IDI_APPICON)));
    RECT cr{}; GetClientRect(dlg, &cr); // client space, not DW/DH - see openSpecDlg
    const int CW = cr.right, CH = cr.bottom;
    std::wstring s = diagBodyText();
    g_diagEdit = CreateWindow(L"EDIT", s.c_str(),
        WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_LEFT | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
        16, 14, CW - 32, CH - 96, dlg, nullptr, hi, nullptr);
    SendMessage(g_diagEdit, WM_SETFONT, (WPARAM)uiFontShared(kTextSz, false), TRUE);
    g_diagDlgRefresh = CreateWindow(L"BUTTON", L"Refresh", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
        16, CH - 68, 150, 28, dlg, nullptr, hi, nullptr);
    g_diagDlgCopy = CreateWindow(L"BUTTON", L"Copy", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
        (CW - 150) / 2, CH - 68, 150, 28, dlg, nullptr, hi, nullptr);
    g_diagDlgClose = CreateWindow(L"BUTTON", L"Close", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
        CW - 166, CH - 68, 150, 28, dlg, nullptr, hi, nullptr);
    SetWindowSubclass(g_diagEdit, SpecChildProc, 0, 0);
    SetWindowSubclass(g_diagDlgRefresh, SpecChildProc, 0, 0);
    SetWindowSubclass(g_diagDlgCopy, SpecChildProc, 0, 0);
    SetWindowSubclass(g_diagDlgClose, SpecChildProc, 0, 0);
    scaleDialog(dlg);
    EnableWindow(owner, FALSE); // modal: main window waits for the dialog
    actLog(L"diag opened");
    SetForegroundWindow(dlg);
    SetFocus(g_diagDlgClose);
}

// ---- Drivers dialog (audio + video virtual device drivers) ----
// Settings keeps one row of buttons, so install/remove/repair for both drivers
// lives here: one place, live status for each driver, and the progress/result
// line the worker posts through WM_DRVPROG / WM_DRVDONE.
static HWND g_drvDlg = nullptr, g_drvOwner = nullptr;
static HWND g_drvHdr[2] = {};
static HWND g_drvAudStat = nullptr, g_drvVidStat = nullptr, g_drvMsgLbl = nullptr;
static HWND g_drvClose = nullptr;
static HWND g_drvAudBtn[3] = {};
static HWND g_drvVidBtn[3] = {};
static std::vector<HWND> g_drvBtns;

static void closeDrvDlg() {
    if (g_drvDlg) { DestroyWindow(g_drvDlg); g_drvDlg = nullptr; }
    g_drvAudStat = g_drvVidStat = g_drvMsgLbl = g_drvClose = nullptr;
    g_drvHdr[0] = g_drvHdr[1] = nullptr;
    for (HWND& b : g_drvAudBtn) b = nullptr;
    for (HWND& b : g_drvVidBtn) b = nullptr;
    g_drvBtns.clear();
    if (g_drvOwner) {
        EnableWindow(g_drvOwner, TRUE);
        SetForegroundWindow(g_drvOwner);
        SetFocus(g_drvOwner);
        g_drvOwner = nullptr;
    }
}
static void drvDialogRefresh() {
    if (!g_drvDlg) return;
    if (g_drvAudStat) {
        SetWindowText(g_drvAudStat, audioDriverStatus().c_str());
        InvalidateRect(g_drvAudStat, nullptr, TRUE);
    }
    if (g_drvVidStat) {
        SetWindowText(g_drvVidStat, videoDriverStatus().c_str());
        InvalidateRect(g_drvVidStat, nullptr, TRUE);
    }
    if (g_drvMsgLbl) {
        SetWindowText(g_drvMsgLbl, g_drvMsg.c_str());
        InvalidateRect(g_drvMsgLbl, nullptr, TRUE);
    }
    // One job at a time: both drivers are machine-wide and share the admin
    // prompt, so a second click would only race the first.
    for (HWND b : g_drvBtns)
        if (b) { EnableWindow(b, !g_drvBusy); InvalidateRect(b, nullptr, TRUE); }
}
static LRESULT CALLBACK DrvDlgProc(HWND hw, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_DRAWITEM) {
        DRAWITEMSTRUCT* d = (DRAWITEMSTRUCT*)l;
        if (d->hwndItem == g_drvClose) { drawGoldButton(d, L"Close", false); return TRUE; }
        for (HWND b : g_drvBtns) if (d->hwndItem == b) {
            wchar_t t[64] = {};
            GetWindowText(b, t, 64);
            drawGoldButton(d, t[0] ? t : L"Action", false);
            return TRUE;
        }
    }
    if (m == WM_CTLCOLORSTATIC) {
        HDC hdc = (HDC)w; HWND ctl = (HWND)l;
        SetBkColor(hdc, COL_BG); SetBkMode(hdc, TRANSPARENT);
        if (ctl == g_drvHdr[0] || ctl == g_drvHdr[1]) SetTextColor(hdc, COL_GOLD);
        else if (ctl == g_drvMsgLbl) SetTextColor(hdc, COL_YELLOW);
        else SetTextColor(hdc, COL_TEXT);
        return (LRESULT)g_bgBrush;
    }
    if (m == WM_COMMAND) {
        HWND src = (HWND)l;
        if (src == g_drvClose) { closeDrvDlg(); return 0; }
        int op = -1;
        if (!g_drvBusy) {
            for (int i = 0; i < 3; ++i) if (src == g_drvAudBtn[i]) op = kDrvAudioInstall + i;
            for (int i = 0; i < 3; ++i) if (src == g_drvVidBtn[i]) op = kDrvVideoInstall + i;
        }
        if (op >= 0) {
            // Reinstalling/uninstalling the cable while we hold it open always
            // fails: release the output first (the UI thread owns it).
            if (op == kDrvAudioRemove || op == kDrvAudioRepair) {
                micOutCloseAll();
                g_sess.pauseForDriverWork(); // the feed must not reopen mid-uninstall
            }
            g_drvBusy = true;
            g_drvMsg = drvStageText(kStageStart, op);
            drvDialogRefresh();
            actLog(L"drivers: op=%d start", op);
            std::thread(driverWorkThread, g_mainWnd, op).detach();
            return 0;
        }
        return 0;
    }
    if (m == WM_KEYDOWN && w == VK_ESCAPE) { closeDrvDlg(); return 0; }
    if (m == WM_CLOSE) { closeDrvDlg(); return 0; }
    return DefWindowProc(hw, m, w, l);
}
static void openDrvDlg(HWND owner) {
    if (g_drvDlg) { // already open: just bring it forward
        SetForegroundWindow(g_drvDlg);
        return;
    }
    static bool clsReg = false;
    if (!clsReg) {
        WNDCLASSEX wc{}; wc.cbSize = sizeof wc;
        wc.lpfnWndProc = DrvDlgProc;
        wc.hInstance = GetModuleHandle(nullptr);
        wc.lpszClassName = L"GTXDrvDlg";
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        wc.hbrBackground = g_bgBrush ? g_bgBrush : (HBRUSH)GetStockObject(BLACK_BRUSH);
        if (!RegisterClassEx(&wc)) return;
        clsReg = true;
    }
    RECT orc{}; GetWindowRect(owner, &orc);
    const int DW = 660, DH = 320;
    int dx = orc.left + ((orc.right - orc.left) - DW) / 2;
    int dy = orc.top + ((orc.bottom - orc.top) - DH) / 2;
    if (dx < 0) dx = 0; if (dy < 0) dy = 0;
    HINSTANCE hi = (HINSTANCE)(LONG_PTR)GetWindowLongPtr(owner, GWLP_HINSTANCE);
    HWND dlg = CreateWindowEx(WS_EX_DLGMODALFRAME, L"GTXDrvDlg", L"Virtual device drivers",
        WS_POPUPWINDOW | WS_CAPTION | WS_VISIBLE | WS_CLIPSIBLINGS,
        dx, dy, DW, DH, owner, nullptr, hi, nullptr);
    if (!dlg) return;
    g_drvDlg = dlg; g_drvOwner = owner;
    SendMessage(dlg, WM_SETICON, ICON_SMALL,
        (LPARAM)LoadIcon(GetModuleHandle(nullptr), MAKEINTRESOURCE(IDI_APPICON)));
    RECT cr{}; GetClientRect(dlg, &cr); // client space, not DW/DH - see openSpecDlg
    const int CW = cr.right, CH = cr.bottom;
    const int X = 20, VW = CW - 2 * 20, BW = 196, BH = 28, GAP = 10;
    const wchar_t* acts[3] = {L"Install driver", L"Remove driver", L"Repair driver"};
    int y = 18;
    g_drvHdr[0] = label(hi, dlg, L"AUDIO DRIVER \u2014 VB-CABLE", X, y, VW, 18, true, kHeadSz);
    y += 24;
    g_drvAudStat = label(hi, dlg, audioDriverStatus().c_str(), X, y, VW, 18, false, kTextSz);
    y += 26;
    for (int i = 0; i < 3; ++i) {
        g_drvAudBtn[i] = CreateWindow(L"BUTTON", acts[i], WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
            X + i * (BW + GAP), y, BW, BH, dlg, nullptr, hi, nullptr);
        g_drvBtns.push_back(g_drvAudBtn[i]);
    }
    y += BH + 20;
    g_drvHdr[1] = label(hi, dlg, L"VIDEO DRIVER \u2014 ZANPHAR BROADCASTER CAMERA", X, y, VW, 18, true, kHeadSz);
    y += 24;
    g_drvVidStat = label(hi, dlg, videoDriverStatus().c_str(), X, y, VW, 18, false, kTextSz);
    y += 26;
    for (int i = 0; i < 3; ++i) {
        g_drvVidBtn[i] = CreateWindow(L"BUTTON", acts[i], WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
            X + i * (BW + GAP), y, BW, BH, dlg, nullptr, hi, nullptr);
        g_drvBtns.push_back(g_drvVidBtn[i]);
    }
    g_drvMsgLbl = label(hi, dlg, g_drvMsg.c_str(), X, CH - 62, CW - 2 * X - 170, 34, false, kTextSz);
    g_drvClose = CreateWindow(L"BUTTON", L"Close", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
        CW - 20 - 150, CH - 66, 150, 28, dlg, nullptr, hi, nullptr);
    // Plain popups have no dialog manager: Esc typed into a child must be
    // forwarded (same trick the specs/diagnostics dialogs use).
    SetWindowSubclass(g_drvHdr[0], SpecChildProc, 0, 0);
    SetWindowSubclass(g_drvHdr[1], SpecChildProc, 0, 0);
    SetWindowSubclass(g_drvAudStat, SpecChildProc, 0, 0);
    SetWindowSubclass(g_drvVidStat, SpecChildProc, 0, 0);
    SetWindowSubclass(g_drvMsgLbl, SpecChildProc, 0, 0);
    SetWindowSubclass(g_drvClose, SpecChildProc, 0, 0);
    for (HWND b : g_drvBtns) SetWindowSubclass(b, SpecChildProc, 0, 0);
    drvDialogRefresh();
    scaleDialog(dlg);
    EnableWindow(owner, FALSE); // modal: main window waits for the dialog
    actLog(L"drivers dialog opened");
    SetForegroundWindow(dlg);
    SetFocus(g_drvClose);
}

// ---- layout check for the three popups (see dumpLayout) --------------------
// These are WS_POPUP owned windows: PrintWindow returns a blank image for them,
// and the main window's dump only walks its own children, so until now nothing
// measured them and nobody could look at one off-screen. The check reads their
// geometry straight from the controls, and the capture goes through WM_PRINT,
// which does paint a popup and its children into a memory DC.
static const char* dlgTag(HWND dlg) {
    if (dlg && dlg == g_specDlg) return "specs";
    if (dlg && dlg == g_diagDlg) return "diag";
    return "drv";
}
struct DlgDumpCtx { FILE* f; const char* tag; };
static BOOL CALLBACK dumpDlgChildProc(HWND c, LPARAM p) {
    DlgDumpCtx* x = (DlgDumpCtx*)p;
    dumpControl(x->f, GetParent(c), "child", nullptr, c, x->tag);
    return TRUE;
}
// 32-bit top-down BMP: the app links no imaging library, and any viewer (or
// System.Drawing) can open it, so a capture needs no new dependency.
static void saveDibBmp(const std::wstring& path, const void* bits, int w, int h) {
    if (!bits || w <= 0 || h <= 0) return;
    BITMAPINFOHEADER bih{};
    bih.biSize = sizeof bih; bih.biWidth = w; bih.biHeight = -h; // top-down
    bih.biPlanes = 1; bih.biBitCount = 32; bih.biCompression = BI_RGB;
    const DWORD px = (DWORD)w * 4 * (DWORD)h;
    BITMAPFILEHEADER fh{};
    fh.bfType = 0x4D42; fh.bfOffBits = sizeof fh + sizeof bih;
    fh.bfSize = fh.bfOffBits + px;
    FILE* f = _wfopen(path.c_str(), L"wb");
    if (!f) { actLog(L"dialog shot: cannot open %ls", path.c_str()); return; }
    fwrite(&fh, sizeof fh, 1, f);
    fwrite(&bih, sizeof bih, 1, f);
    fwrite(bits, 1, px, f);
    fclose(f);
}
static void captureDialog(HWND dlg, const std::wstring& path) {
    RECT cr{}; GetClientRect(dlg, &cr);
    const int w = cr.right, h = cr.bottom;
    HDC dc = CreateCompatibleDC(nullptr);
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w; bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32; bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!bmp || !bits) { if (bmp) DeleteObject(bmp); DeleteDC(dc); return; }
    HGDIOBJ old = SelectObject(dc, bmp);
    // WM_PRINT paints the children but not reliably the popup's own background,
    // and an untouched DIB would show through as black-by-accident.
    RECT rc{ 0, 0, w, h };
    FillRect(dc, &rc, g_bgBrush ? g_bgBrush : (HBRUSH)GetStockObject(BLACK_BRUSH));
    SendMessageW(dlg, WM_PRINT, (WPARAM)dc, PRF_CLIENT | PRF_CHILDREN | PRF_ERASEBKGND);
    GdiFlush();
    saveDibBmp(path, bits, w, h);
    SelectObject(dc, old);
    DeleteObject(bmp);
    DeleteDC(dc);
}
static void dumpOneDialog(HWND dlg, FILE* f) {
    const char* tag = dlgTag(dlg);
    RECT cr{}, wr{};
    GetClientRect(dlg, &cr);
    GetWindowRect(dlg, &wr);
    if (f) {
        // Client and window size are metrics, not child rects, so a scaling pass
        // cannot normalise them away: comparing them across forced scales is
        // what proves the dialog itself grew with the UI.
        fprintf(f, "metric\tDIALOG\t%s-client\t0\t0\t%ld\t%ld\t0\t%s\n", tag,
            (long)cr.right, (long)cr.bottom, tag);
        fprintf(f, "metric\tDIALOG\t%s-window\t0\t0\t%ld\t%ld\t0\t%s\n", tag,
            (long)(wr.right - wr.left), (long)(wr.bottom - wr.top), tag);
        DlgDumpCtx x{ f, tag };
        EnumChildWindows(dlg, dumpDlgChildProc, (LPARAM)&x);
    }
    if (!g_dialogShotDir.empty()) {
        std::wstring p = g_dialogShotDir;
        if (p.back() != L'/' && p.back() != L'\\') p += L'\\';
        captureDialog(dlg, p + std::wstring(tag, tag + strlen(tag)) + L".bmp");
    }
}
// Open each popup with the real openers, record it, close it. Runs instead of a
// normal launch (see the dump hook in WinMain), so the geometry measured is the
// one a user gets - including scaleDialog()'s growth.
static void dumpDialogs(HWND owner) {
    FILE* f = nullptr;
    if (!g_dialogDumpPath.empty()) {
        f = _wfopen(g_dialogDumpPath.c_str(), L"wb");
        if (!f) { actLog(L"dialog dump: cannot open %ls", g_dialogDumpPath.c_str()); return; }
        fprintf(f, "# ui-scale\t%.4f\n", g_uiScale);
    }
    openSpecDlg(owner);
    if (g_specDlg) { dumpOneDialog(g_specDlg, f); closeSpecDlg(); }
    openDiagDlg(owner);
    if (g_diagDlg) { dumpOneDialog(g_diagDlg, f); closeDiagDlg(); }
    openDrvDlg(owner);
    if (g_drvDlg) { dumpOneDialog(g_drvDlg, f); closeDrvDlg(); }
    if (f) fclose(f);
}

// ---- Tray icon + GPU driver restart ----
// NIM_ADD can fail (Explorer not ready, icon rejected): g_inTray is only
// set on success, and the hide paths below refuse to hide the window when
// there is no confirmed icon — otherwise the app "vanishes" with no way
// back, which is exactly the "tray is broken" report.
// Test switch, documented in docs\VERIFY.md: GTX_TRAY_FORCE_FAIL=<n> refuses
// the first n icon adds, and a large n refuses them all. That is how the retry
// (n small: the icon arrives late, the window stays hidden) and the 5-second
// fallback (n large: no icon at all, the window appears) are checked on demand,
// instead of waiting for a sign-in where Explorer is genuinely late. Unset, the
// count is 0 and nothing below runs.
static int g_trayForcedFails = -1; // -1 = read the environment on first use
static bool trayTestForcedFailure() {
    if (g_trayForcedFails < 0) {
        wchar_t buf[16]{};
        DWORD n = GetEnvironmentVariableW(L"GTX_TRAY_FORCE_FAIL", buf, (DWORD)std::size(buf));
        int want = 0;
        for (DWORD i = 0; i < n && i < std::size(buf); ++i) {
            if (buf[i] < L'0' || buf[i] > L'9') { want = 0; break; }
            want = want * 10 + (int)(buf[i] - L'0');
            if (want > 100000) { want = 100000; break; }
        }
        g_trayForcedFails = want;
        if (want > 0)
            actLog(L"tray icon: GTX_TRAY_FORCE_FAIL=%d - refusing the first %d add(s) (test switch)",
                want, want);
    }
    if (g_trayForcedFails > 0) { --g_trayForcedFails; return true; }
    return false;
}
static bool trayAdd(HWND hw) {
    NOTIFYICONDATA nid{};
    nid.cbSize = sizeof nid;
    nid.hWnd = hw; nid.uID = 1;
    nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    nid.uCallbackMessage = WM_TRAY;
    HINSTANCE exeMod = GetModuleHandle(nullptr);
    HICON appIcon = exeMod ? LoadIcon(exeMod, MAKEINTRESOURCE(IDI_APPICON)) : nullptr;
    nid.hIcon = appIcon ? appIcon : LoadIcon(nullptr, IDI_APPLICATION);
    g_trayIconMain = nid.hIcon;
    if (!g_trayIconFlash) g_trayIconFlash = LoadIcon(nullptr, IDI_EXCLAMATION);
    // Hover tip: the name alone left people guessing what the icon can do, so
    // it also says where the menu is. 128 chars is the field, this is ~50.
    wcscpy_s(nid.szTip, L"Zanphar's GTX Broadcaster \u2014 right-click for the menu");
    if (trayTestForcedFailure()) return false; // test switch, see docs\VERIFY.md
    if (!Shell_NotifyIcon(NIM_ADD, &nid)) return false;
    nid.uFlags = 0; nid.uVersion = NOTIFYICON_VERSION_4;
    Shell_NotifyIcon(NIM_SETVERSION, &nid);
    g_inTray = true;
    return true;
}
static bool trayEnsure(HWND hw) { if (!g_inTray) trayAdd(hw); return g_inTray; }
// Sign-in launch: Explorer can still be starting when the app gets here, and
// NIM_ADD is refused until its notification area exists - the first refusal
// used to be taken as the answer. Retry for a few seconds instead, ON A TIMER:
// a wait loop here would hold the message loop, so the camera open, the mute
// hotkeys and every timer would start seconds late. The window stays hidden
// while the retries run (startTrayBegin decides that) and only appears if they
// all fail, because no icon means no way back.
static constexpr int kTrayRetryMs = 250;      // between attempts
static constexpr DWORD kTrayRetryTotalMs = 5000; // give up after this long
static DWORD g_trayRetryDeadline = 0;
static int g_trayRetryShow = SW_SHOWNORMAL;   // nCmdShow to use if it fails
// True = the icon is up, stay hidden. False = refused for now: timer 4 keeps
// trying, and startTrayTick shows the window when the retries run out.
static bool startTrayBegin(HWND hw, int show) {
    if (trayEnsure(hw)) return true;
    g_trayRetryShow = show;
    g_trayRetryDeadline = GetTickCount() + kTrayRetryTotalMs;
    SetTimer(hw, 4, kTrayRetryMs, nullptr);
    actLog(L"tray icon: not registered yet - retrying for 5 s, window stays hidden");
    return false;
}
static void startTrayTick(HWND hw) {
    if (trayEnsure(hw)) {
        KillTimer(hw, 4);
        actLog(L"tray icon: added after a retry");
        if (!IsWindowVisible(hw) || IsIconic(hw)) {
            trayHiddenNote(hw, L"startup");
            actLog(L"startup: hidden in the system tray (Settings: start minimized)");
        }
        return;
    }
    if ((int)(GetTickCount() - g_trayRetryDeadline) >= 0) {
        KillTimer(hw, 4);
        actLog(L"startup: no tray icon after 5 s of retries - the window stays visible");
        ShowWindow(hw, g_trayRetryShow);
    }
}
// One-time balloon the first time we hide: new tray icons start inside the
// Windows 11 overflow panel, so without this users think the app vanished.
static void trayBalloon() {
    if (s_trayBalloonShown || !g_inTray || !g_mainWnd) return;
    NOTIFYICONDATA nid{};
    nid.cbSize = sizeof nid;
    nid.hWnd = g_mainWnd; nid.uID = 1;
    nid.uFlags = NIF_INFO;
    wcscpy_s(nid.szInfoTitle, L"Zanphar's GTX Broadcaster");
    wcscpy_s(nid.szInfo, L"Running in the system tray \u2014 right-click the icon for Microphone, Speakers, Camera, Show and Quit.");
    nid.dwInfoFlags = NIIF_INFO;
    if (Shell_NotifyIcon(NIM_MODIFY, &nid)) s_trayBalloonShown = true;
}
// Every hide-to-tray also blinks the icon ~3s so it is easy to find no
// matter where Windows parked it (position-independent: follow the blink).
// The blink self-cancels on restore (first tick sees a visible window).
static void trayHiddenNote(HWND hw, const wchar_t* why) {
    trayBalloon(); // one-time "running in tray" hint
    if (g_inTray && hw && g_trayIconMain) {
        g_flashLeft = 8;
        SetTimer(hw, 2, 350, nullptr);
    }
    actLog(L"tray hide (%ls)", why);
}
static void trayFlashTick(HWND hw) {
    if (!g_inTray || !hw) { if (hw) KillTimer(hw, 2); g_flashLeft = 0; return; }
    NOTIFYICONDATA nid{};
    nid.cbSize = sizeof nid;
    nid.hWnd = hw; nid.uID = 1;
    nid.uFlags = NIF_ICON;
    if ((IsWindowVisible(hw) && !IsIconic(hw)) || --g_flashLeft < 0) {
        KillTimer(hw, 2); g_flashLeft = 0;
        nid.hIcon = g_trayIconMain; // restored (or finished): real icon back
        Shell_NotifyIcon(NIM_MODIFY, &nid);
        return;
    }
    nid.hIcon = (g_flashLeft % 2) ? g_trayIconFlash : g_trayIconMain;
    if (!nid.hIcon) nid.hIcon = g_trayIconMain;
    Shell_NotifyIcon(NIM_MODIFY, &nid);
}
// Real-quit gate: the tray icon, virtual camera and CABLE feed all die with
// the process, so quitting mid-call orphans OBS / Streamlabs / Messenger.
// Skipped when the user unticked "Confirm before quitting" in Settings.
static bool confirmQuitAllowed(HWND hw) {
    if (!g_confirmQuit) return true;
    int r = MessageBox(hw,
        L"Are you sure you want to quit? You'll lose video camera in supported applications.",
        L"Quit Zanphar's GTX Broadcaster", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2);
    return r == IDYES;
}
static void trayRemove() {
    if (!g_inTray || !g_mainWnd) return;
    NOTIFYICONDATA nid{};
    nid.cbSize = sizeof nid;
    nid.hWnd = g_mainWnd; nid.uID = 1;
    Shell_NotifyIcon(NIM_DELETE, &nid);
    g_inTray = false;
}
// Restarts the graphics driver without rebooting (same as Win+Ctrl+Shift+B).
// Sends the OS-level display-driver reset; screen flickers a few seconds.
static void restartGpuDriver() {
    // Official key combo Win+Ctrl+Shift+B triggers the OS driver reset.
    // Synthesize it via keybd_event so behavior matches exactly.
    keybd_event(VK_LWIN, 0, 0, 0);
    keybd_event(VK_CONTROL, 0, 0, 0);
    keybd_event(VK_SHIFT, 0, 0, 0);
    keybd_event('B', 0, 0, 0);
    keybd_event('B', 0, KEYEVENTF_KEYUP, 0);
    keybd_event(VK_SHIFT, 0, KEYEVENTF_KEYUP, 0);
    keybd_event(VK_CONTROL, 0, KEYEVENTF_KEYUP, 0);
    keybd_event(VK_LWIN, 0, KEYEVENTF_KEYUP, 0);
}

static HFONT uiFont(int sz, bool bold) {
    // sz is a design size; S() makes every font follow the UI scale, which is
    // what keeps labels, buttons and owner-drawn text proportional to the
    // scaled controls they sit in.
    return CreateFont(S(sz < 1 ? 1 : sz), 0, 0, 0, bold ? FW_BOLD : FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY, DEFAULT_PITCH, L"Segoe UI");
}
// Fonts handed to a control through WM_SETFONT must outlive the call, and the
// drawing helpers reuse uiFont() directly and delete what it returns. These
// are cached instead: label() built a fresh HFONT per control and every
// dialog open built more that nobody ever freed - a GDI handle leak that grew
// with each open (the drivers dialog alone leaked five per visit).
static std::vector<std::pair<int, HFONT>> g_fontCache;
static HFONT uiFontShared(int sz, bool bold) {
    int key = (sz << 1) | (bold ? 1 : 0);
    for (auto& e : g_fontCache) if (e.first == key) return e.second;
    HFONT f = uiFont(sz, bold);
    g_fontCache.emplace_back(key, f);
    return f;
}
// Drop the cache for a live re-scale: the controls are re-pointed at freshly
// sized fonts by rescaleUi, and anything built later recreates its own.
static void uiFontSharedReset() {
    for (auto& e : g_fontCache) DeleteObject(e.second);
    g_fontCache.clear();
}
// ---- live re-scale on WM_DPICHANGED --------------------------------------
// One control as it was built: its font's design size and its design rect.
// Both are recovered by dividing out the current scale before the scale
// changes, so the new layout is computed from design values rather than from
// the rounded pixels of the old one - multiplying rounded rects by a ratio
// drifts a pixel per move, which showed up as a 136 px half-column after a
// 150% -> 200% move.
struct UiChild {
    HWND h = nullptr;
    int fontDesign = 0;
    bool bold = false;
    RECT design{};
};
static int designPx(int px) { return (int)(px / g_uiScale + 0.5f); }
static BOOL CALLBACK collectChildProc(HWND c, LPARAM p) {
    auto* v = (std::vector<UiChild>*)p;
    UiChild u; u.h = c;
    if (HFONT f = (HFONT)SendMessageW(c, WM_GETFONT, 0, 0)) {
        LOGFONTW lf{};
        if (GetObjectW(f, sizeof lf, &lf) && lf.lfHeight) {
            const int design = designPx((int)std::fabs((float)lf.lfHeight));
            u.fontDesign = design > 0 ? design : 15;
            u.bold = lf.lfWeight >= FW_BOLD;
        }
    }
    RECT r{}; GetWindowRect(c, &r);
    if (HWND parent = GetParent(c)) MapWindowPoints(HWND_DESKTOP, parent, (POINT*)&r, 2);
    // Position from the corner, size from the width: rounding both edges
    // separately let a 203 px half-column (135 x 1.5) come back as 136, so a
    // 150% -> 200% move widened every half-column control by a pixel.
    u.design.left = designPx((int)r.left);
    u.design.top = designPx((int)r.top);
    u.design.right = u.design.left + designPx((int)(r.right - r.left));
    u.design.bottom = u.design.top + designPx((int)(r.bottom - r.top));
    v->push_back(u);
    return TRUE;
}
// A dropdown list measures its rows once (WM_MEASUREITEM) and caches the
// height, so a rescale has to hand it the new one or the popup keeps the rows
// it was opened with at the old scale.
static BOOL CALLBACK rescaleRowProc(HWND c, LPARAM) {
    wchar_t cls[32]{};
    GetClassNameW(c, cls, 32);
    if (!wcscmp(cls, L"ListBox") && (GetWindowLongW(c, GWL_STYLE) & LBS_OWNERDRAWFIXED))
        SendMessageW(c, LB_SETITEMHEIGHT, 0, S(22));
    return TRUE;
}
// Rebuild the UI at newScale in place: collect every child's design font and
// design rect, swap g_uiScale, recreate the fonts, re-place each child from its
// design rect, resize the window to the scaled design size, re-read the reflow
// baseline (so layoutWindow sees dx/dy = 0) and let it re-place the anchored
// controls.
static void rescaleUi(HWND hw, float newScale, int dpi) {
    if (!hw || newScale <= 0.0f) return;
    if (std::fabs(newScale - g_uiScale) < 0.001f) return;
    std::vector<UiChild> kids;
    EnumChildWindows(hw, collectChildProc, (LPARAM)&kids);
    g_uiScale = newScale;
    uiFontSharedReset();
    for (const UiChild& u : kids) {
        if (u.fontDesign)
            SendMessageW(u.h, WM_SETFONT, (WPARAM)uiFontShared(u.fontDesign, u.bold), TRUE);
        SetWindowPos(u.h, nullptr, S(u.design.left), S(u.design.top),
            S(u.design.right - u.design.left), S(u.design.bottom - u.design.top),
            SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
    }
    EnumChildWindows(hw, rescaleRowProc, 0);
    LONG rw = S(1120), rh = S(680);
    clientToWindow(&rw, &rh);
    SetWindowPos(hw, nullptr, 0, 0, rw, rh,
        SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    RECT cr{}; GetClientRect(hw, &cr);
    g_designCW = cr.right; g_designCH = cr.bottom;
    layoutWindow(hw);
    actLog(L"ui scale: %d%% (dpi %d, monitor move)",
        (int)(g_uiScale * 100 + 0.5f), dpi);
}
static void rescaleForDpi(HWND hw, int dpi, const RECT* suggested) {
    if (dpi <= 0) return;
    HMONITOR mon = MonitorFromPoint(POINT{ suggested ? suggested->left : 0,
        suggested ? suggested->top : 0 }, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{}; mi.cbSize = sizeof mi;
    if (!GetMonitorInfoW(mon, &mi)) return;
    g_movedToDpi = dpi; g_movedMonitor = mon; // layout check reports these
    rescaleUi(hw, scaleForMonitor(mon, dpi), dpi);
    // Windows' suggested rect carries a size we do not use (our scale need not
    // match the DPI ratio - 1.5x on a 100% 4K panel is the obvious case), so
    // take its corner and clamp our own scaled size into the work area.
    RECT wr{}; GetWindowRect(hw, &wr);
    const int w = wr.right - wr.left, hh = wr.bottom - wr.top;
    int x = suggested ? suggested->left : wr.left;
    int y = suggested ? suggested->top : wr.top;
    if (x > mi.rcWork.right - w) x = mi.rcWork.right - w;
    if (y > mi.rcWork.bottom - hh) y = mi.rcWork.bottom - hh;
    if (x < mi.rcWork.left) x = mi.rcWork.left;
    if (y < mi.rcWork.top) y = mi.rcWork.top;
    SetWindowPos(hw, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}
static HWND label(HINSTANCE h, HWND p, const wchar_t* t, int x, int y, int w, int hh, bool gold, int sz = 15) {
    // SS_NOPREFIX: a static otherwise eats '&' as a mnemonic, so "mic & camera"
    // was painted as "mic _camera" with the space underlined. Bitmaps never
    // need that here.
    HWND c = CreateWindow(L"STATIC", t, WS_CHILD | WS_VISIBLE | SS_NOPREFIX,
        x, y, w, hh, p, nullptr, h, nullptr);
    SendMessage(c, WM_SETFONT, (WPARAM)uiFontShared(sz, gold), TRUE);
    if (gold) SetProp(c, L"goldLabel", (HANDLE)1); // painted gold, see WM_CTLCOLORSTATIC
    return c;
}
// --- Custom gold/black controls (no system-white rendering) ---
struct GoldCheck { HWND self = nullptr; bool on = false; std::wstring text; int sz = 15; };
static std::vector<GoldCheck> g_checks;
struct GoldSlider { HWND self = nullptr; int pos = 70; bool drag = false; };
static std::vector<GoldSlider> g_sliders;
static GoldCheck* findCheck(HWND h) {
    for (auto& c : g_checks) if (c.self == h) return &c;
    return nullptr;
}
static GoldSlider* findSlider(HWND h) {
    for (auto& s : g_sliders) if (s.self == h) return &s;
    return nullptr;
}
static bool goldCheckOn(HWND c) { GoldCheck* k = findCheck(c); return k ? k->on : false; }
static void goldCheckSet(HWND c, bool on) { if (GoldCheck* k = findCheck(c)) { k->on = on; InvalidateRect(c, nullptr, TRUE); } }
static int goldSliderPos(HWND s) { GoldSlider* sl = findSlider(s); return sl ? sl->pos : 70; }
static void goldSliderSet(HWND s, int pos) {
    if (GoldSlider* sl = findSlider(s)) {
        sl->pos = std::clamp(pos, 0, 100);
        InvalidateRect(s, nullptr, TRUE);
    }
}
static LRESULT CALLBACK CheckProc(HWND hw, UINT m, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR) {
    GoldCheck* c = findCheck(hw);
    switch (m) {
    // Focus on click: the WM_KEYDOWN branch below (Space/Enter) is otherwise
    // unreachable after using the mouse, while sliders do take focus.
    case WM_LBUTTONDOWN: SetFocus(hw); SetCapture(hw); return 0;
    case WM_LBUTTONUP:
        if (c && GetCapture() == hw) {
            ReleaseCapture();
            RECT rc{}; GetClientRect(hw, &rc);
            POINT pt{(LONG)LOWORD(l), (LONG)HIWORD(l)};
            if (PtInRect(&rc, pt)) {
                c->on = !c->on;
                InvalidateRect(hw, nullptr, TRUE);
                SendMessage(GetParent(hw), WM_COMMAND, MAKEWPARAM(0, BN_CLICKED), (LPARAM)hw);
            }
        }
        return 0;
    case WM_KEYDOWN:
        if (c && (w == VK_SPACE || w == VK_RETURN)) {
            c->on = !c->on;
            InvalidateRect(hw, nullptr, TRUE);
            SendMessage(GetParent(hw), WM_COMMAND, MAKEWPARAM(0, BN_CLICKED), (LPARAM)hw);
            return 0;
        }
        break;
    case WM_GETDLGCODE: return DLGC_WANTCHARS | DLGC_WANTARROWS;
    case WM_PAINT: {
        // Broadcast effect-enable toggle: pill track + round knob.
        // ON = green track, white knob right. OFF = gray track, light knob left.
        PAINTSTRUCT ps; HDC hdc = BeginPaint(hw, &ps);
        RECT rc{}; GetClientRect(hw, &rc);
        FillRect(hdc, &rc, g_bgBrush ? g_bgBrush : (HBRUSH)GetStockObject(BLACK_BRUSH));
        int cy = (rc.top + rc.bottom) / 2;
        int sw = S(34), sh = S(18);
        if (sh < 2) sh = 2;
        int sx = rc.left + S(1), sy = cy - sh / 2;
        bool on = c && c->on;
        // track pill
        HBRUSH tb = CreateSolidBrush(on ? COL_GOLD : RGB(0x61, 0x61, 0x61));
        HPEN tp = CreatePen(PS_SOLID, 1, on ? COL_ACTIVE : RGB(0x61, 0x61, 0x61));
        HPEN oldP = (HPEN)SelectObject(hdc, tp);
        HBRUSH oldB = (HBRUSH)SelectObject(hdc, tb);
        RoundRect(hdc, sx, sy, sx + sw, sy + sh, sh, sh);
        SelectObject(hdc, oldB); DeleteObject(tb);
        // knob
        int kr = S(7) < 2 ? 2 : S(7);
        int kx = on ? (sx + sw - S(3) - kr) : (sx + S(3) + kr);
        HBRUSH kb = CreateSolidBrush(on ? COL_BRIGHT : COL_TITLE);
        SelectObject(hdc, kb);
        SelectObject(hdc, GetStockObject(NULL_PEN));
        Ellipse(hdc, kx - kr, cy - kr, kx + kr, cy + kr);
        SelectObject(hdc, oldP); DeleteObject(tp); DeleteObject(kb);
        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, COL_BRIGHT);
        HFONT f = uiFont(c ? c->sz : 15, false);
        HFONT old = (HFONT)SelectObject(hdc, f);
        RECT tr = rc; tr.left += sx + sw + S(8);
        DrawText(hdc, c ? c->text.c_str() : L"", -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        SelectObject(hdc, old); DeleteObject(f);
        if (GetFocus() == hw) DrawFocusRect(hdc, &rc);
        EndPaint(hw, &ps);
        return 0;
    }
    }
    return DefSubclassProc(hw, m, w, l);
}
static LRESULT CALLBACK SliderProc(HWND hw, UINT m, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR) {
    GoldSlider* s = findSlider(hw);
    auto setFromX = [&](int x) {
        if (!s) return;
        RECT rc{}; GetClientRect(hw, &rc);
        int tx = rc.left + S(10), tw = (rc.right - rc.left) - S(20);
        int p = (int)((x - tx) * 100.0 / (tw > 0 ? tw : 1));
        if (p < 0) p = 0; if (p > 100) p = 100;
        s->pos = p;
        InvalidateRect(hw, nullptr, TRUE);
    };
    switch (m) {
    case WM_LBUTTONDOWN: if (s) { SetCapture(hw); SetFocus(hw); s->drag = true; setFromX((int)(short)LOWORD(l)); } return 0;
    case WM_MOUSEMOVE: if (s && s->drag && (w & MK_LBUTTON)) setFromX((int)(short)LOWORD(l)); return 0;
    case WM_LBUTTONUP: if (s) { s->drag = false; if (GetCapture() == hw) ReleaseCapture(); } return 0;
    case WM_KEYDOWN:
        if (s) {
            if (w == VK_LEFT || w == VK_DOWN) s->pos = std::max(0, s->pos - 5);
            else if (w == VK_RIGHT || w == VK_UP) s->pos = std::min(100, s->pos + 5);
            else if (w == VK_HOME) s->pos = 0;
            else if (w == VK_END) s->pos = 100;
            else break;
            InvalidateRect(hw, nullptr, TRUE);
            return 0;
        }
        break;
    case WM_GETDLGCODE: return DLGC_WANTCHARS | DLGC_WANTARROWS;
    case WM_MOUSEWHEEL:
        if (s) { s->pos = std::clamp(s->pos + ((short)HIWORD(w) > 0 ? 5 : -5), 0, 100); InvalidateRect(hw, nullptr, TRUE); }
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT ps; HDC hdc = BeginPaint(hw, &ps);
        RECT rc{}; GetClientRect(hw, &rc);
        FillRect(hdc, &rc, g_bgBrush ? g_bgBrush : (HBRUSH)GetStockObject(BLACK_BRUSH));
        int cy = (rc.top + rc.bottom) / 2;
        int tx = rc.left + S(10), tw = (rc.right - rc.left) - S(20);
        int fx = tx + (int)(tw * (s ? s->pos : 70) / 100.0);
        // Broadcast slider: 2px gray track, 3px green fill, 8px round thumb, dot ticks.
        RECT rest{tx, cy - S(1), tx + tw, cy + S(1)};
        HBRUSH rb = CreateSolidBrush(COL_TRACK);
        FillRect(hdc, &rest, rb); DeleteObject(rb);
        RECT fill{tx, cy - S(1), fx, cy + S(2)};
        HBRUSH fb = CreateSolidBrush(COL_ACTIVE);
        FillRect(hdc, &fill, fb); DeleteObject(fb);
        // tick dots
        HBRUSH db = CreateSolidBrush(COL_TICK);
        HPEN np = CreatePen(PS_SOLID, 1, COL_TICK);
        HPEN oldP = (HPEN)SelectObject(hdc, np);
        HBRUSH oldB = (HBRUSH)SelectObject(hdc, db);
        for (int i = 0; i <= 10; ++i) {
            int x = tx + tw * i / 10;
            Ellipse(hdc, x - S(2), cy + S(5), x + S(2), cy + S(9));
        }
        SelectObject(hdc, oldB); SelectObject(hdc, oldP);
        DeleteObject(db); DeleteObject(np);
        // 8px round green thumb
        HBRUSH tb = CreateSolidBrush(COL_ACTIVE);
        HPEN op = CreatePen(PS_SOLID, 1, COL_ACTIVE);
        SelectObject(hdc, op); SelectObject(hdc, tb);
        Ellipse(hdc, fx - S(4), cy - S(4), fx + S(4), cy + S(4));
        SelectObject(hdc, oldP); DeleteObject(op); DeleteObject(tb);
        if (GetFocus() == hw) DrawFocusRect(hdc, &rc);
        EndPaint(hw, &ps);
        return 0;
    }
    }
    return DefSubclassProc(hw, m, w, l);
}
static float g_levelFwd();
static LRESULT CALLBACK MeterProc(HWND hw, UINT m, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR) {
    // Paint covers the full rect; suppress erase to avoid meter flicker.
    if (m == WM_ERASEBKGND) return 1;
    if (m == WM_PAINT) {
        PAINTSTRUCT ps; HDC hdc = BeginPaint(hw, &ps);
        RECT rc{}; GetClientRect(hw, &rc);
        FillRect(hdc, &rc, g_bgBrush ? g_bgBrush : (HBRUSH)GetStockObject(BLACK_BRUSH));
        // A thin recessed groove, not a framed box: the old gold outline made
        // the meter read as one more empty button in the column. Eight pixels
        // of track centered in the control is unmistakably a level bar.
        const int barH = S(8), lip = S(1) < 1 ? 1 : S(1);
        int mid = (rc.top + rc.bottom) / 2;
        RECT track{rc.left, mid - barH / 2, rc.right, mid + barH / 2};
        HBRUSH tb = CreateSolidBrush(RGB(0x33, 0x33, 0x33));
        FillRect(hdc, &track, tb); DeleteObject(tb);
        // 1 px lip on top and bottom keeps the groove readable on the dark bg.
        RECT lipR{track.left, track.bottom - lip, track.right, track.bottom};
        HBRUSH lb = CreateSolidBrush(RGB(0x22, 0x22, 0x22));
        FillRect(hdc, &lipR, lb); DeleteObject(lb);
        RECT inner{track.left, track.top + lip, track.right, track.bottom - lip};
        float lv = std::clamp(g_levelFwd(), 0.f, 1.f);
        int span = inner.right - inner.left;
        int fw = (int)(span * lv);
        if (fw > 0) {
            // green fill, yellow hot zone past 80%
            RECT fg{inner.left, inner.top, inner.left + fw, inner.bottom};
            HBRUSH fb = CreateSolidBrush(COL_ACTIVE);
            FillRect(hdc, &fg, fb); DeleteObject(fb);
            int hot = inner.left + (int)(span * 0.8);
            if (fg.right > hot) {
                RECT hz{fg.left > hot ? fg.left : hot, inner.top, fg.right, inner.bottom};
                HBRUSH yb = CreateSolidBrush(COL_YELLOW);
                FillRect(hdc, &hz, yb); DeleteObject(yb);
            }
        }
        // peak-hold tick: thin bright line that lingers on transients.
        float pk = std::clamp(g_peakFwd(), 0.f, 1.f);
        if (pk > 0.01f && span > 0) {
            int px = inner.left + (int)(span * pk);
            if (px >= inner.right) px = inner.right - 1;
            HPEN pp = CreatePen(PS_SOLID, S(2) < 1 ? 1 : S(2), RGB(0xff, 0xff, 0xff));
            HPEN o2 = (HPEN)SelectObject(hdc, pp);
            MoveToEx(hdc, px, track.top, nullptr); LineTo(hdc, px, track.bottom);
            SelectObject(hdc, o2); DeleteObject(pp);
        }
        EndPaint(hw, &ps);
        return 0;
    }
    return DefSubclassProc(hw, m, w, l);
}
// Gear menu subclass: Escape dismisses it like a real popup menu.
// (Focus-loss dismissal lives in WndProc as LBN_KILLFOCUS.)
static HWND check(HINSTANCE h, HWND p, const wchar_t* t, int x, int y, int sz = 15) {
    HWND c = CreateWindow(L"STATIC", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | SS_NOTIFY, x, y, 300, 22, p, nullptr, h, nullptr);
    g_checks.push_back({c, false, t, sz});
    SetWindowSubclass(c, CheckProc, 0, 0);
    return c;
}
// Narrow variant for side-by-side effect pairs (short text only:
// "Auto Frame" | "Vignette" — longer labels stay full-width).
static HWND checkW(HINSTANCE h, HWND p, const wchar_t* t, int x, int y, int w, int sz = 15) {
    HWND c = CreateWindow(L"STATIC", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | SS_NOTIFY, x, y, w, 22, p, nullptr, h, nullptr);
    g_checks.push_back({ c, false, t, sz });
    SetWindowSubclass(c, CheckProc, 0, 0);
    return c;
}
// Fully custom gold/black dropdown: owner-drawn field button + popup
// owner-drawn listbox. Native COMBOBOX closed fields/list selections cannot
// be reliably themed (themed drawing ignores CTLCOLOR), so we draw both.
struct GoldCombo {
    HWND btn = nullptr; HWND list = nullptr;
    std::vector<std::wstring> items; int sel = 0;
    // Set when the open list loses focus (click-away or click on its own
    // field). Lets BN_CLICKED tell "dismiss this click" from "open" so a
    // field click on an open popup closes it instead of flickering.
    DWORD focusLostAt = 0;
};
static std::vector<GoldCombo> g_combos;
static GoldCombo* findCombo(HWND h) {
    for (auto& c : g_combos) if (c.btn == h || c.list == h) return &c;
    return nullptr;
}
static void goldComboClose(GoldCombo* c) { if (c && c->list) ShowWindow(c->list, SW_HIDE); }
static void goldComboCloseAll() { for (auto& c : g_combos) goldComboClose(&c); }
// Clamp a dropdown rect inside its parent client area with breathing room:
// popups kissing (or crossing) the window edge look broken. Shrinks the
// height to fit rather than clipping rows.
static void clampPopup(HWND parent, int& x, int& y, int& w, int& hgt) {
    if (!parent) return;
    RECT pr{}; GetClientRect(parent, &pr);
    const int M = S(12); // minimum gap to any window edge
    if (w > pr.right - pr.left - 2 * M) w = pr.right - pr.left - 2 * M;
    if (x + w > pr.right - M) x = pr.right - M - w;
    if (x < pr.left + M) x = pr.left + M;
    if (hgt > pr.bottom - pr.top - 2 * M) hgt = pr.bottom - pr.top - 2 * M;
    if (y + hgt > pr.bottom - M) y = pr.bottom - M - hgt;
    if (y < pr.top + M) y = pr.top + M;
}
static void goldComboOpen(GoldCombo* c) {
    if (!c || !c->list || c->items.empty()) return;
    c->focusLostAt = 0;
    // WS_CHILD popup: coordinates are parent-client, so it renders inside
    // PrintWindow captures (WS_POPUP owned windows do not) and cannot be
    // orphaned behind other apps. Same pattern as the gear menu.
    HWND parent = GetParent(c->btn);
    if (parent) clipAllChildren(parent); // controls added since startup clip too
    RECT r{}; GetWindowRect(c->btn, &r);
    if (parent) MapWindowPoints(HWND_DESKTOP, parent, (POINT*)&r, 2);
    int w = r.right - r.left;
    // Row height, gap and frame come from the same scaled item height the
    // listbox measures with (WM_MEASUREITEM), so the popup always fits its rows.
    const int rowH = S(22), gap = S(2), frame = S(4), edge = S(12);
    int rows = (int)std::min<size_t>(c->items.size(), 8);
    int hgt = rows * rowH + frame;
    int x = r.left;
    int y = r.bottom + gap;
    if (parent) {
        RECT pr{}; GetClientRect(parent, &pr);
        // Not enough room below: flip above the field (with the same gap).
        if (y + hgt > pr.bottom - edge) y = r.top - hgt - gap;
        // Fewer rows rather than clipping when space is tight either way.
        int avail = (y == r.bottom + gap) ? (pr.bottom - edge - y) : (y - edge);
        int fit = avail / rowH;
        if (fit < rows) {
            rows = std::max(1, std::min(fit, (int)c->items.size()));
            hgt = rows * rowH + frame;
            if (y == r.bottom + gap) clampPopup(parent, x, y, w, hgt);
            else { y = r.top - hgt - gap; clampPopup(parent, x, y, w, hgt); }
        } else clampPopup(parent, x, y, w, hgt);
    }
    // Scrollbar only when rows overflow; a permanent disabled bar is clutter.
    LONG style = GetWindowLong(c->list, GWL_STYLE);
    bool needScroll = c->items.size() > 8;
    if (needScroll != ((style & WS_VSCROLL) != 0)) {
        SetWindowLong(c->list, GWL_STYLE, needScroll ? (style | WS_VSCROLL) : (style & ~WS_VSCROLL));
    }
    // NOTE: x (not r.left) — clampPopup may have shifted it off the edge.
    SetWindowPos(c->list, HWND_TOP, x, y, w, hgt, SWP_SHOWWINDOW | SWP_FRAMECHANGED);
    SendMessage(c->list, LB_SETCURSEL, (WPARAM)c->sel, 0);
    // Synchronous full repaint: the async show-paint has been observed to
    // validate with only the selected row drawn, leaving other rows
    // transparent (page shows through) until something re-invalidates them.
    InvalidateRect(c->list, nullptr, TRUE);
    UpdateWindow(c->list);
    SetFocus(c->list);
}
static HWND combo(HINSTANCE h, HWND p, const wchar_t* const* items, int n, int x, int y, int w = 300) {
    GoldCombo c;
    c.btn = CreateWindow(L"BUTTON", L"", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, x, y, w, 26, p, nullptr, h, nullptr);
    // WS_CHILD popup (not WS_POPUP): stays inside the main window so theme
    // captures include it, focus handling is local, and coords are client.
    // WS_CLIPSIBLINGS keeps underlying page labels from painting over rows.
    c.list = CreateWindowEx(0, L"LISTBOX", nullptr,
        WS_CHILD | WS_BORDER | WS_VSCROLL | WS_CLIPSIBLINGS | LBS_OWNERDRAWFIXED | LBS_NOTIFY | LBS_HASSTRINGS,
        0, 0, 10, 10, p, nullptr, h, nullptr);
    if (!g_probeComboList) g_probeComboList = c.list; // layout check reports its row height
    SendMessage(c.list, WM_SETFONT, (WPARAM)uiFontShared(15, false), TRUE);
    g_combos.push_back(c);
    GoldCombo* ref = &g_combos.back();
    for (int i = 0; i < n; ++i) {
        ref->items.push_back(items[i]);
        SendMessage(ref->list, LB_ADDSTRING, 0, (LPARAM)items[i]);
    }
    ref->sel = 0;
    return ref->btn;
}
static void goldComboAdd(HWND b, const wchar_t* s) {
    if (GoldCombo* c = findCombo(b)) {
        c->items.push_back(s);
        SendMessage(c->list, LB_ADDSTRING, 0, (LPARAM)s);
        InvalidateRect(c->btn, nullptr, TRUE);
    }
}
static void goldComboSetSel(HWND b, int i) {
    if (GoldCombo* c = findCombo(b)) {
        if (i >= 0 && i < (int)c->items.size()) c->sel = i;
        InvalidateRect(c->btn, nullptr, TRUE);
    }
}
// Drop every entry (listbox + backing vector) for a from-scratch rescan.
static void goldComboClear(HWND b) {
    if (GoldCombo* c = findCombo(b)) {
        c->items.clear(); c->sel = 0;
        SendMessage(c->list, LB_RESETCONTENT, 0, 0);
        InvalidateRect(c->btn, nullptr, TRUE);
    }
}
// Restore a previous selection by text after refill (index 0 if gone).
static void goldComboSelectText(HWND b, const std::wstring& t) {
    if (t.empty()) return;
    if (GoldCombo* c = findCombo(b)) {
        for (int i = 0; i < (int)c->items.size(); ++i)
            if (c->items[i] == t) { c->sel = i; InvalidateRect(c->btn, nullptr, TRUE); return; }
        c->sel = 0; InvalidateRect(c->btn, nullptr, TRUE);
    }
}
static std::wstring goldComboTextW(HWND b) {
    if (GoldCombo* c = findCombo(b)) {
        if (c->sel >= 0 && c->sel < (int)c->items.size()) return c->items[c->sel];
    }
    return L"";
}
static void goldComboFieldText(HWND b, wchar_t* buf, int n) {
    std::wstring s = goldComboTextW(b);
    if (n <= 0) return;
    wcsncpy(buf, s.c_str(), (size_t)(n - 1));
    buf[n - 1] = 0; // wcsncpy does NOT terminate on truncation
}
// Handles field clicks (toggle popup) + popup list commit/cancel. True = handled.
static bool goldComboCommand(HWND src, WORD code) {
    GoldCombo* c = findCombo(src);
    if (!c) return false;
    if (code == BN_CLICKED && src == c->btn) {
        // Mouse-down on the field steals focus from an open list, closing it
        // via LBN_KILLFOCUS just before this mouse-up arrives. A focus loss
        // within the same physical click means "dismiss": stay closed.
        // (Without this, clicking the field to dismiss instantly reopens.)
        bool sameClick = (GetTickCount() - c->focusLostAt) < 500;
        c->focusLostAt = 0;
        goldComboCloseAll();
        if (!sameClick) goldComboOpen(c);
        return true;
    }
    if (src == c->list) {
        if (code == LBN_SELCHANGE) {
            int i = (int)SendMessage(src, LB_GETCURSEL, 0, 0);
            if (i >= 0) { c->sel = i; InvalidateRect(c->btn, nullptr, TRUE); }
            goldComboClose(c);
            SetFocus(c->btn);
            return true;
        }
        if (code == LBN_KILLFOCUS || code == LBN_SELCANCEL) {
            c->focusLostAt = GetTickCount();
            goldComboClose(c);
            return true;
        }
    }
    return false;
}
static HWND slider(HINSTANCE h, HWND p, int x, int y, int w = 300) {
    HWND c = CreateWindow(L"STATIC", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | SS_NOTIFY, x, y, w, 30, p, nullptr, h, nullptr);
    g_sliders.push_back({c, 70, false});
    SetWindowSubclass(c, SliderProc, 0, 0);
    return c;
}
// Every active WASAPI endpoint (USB headsets, BT, HDMI, etc.) as
// (friendlyName, endpointId) pairs. IDs select the EXACT device even when
// two mics share a name and survive renames that break name matching.
static std::vector<std::pair<std::wstring, std::wstring>> enumMmEndpoints(EDataFlow flow) {
    std::vector<std::pair<std::wstring, std::wstring>> out;
    IMMDeviceEnumerator* de = nullptr;
    if (FAILED(CoCreateInstance(CLSID_MMDeviceEnumerator, nullptr, CLSCTX_INPROC_SERVER,
            IID_IMMDeviceEnumerator, (void**)&de)) || !de)
        return out;
    IMMDeviceCollection* col = nullptr;
    if (SUCCEEDED(de->EnumAudioEndpoints(flow, DEVICE_STATE_ACTIVE, &col)) && col) {
        UINT n = 0;
        if (SUCCEEDED(col->GetCount(&n))) {
            for (UINT i = 0; i < n; ++i) {
                IMMDevice* d = nullptr;
                if (SUCCEEDED(col->Item(i, &d)) && d) {
                    IPropertyStore* ps = nullptr;
                    if (SUCCEEDED(d->OpenPropertyStore(STGM_READ, &ps)) && ps) {
                        PROPVARIANT v{}; PropVariantInit(&v);
                        if (SUCCEEDED(ps->GetValue(PKEY_Device_FriendlyName, &v)) &&
                                v.vt == VT_LPWSTR && v.pwszVal) {
                            LPWSTR id = nullptr;
                            if (SUCCEEDED(d->GetId(&id)) && id) {
                                out.emplace_back(v.pwszVal, id);
                                CoTaskMemFree(id);
                            } else out.emplace_back(v.pwszVal, L"");
                        }
                        PropVariantClear(&v);
                        ps->Release();
                    }
                    d->Release();
                }
            }
        }
        col->Release();
    }
    de->Release();
    return out;
}
// Adds a dropdown entry unless its (case-insensitive) name is already listed.
static void addUniqueDev(HWND combo, const std::wstring& n) {
    if (GoldCombo* c = findCombo(combo)) {
        std::wstring ln = ciLower(n);
        for (auto& e : c->items) if (ciLower(e) == ln) return;
    }
    goldComboAdd(combo, n.c_str());
}
// True when the candidate is just a longer listed name cut off: MME caps
// device names at 31 chars, so only near-max-length candidates can qualify.
// Short generic names ("Speakers") are never treated as duplicates.
static bool isTruncatedDup(HWND combo, const std::wstring& n) {
    if (n.size() < 28) return false;
    if (GoldCombo* c = findCombo(combo)) {
        std::wstring ln = ciLower(n);
        for (auto& e : c->items) {
            std::wstring le = ciLower(e);
            if (le.size() > ln.size() && le.compare(0, ln.size(), ln) == 0) return true;
        }
    }
    return false;
}
// Device part of a friendly name: "Speakers (USB2.0 Device)" -> "usb2.0 device".
// Used to tell whether two endpoints belong to the same named device.
static std::wstring devBaseName(const std::wstring& n) {
    size_t open = n.find(L'(');
    std::wstring inner = (open == std::wstring::npos) ? n : n.substr(open + 1);
    if (!inner.empty() && inner.back() == L')') inner.pop_back();
    return ciLower(inner);
}
static bool devListHas(const std::vector<std::pair<std::wstring, std::wstring>>& list,
        const std::wstring& name) {
    std::wstring want = ciLower(name);
    for (auto& e : list) if (ciLower(e.first) == want) return true;
    return false;
}
// A microphone-only device still exposes a "Speakers (...)" node in the WinMM
// mapper, and keeps doing it after that endpoint is disabled in Windows - the
// list then offers an output that can never play. Detect exactly that: no such
// output in WASAPI, but a capture endpoint under the same device name. A real
// duplex device (headset) has its output in WASAPI, so it is never touched.
static bool micOnlyPhantomOutput(
        const std::vector<std::pair<std::wstring, std::wstring>>& caps,
        const std::vector<std::pair<std::wstring, std::wstring>>& rends,
        const std::wstring& outName) {
    if (devListHas(rends, outName)) return false;
    std::wstring base = devBaseName(outName);
    if (base.empty()) return false;
    for (auto& e : caps) if (devBaseName(e.first) == base) return true;
    return false;
}
static void fillAudioDevs(HWND mic, HWND spk) {
    // Rescan-safe: stale MME ids AND endpoint ids must not survive.
    g_micWaveIds.clear(); g_spkWaveIds.clear(); g_micEp.clear(); g_spkEp.clear();
    goldComboAdd(mic, L"Default Microphone");
    // Full WASAPI names first; MME entries that merely truncate one are skipped.
    for (auto& d : enumMmEndpoints(eCapture)) { addUniqueDev(mic, d.first); g_micEp.emplace_back(d); }
    UINT n = waveInGetNumDevs();
    for (UINT i = 0; i < n; ++i) {
        WAVEINCAPS c{};
        if (waveInGetDevCaps(i, &c, sizeof c) != MMSYSERR_NOERROR) continue;
        // Display dedups (skip names WASAPI already listed / truncations),
        // but the id map records EVERY MME name: the lookup key is the
        // listed WASAPI name, which usually equals the MME name exactly —
        // skipping display-dups here used to erase the twin and silently
        // drop MME opens to the Windows default.
        if (!isTruncatedDup(mic, c.szPname)) addUniqueDev(mic, c.szPname);
        g_micWaveIds.emplace_back(c.szPname, i);
    }
    goldComboSetSel(mic, 0);
    goldComboAdd(spk, L"Default speakers");
    auto spkEps = enumMmEndpoints(eRender);
    auto micEps = enumMmEndpoints(eCapture);
    for (auto& d : spkEps) { addUniqueDev(spk, d.first); g_spkEp.emplace_back(d); }
    UINT m = waveOutGetNumDevs();
    for (UINT i = 0; i < m; ++i) {
        WAVEOUTCAPS c{};
        if (waveOutGetDevCaps(i, &c, sizeof c) != MMSYSERR_NOERROR) continue;
        // The id map keeps every MME name so an already-saved selection still
        // resolves; only the LIST skips a microphone's phantom output.
        g_spkWaveIds.emplace_back(c.szPname, i);
        if (micOnlyPhantomOutput(micEps, spkEps, c.szPname)) {
            actLog(L"out: \"%ls\" is a microphone-only device's dead output - not listed",
                c.szPname);
            continue;
        }
        // Same split as inputs: display dedups, the id map records all.
        if (!isTruncatedDup(spk, c.szPname)) addUniqueDev(spk, c.szPname);
    }
    goldComboAdd(spk, L"CABLE Input (VB-CABLE)");
    goldComboSetSel(spk, 0);
}
// Re-enumerate audio devices after install/remove while running (VB-CABLE
// setup, USB headset plugged in...). Preserves selections by text, drops
// the cached waveOut so the next buffer re-resolves seamlessly, and only
// announces when the list actually changed. True = changed.
static bool refreshAudioDevs() {
    if (!g_micSrc || !g_spkSrc) return false;
    goldComboCloseAll();
    std::wstring micSel = goldComboTextW(g_micSrc), spkSel = goldComboTextW(g_spkSrc);
    goldComboClear(g_micSrc); goldComboClear(g_spkSrc);
    fillAudioDevs(g_micSrc, g_spkSrc);
    goldComboSelectText(g_micSrc, micSel);
    goldComboSelectText(g_spkSrc, spkSel);
    std::wstring sig;
    if (GoldCombo* m = findCombo(g_micSrc)) for (auto& s : m->items) { sig += s; sig += L'|'; }
    sig += L'#';
    if (GoldCombo* s2 = findCombo(g_spkSrc)) for (auto& s : s2->items) { sig += s; sig += L'|'; }
    if (sig == g_audioSig) { updateCableButton(); return false; }
    g_audioSig = sig;
    micOutCloseAll(); // output list moved: reopen on next buffer, no restart
    updateCableButton();
    warnIfCableDefault();
    // The list moved under a live session (unplug/replug, CABLE install):
    // the old capture/output handles may point at a dead device while the
    // combo silently fell back to index 0. Restart so the session follows
    // the (possibly new) selection instead of capturing a ghost. Manual
    // Test restarts immediately; the CABLE feed lets the timer re-arm it
    // through the normal backoff path.
    if (g_sess.testing() || g_sess.cableLive()) {
        bool wasTest = g_sess.testing(); // the mode survives the restart
        stopMicTest();
        if (wasTest) {
            startMicTest();
            if (!micCaptureOn()) {
                g_sess.failCapture();
                syncTestBtn();
            }
        }
    }
    return true;
}

// ---- DirectShow live capture (renders DS-only cameras: USB, OBS, ...) ----
// Graph: camera source -> SampleGrabber (RGB24, BufferCB copies frames) ->
// Null renderer. Frames are converted in grabDsFrame() like the VFW path.
static CRITICAL_SECTION g_dsCs; static bool g_dsCsInit = false;
static std::vector<uint8_t> g_dsRaw; static int g_dsW = 0, g_dsH = 0;
static bool g_dsRunning = false;
static IGraphBuilder* g_dsGraph = nullptr;
static IMediaControl* g_dsControl = nullptr;
static ISampleGrabber* g_dsGrab = nullptr;
static std::vector<std::pair<std::wstring, std::wstring>> g_dsDevs; // (friendly, devicePath)
static DWORD g_dsEnumMs = 0, g_mfEnumMs = 0; // last enumeration cost, for the log
static std::vector<std::pair<std::wstring, std::wstring>> g_mfDevs; // (friendly, symbolicLink)
static IMFSourceReader* g_mfReader = nullptr;
static IMFSourceReaderCallback* g_mfCB = nullptr;
static int g_dsBpp = 3; // bytes per pixel of g_dsRaw: 3 = DS RGB24, 4 = MF RGB32
static bool g_dsTopDown = false; // true when the negotiated DIB is top-down

class DsGrabCB : public ISampleGrabberCB {
    LONG m_ref = 1;
public:
    virtual ~DsGrabCB() {}
    STDMETHODIMP QueryInterface(REFIID iid, void** p) {
        if (!p) return E_POINTER;
        if (iid == IID_IUnknown || iid == IID_ISampleGrabberCB) {
            *p = static_cast<ISampleGrabberCB*>(this); AddRef(); return S_OK;
        }
        *p = nullptr; return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() { return InterlockedIncrement(&m_ref); }
    STDMETHODIMP_(ULONG) Release() {
        LONG n = InterlockedDecrement(&m_ref);
        if (!n) delete this;
        return n;
    }
    STDMETHODIMP SampleCB(double, IMediaSample*) { return S_OK; }
    STDMETHODIMP BufferCB(double, BYTE* pBuffer, long len) {
        CbInflight guard; // pBuffer lives in a filter stopDsCapture may release
        if (pBuffer && len > 0 && g_dsCsInit) {
            EnterCriticalSection(&g_dsCs);                if (g_dsRunning && g_dsW > 0 && g_dsH > 0 && (g_dsBpp == 3 || g_dsBpp == 4)) {
                int stride = ((g_dsW * g_dsBpp * 8 + 31) / 32) * 4;
                if (len >= stride * g_dsH) {
                    g_dsRaw.assign(pBuffer, pBuffer + (size_t)stride * g_dsH);
                    InterlockedIncrement(&g_dsSeq);
                }
            }
            LeaveCriticalSection(&g_dsCs);
        }
        return S_OK;
    }
};

static void stopDsCapture() {
    if (g_dsCsInit) {
        EnterCriticalSection(&g_dsCs);
        g_dsRunning = false;
        LeaveCriticalSection(&g_dsCs);
    } else g_dsRunning = false;
    // Stop the producers before unhooking: g_dsRunning == false already makes
    // BufferCB/OnReadSample drop the frame, and every object they touch is
    // still alive at this point, so pBuffer and the reader stay valid.
    if (g_dsControl) g_dsControl->Stop();
    if (g_mfReader) g_mfReader->Flush(MF_SOURCE_READER_ALL_STREAMS);
    // Then let callbacks that are already running finish BEFORE anything is
    // released - the callback object included: SetCallback(NULL, 1) drops the
    // grabber's reference, and releasing it while BufferCB executes would free
    // the object under a live member function. Stop() returns only once the
    // graph's streaming thread drained; the counter also covers the MF reader,
    // whose OnReadSample is delivered on its own thread.
    waitCallbacksDone(2000);
    if (g_dsGrab) g_dsGrab->SetCallback(nullptr, 1);
    if (g_mfReader) { IMFSourceReader* r = g_mfReader; g_mfReader = nullptr; r->Release(); }
    if (g_mfCB) { IMFSourceReaderCallback* c = g_mfCB; g_mfCB = nullptr; c->Release(); }
    if (g_dsGrab) { ISampleGrabber* g = g_dsGrab; g_dsGrab = nullptr; g->Release(); }
    if (g_dsControl) { IMediaControl* c = g_dsControl; g_dsControl = nullptr; c->Release(); }
    if (g_dsGraph) { IGraphBuilder* g = g_dsGraph; g_dsGraph = nullptr; g->Release(); }
    if (g_dsCsInit) {
        EnterCriticalSection(&g_dsCs);
        g_dsRaw.clear(); g_dsW = g_dsH = 0; g_dsBpp = 3; g_dsTopDown = false;
        LeaveCriticalSection(&g_dsCs);
    } else { g_dsW = g_dsH = 0; g_dsBpp = 3; }
    // VFW's stream buffer must not outlive the source that produced it.
    // The startup path connects VFW first, then DS/MF takes the device over;
    // without this clear, a single DS hiccup tick later grabs that seconds-old
    // VFW image (stale-frame jump = visible flicker). stopDsCapture runs on
    // every source switch, so the buffer dies with the source. Safe while a
    // VFW stream is still writing: g_camCs serializes, worst case one fresh
    // frame lands and grabVfwFrame is gated on wantTestPattern anyway.
    if (g_camCsInit) {
        EnterCriticalSection(&g_camCs);
        g_camRaw.clear(); g_camW = g_camH = 0;
        LeaveCriticalSection(&g_camCs);
    }
}

// ---- ksproxy filter built WITHOUT the device moniker ------------------------
// Resolving this camera's moniker never returns (ds_capture_probe sits in "bind
// moniker to filter" past 25s, every time), while the same filter created
// through ksproxy answers in milliseconds - EnumPins, the capture pin, and its
// 36 media types (ks_pin_probe stage B). So the moniker is the blocker, not the
// camera and not the driver. Build the filter directly; the moniker stays as a
// fallback for paths this route does not understand.
static const CLSID CLSID_KsProxyFilter =
    {0x17cca71b, 0xecd7, 0x11d0, {0xb9, 0x08, 0x00, 0xa0, 0xc9, 0x22, 0x31, 0x96}};

class KsDevicePathBag : public IPropertyBag {
    LONG refs = 1;
    std::wstring path;
public:
    explicit KsDevicePathBag(std::wstring p) : path(std::move(p)) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IPropertyBag) {
            *ppv = (IPropertyBag*)this;
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return (ULONG)InterlockedIncrement(&refs); }
    ULONG STDMETHODCALLTYPE Release() override {
        LONG r = InterlockedDecrement(&refs);
        if (!r) delete this;
        return (ULONG)r;
    }
    HRESULT STDMETHODCALLTYPE Read(LPCOLESTR name, VARIANT* vt, IErrorLog*) override {
        if (!vt || !name) return E_POINTER;
        if (wcscmp(name, L"DevicePath") != 0) return E_INVALIDARG;
        VariantInit(vt);
        vt->vt = VT_BSTR;
        vt->bstrVal = SysAllocString(path.c_str());
        return vt->bstrVal ? S_OK : E_OUTOFMEMORY;
    }
    HRESULT STDMETHODCALLTYPE Write(LPCOLESTR, VARIANT*) override { return E_NOTIMPL; }
};

// devPath arrives as the moniker display name ("@device:pnp:\\?\...");
// ksproxy wants the raw device interface path.
static IBaseFilter* createKsFilterForDevicePath(const std::wstring& devPath) {
    std::wstring p = devPath;
    static const wchar_t kPnp[] = L"@device:pnp:";
    if (p.compare(0, wcslen(kPnp), kPnp) == 0) p = p.substr(wcslen(kPnp));
    if (p.empty()) return nullptr;
    IPersistPropertyBag* ppb = nullptr;
    if (FAILED(CoCreateInstance(CLSID_KsProxyFilter, nullptr, CLSCTX_INPROC_SERVER,
            IID_IPersistPropertyBag, (void**)&ppb)) || !ppb)
        return nullptr;
    KsDevicePathBag* bag = new KsDevicePathBag(p);
    HRESULT hr = ppb->Load(bag, nullptr);
    bag->Release();
    IBaseFilter* f = nullptr;
    if (SUCCEEDED(hr) && FAILED(ppb->QueryInterface(IID_IBaseFilter, (void**)&f)))
        f = nullptr;
    ppb->Release();
    return f;
}

// Opens the named device (matched by unique device path, friendly-name
// fallback) and starts streaming RGB24 frames into g_dsRaw.
static bool startDsCapture(const std::wstring& devPath, const std::wstring& friendly) {
    stopDsCapture();
    if (!g_dsCsInit) { InitializeCriticalSection(&g_dsCs); g_dsCsInit = true; }
    IGraphBuilder* graph = nullptr;
    ICaptureGraphBuilder2* builder = nullptr;
    IMediaControl* control = nullptr;
    ISampleGrabber* grab = nullptr;
    IBaseFilter* src = nullptr;
    IBaseFilter* grabF = nullptr;
    IBaseFilter* nullF = nullptr;
    DsGrabCB* cb = nullptr;
    bool cbSet = false, ok = false;
    g_dsW = g_dsH = 0;
    HRESULT hr = CoCreateInstance(CLSID_FilterGraph, nullptr, CLSCTX_INPROC_SERVER,
        IID_IGraphBuilder, (void**)&graph);
    if (FAILED(hr) || !graph) goto done;
    hr = CoCreateInstance(CLSID_CaptureGraphBuilder2, nullptr, CLSCTX_INPROC_SERVER,
        IID_ICaptureGraphBuilder2, (void**)&builder);
    if (FAILED(hr) || !builder) goto done;
    builder->SetFiltergraph(graph);
    {
        // Resolve ONLY the device we were asked for. Enumerating the category
        // binds EVERY moniker to read its properties, so one wedged camera
        // stalled the opens of unrelated devices - and of devices that no
        // longer exist - inside devenum/mfksproxy, before the retry loop, the
        // MF attempt or the VFW fallback could run at all. The device path is
        // already known (it came from the dropdown fill), so build its moniker
        // directly and touch nothing else. Enumeration stays as the fallback
        // for the no-path case (legacy/VFW-style entries).
        // Moniker-free first - this is the call that blocks (see
        // createKsFilterForDevicePath). Only if it cannot build the filter does
        // the moniker path below run.
        if (!src && !devPath.empty()) {
            src = createKsFilterForDevicePath(devPath);
            if (src)
                actLog(L"camera: ksproxy filter created directly (moniker bind skipped)");
        }
        IMoniker* want = nullptr;
        if (!src && !devPath.empty()) {
            IBindCtx* ctx = nullptr;
            if (SUCCEEDED(CreateBindCtx(0, &ctx)) && ctx) {
                ULONG eaten = 0;
                // Already a display name ("@device:pnp:...") or a bare device
                // path that needs the PnP namespace prefix.
                std::wstring disp = (devPath[0] == L'@') ? devPath : (L"@device:pnp:" + devPath);
                MkParseDisplayName(ctx, disp.c_str(), &eaten, &want);
                ctx->Release();
            }
        }
        if (want) {
            want->BindToObject(nullptr, nullptr, IID_IBaseFilter, (void**)&src);
            want->Release();
        }
    }
    // Enumerate ONLY when nothing identifies the device (never as a fallback
    // after a named device failed to resolve: a stale path must fail fast so
    // the retries, the MF attempt and the VFW fallback actually run).
    if (!src && devPath.empty()) {
        ICreateDevEnum* devEnum = nullptr;
        IEnumMoniker* monEnum = nullptr;
        if (SUCCEEDED(CoCreateInstance(CLSID_SystemDeviceEnum, nullptr, CLSCTX_INPROC_SERVER,
                IID_ICreateDevEnum, (void**)&devEnum)) && devEnum) {
            if (SUCCEEDED(devEnum->CreateClassEnumerator(CLSID_VideoInputDeviceCategory, &monEnum, 0)) && monEnum) {
                IMoniker* mon = nullptr;
                while (!src && monEnum->Next(1, &mon, nullptr) == S_OK) {
                    IPropertyBag* bag = nullptr;
                    if (mon && SUCCEEDED(mon->BindToStorage(nullptr, nullptr,
                            IID_IPropertyBag, (void**)&bag)) && bag) {
                        VARIANT v{}; VariantInit(&v);
                        std::wstring path, name;
                        if (SUCCEEDED(bag->Read(L"DevicePath", &v, nullptr)) && v.vt == VT_BSTR && v.bstrVal)
                            path = v.bstrVal;
                        VariantClear(&v);
                        if (SUCCEEDED(bag->Read(L"FriendlyName", &v, nullptr)) && v.vt == VT_BSTR && v.bstrVal)
                            name = v.bstrVal;
                        VariantClear(&v);
                        if ((!devPath.empty() && path == devPath) || name == friendly)
                            mon->BindToObject(nullptr, nullptr, IID_IBaseFilter, (void**)&src);
                        bag->Release();
                    }
                    if (mon) { mon->Release(); mon = nullptr; }
                }
                monEnum->Release();
            }
            devEnum->Release();
        }
    }
    if (!src) goto done;
    graph->AddFilter(src, L"Camera");
    // Ask for 1280x720: the default pin format is often 640x480 (4:3), which
    // then gets stretched to 16:9 = permanently soft, squished video. Best
    // effort: failure keeps the driver default (validated after connect).
    {
        IAMStreamConfig* sc = nullptr;
        if (SUCCEEDED(builder->FindInterface(&PIN_CATEGORY_CAPTURE, &MEDIATYPE_Video,
                src, IID_IAMStreamConfig, (void**)&sc)) && sc) {
            int n = 0, sz = 0;
            if (SUCCEEDED(sc->GetNumberOfCapabilities(&n, &sz)) && n > 0 &&
                    sz == sizeof(VIDEO_STREAM_CONFIG_CAPS)) {
                int best = -1;
                long bestScore = LONG_MIN;
                const CamPreset& cp = camPreset();
                for (int i = 0; i < n; ++i) {
                    AM_MEDIA_TYPE* mt = nullptr;
                    VIDEO_STREAM_CONFIG_CAPS caps{};
                    long score = LONG_MIN;
                    if (SUCCEEDED(sc->GetStreamCaps(i, &mt, (BYTE*)&caps)) && mt) {
                        if (mt->majortype == MEDIATYPE_Video &&
                                mt->formattype == FORMAT_VideoInfo && mt->pbFormat) {
                            auto* vih = (VIDEOINFOHEADER*)mt->pbFormat;
                            int w = vih->bmiHeader.biWidth;
                            int h = vih->bmiHeader.biHeight < 0 ? -vih->bmiHeader.biHeight
                                                              : vih->bmiHeader.biHeight;
                            if (vih->bmiHeader.biCompression == BI_RGB && w > 0 && h > 0 &&
                                    w <= 1920 && h <= 1080) {
                                long diff = (long)w * h - (long)cp.w * cp.h;
                                if (diff < 0) diff = -diff;
                                score = -diff;
                                if (w == cp.w && h == cp.h) score += 1000000;
                                if (mt->subtype == MEDIASUBTYPE_RGB24) score += 100000;
                                else if (mt->subtype == MEDIASUBTYPE_RGB32) score += 50000;
                                // Among formats of the chosen size prefer the
                                // requested rate (a 60 fps pick should not
                                // silently land on the driver's 30 fps mode).
                                if (vih->AvgTimePerFrame > 0) {
                                    double fps = 10000000.0 / (double)vih->AvgTimePerFrame;
                                    long dfps = (long)(fps * 4.0) - (long)(cp.fps * 4);
                                    if (dfps < 0) dfps = -dfps;
                                    score -= dfps;
                                }
                            }
                        }
                        if (mt->cbFormat && mt->pbFormat) CoTaskMemFree(mt->pbFormat);
                        if (mt->pUnk) mt->pUnk->Release();
                        CoTaskMemFree(mt);
                    }
                    if (score > bestScore) { bestScore = score; best = i; }
                }
                if (best >= 0) {
                    AM_MEDIA_TYPE* mt = nullptr;
                    VIDEO_STREAM_CONFIG_CAPS caps{};
                    if (SUCCEEDED(sc->GetStreamCaps(best, &mt, (BYTE*)&caps)) && mt) {
                        sc->SetFormat(mt); // ignored on refusal
                        if (mt->cbFormat && mt->pbFormat) CoTaskMemFree(mt->pbFormat);
                        if (mt->pUnk) mt->pUnk->Release();
                        CoTaskMemFree(mt);
                    }
                }
            }
            sc->Release();
        }
    }
    hr = CoCreateInstance(CLSID_SampleGrabber, nullptr, CLSCTX_INPROC_SERVER,
        IID_IBaseFilter, (void**)&grabF);
    if (FAILED(hr) || !grabF) goto done;
    hr = grabF->QueryInterface(IID_ISampleGrabber, (void**)&grab);
    if (FAILED(hr) || !grab) goto done;
    {
        AM_MEDIA_TYPE mt{};
        mt.majortype = MEDIATYPE_Video;
        mt.subtype = MEDIASUBTYPE_RGB24;
        mt.formattype = FORMAT_VideoInfo;
        grab->SetMediaType(&mt);
    }
    graph->AddFilter(grabF, L"Grabber");
    hr = CoCreateInstance(CLSID_NullRenderer, nullptr, CLSCTX_INPROC_SERVER,
        IID_IBaseFilter, (void**)&nullF);
    if (FAILED(hr) || !nullF) goto done;
    graph->AddFilter(nullF, L"Null");
    // NULL category = first suitable video output pin (capture or preview).
    hr = builder->RenderStream(nullptr, &MEDIATYPE_Video, src, grabF, nullF);
    if (FAILED(hr)) goto done;
    {
        // Validate the ACTUAL negotiated format: cameras that cannot do
        // RGB24 get a converter inserted, but some settle on RGB32/YUY2.
        // Reading those bytes as RGB24 is exactly colorful static + banding.
        AM_MEDIA_TYPE mt{};
        bool fmtOk = false;
        if (SUCCEEDED(grab->GetConnectedMediaType(&mt))) {
            if (mt.majortype == MEDIATYPE_Video && mt.formattype == FORMAT_VideoInfo && mt.pbFormat) {
                auto* vih = (VIDEOINFOHEADER*)mt.pbFormat;
                int w = vih->bmiHeader.biWidth;
                int hh = vih->bmiHeader.biHeight;
                bool topDown = hh < 0;
                int h = topDown ? -hh : hh;
                int bpp = 0;
                if (mt.subtype == MEDIASUBTYPE_RGB24) bpp = 3;
                else if (mt.subtype == MEDIASUBTYPE_RGB32) bpp = 4;
                if (bpp && vih->bmiHeader.biCompression == BI_RGB &&
                        w > 0 && h > 0 && w <= 1920 && h <= 1080) {
                    g_dsW = w; g_dsH = h; g_dsBpp = bpp; g_dsTopDown = topDown;
                    const double fps = vih->AvgTimePerFrame > 0
                        ? 1e7 / (double)vih->AvgTimePerFrame : 0.0;
                    setCamFormat(w, h, fps);
                    g_camBackend = L"DirectShow";
                    fmtOk = true;
                }
            }
            if (mt.cbFormat && mt.pbFormat) CoTaskMemFree(mt.pbFormat);
            if (mt.pUnk) mt.pUnk->Release();
        }
        if (!fmtOk) { g_dsW = g_dsH = 0; goto done; }
    }
    if (g_dsW <= 0 || g_dsH <= 0 || g_dsW > 1920 || g_dsH > 1080) goto done;
    cb = new DsGrabCB();
    grab->SetBufferSamples(FALSE);
    grab->SetOneShot(FALSE);
    grab->SetCallback(cb, 1);
    cbSet = true;
    hr = graph->QueryInterface(IID_IMediaControl, (void**)&control);
    if (FAILED(hr) || !control) goto done;
    hr = control->Run();
    if (FAILED(hr)) goto done;
    g_dsGraph = graph; graph = nullptr;
    g_dsControl = control; control = nullptr;
    g_dsGrab = grab; grab = nullptr;
    cb->Release(); cb = nullptr; // graph keeps its own ref
    EnterCriticalSection(&g_dsCs);
    g_dsRaw.clear(); g_dsRunning = true;
    LeaveCriticalSection(&g_dsCs);
    ok = true;
done:
    if (builder) builder->Release();
    if (src) src->Release();
    if (grabF) grabF->Release();
    if (nullF) nullF->Release();
    if (!ok) {
        // A Run() that half-started can leave a sample in flight; let it unwind
        // before SetCallback(NULL, 1) releases the callback object.
        waitCallbacksDone(500);
        if (grab) { if (cbSet) grab->SetCallback(nullptr, 1); grab->Release(); }
        if (cb) cb->Release();
        if (control) control->Release();
        if (graph) graph->Release();
        g_dsW = g_dsH = 0;
    }
    return ok;
}

// Latest capture frame as top-down RGB (empty while stopped/failed).
// Covers both producers: DS graph RGB24 (bpp 3) and MF reader RGB32 (bpp 4).
static gtx::Image grabDsFrame() {
    gtx::Image o;
    if (!g_dsCsInit) return o;
    EnterCriticalSection(&g_dsCs);
    bool run = g_dsRunning;
    int w = g_dsW, h = g_dsH, bpp = g_dsBpp;
    bool topDown = g_dsTopDown;
    std::vector<uint8_t> raw;
    // Copy (never move): the last frame must persist so timer ticks that land
    // between camera frames re-show it instead of flashing the test pattern.
    if (run && !g_dsRaw.empty()) { raw = g_dsRaw; g_dsGrabSeq = g_dsSeq; }
    LeaveCriticalSection(&g_dsCs);
    if (raw.empty() || w <= 0 || h <= 0 || (bpp != 3 && bpp != 4)) return o;
    int stride = ((w * bpp * 8 + 31) / 32) * 4;
    if ((int)raw.size() < stride * h) return o;
    o.w = w; o.h = h; o.px.resize((size_t)w * h * 3);
    for (int y = 0; y < h; ++y) {
        int srcY = topDown ? y : (h - 1 - y);
        const uint8_t* row = raw.data() + (size_t)srcY * stride;
        for (int x = 0; x < w; ++x) {
            auto* d = o.at(x, y);
            d[0] = row[x * bpp + 2]; d[1] = row[x * bpp + 1]; d[2] = row[x * bpp + 0];
        }
    }
    return o;
}

// ---- MediaFoundation cameras (catches MF-only virtual cameras) ----
// MFStartup is reachable from the UI thread, the camera worker and the probe
// thread. As a plain bool two of them could both read "not started", both call
// MFStartup (refcount 2, never released) and one could read the flag while
// another wrote it. One mutex, one startup.
static std::mutex g_mfMu;
static bool g_mfStarted = false;
static bool ensureMfStarted() {
    std::lock_guard<std::mutex> lk(g_mfMu);
    if (g_mfStarted) return true;
    if (FAILED(MFStartup(MF_VERSION, MFSTARTUP_FULL))) return false;
    g_mfStarted = true;
    return true;
}
static std::vector<std::pair<std::wstring, std::wstring>> enumMediaFoundationCameras() {
    // (friendlyName, symbolicLink)
    std::vector<std::pair<std::wstring, std::wstring>> out;
    if (!ensureMfStarted()) return out;
    IMFAttributes* cfg = nullptr;
    if (FAILED(MFCreateAttributes(&cfg, 1)) || !cfg) return out;
    cfg->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
    IMFActivate** devs = nullptr; UINT32 n = 0;
    HRESULT hr = MFEnumDeviceSources(cfg, &devs, &n);
    cfg->Release();
    if (FAILED(hr) || !devs) return out;
    for (UINT32 i = 0; i < n; ++i) {
        wchar_t* nm = nullptr; UINT32 nl = 0;
        if (SUCCEEDED(devs[i]->GetAllocatedString(MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME, &nm, &nl)) && nm) {
            std::wstring name(nm);
            wchar_t* lk = nullptr; UINT32 ll = 0;
            std::wstring link;
            if (SUCCEEDED(devs[i]->GetAllocatedString(
                    MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK, &lk, &ll)) && lk) {
                link = lk;
                CoTaskMemFree(lk);
            }
            if (!name.empty()) out.emplace_back(name, link);
            CoTaskMemFree(nm);
        }
        devs[i]->Release();
    }
    CoTaskMemFree(devs);
    return out;
}

static std::wstring mfLinkFor(const std::wstring& friendly) {
    for (auto& d : g_mfDevs) if (d.first == friendly) return d.second;
    return L"";
}

// Async SourceReader callback: copies RGB32 frames, then re-arms the read.
class MfGrabCB : public IMFSourceReaderCallback {
    LONG m_ref = 1;
public:
    virtual ~MfGrabCB() {}
    STDMETHODIMP QueryInterface(REFIID iid, void** p) {
        if (!p) return E_POINTER;
        if (iid == IID_IUnknown || iid == IID_IMFSourceReaderCallback) {
            *p = static_cast<IMFSourceReaderCallback*>(this); AddRef(); return S_OK;
        }
        *p = nullptr; return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() { return InterlockedIncrement(&m_ref); }
    STDMETHODIMP_(ULONG) Release() {
        LONG n = InterlockedDecrement(&m_ref);
        if (!n) delete this;
        return n;
    }
    STDMETHODIMP OnReadSample(HRESULT hr, DWORD, DWORD, LONGLONG, IMFSample* s) {
        CbInflight guard; // the reader must not be released mid-callback
        if (!g_dsCsInit) return S_OK; // section already torn down at shutdown
        if (SUCCEEDED(hr) && s) {
            IMFMediaBuffer* buf = nullptr;
            if (SUCCEEDED(s->ConvertToContiguousBuffer(&buf)) && buf) {
                BYTE* p = nullptr; DWORD maxL = 0, curL = 0;
                if (SUCCEEDED(buf->Lock(&p, &maxL, &curL)) && p) {
                    EnterCriticalSection(&g_dsCs);
                    if (g_dsRunning && g_dsBpp == 4 && g_dsW > 0 && g_dsH > 0 &&
                            (int)curL >= g_dsW * g_dsH * 4) {
                        g_dsRaw.assign(p, p + (size_t)g_dsW * g_dsH * 4);
                        InterlockedIncrement(&g_dsSeq);
                    }
                    LeaveCriticalSection(&g_dsCs);
                    buf->Unlock();
                }
                buf->Release();
            }
        }
        EnterCriticalSection(&g_dsCs);
        IMFSourceReader* r = g_mfReader; if (r) r->AddRef();
        bool run = g_dsRunning;
        LeaveCriticalSection(&g_dsCs);
        if (r) {
            if (run) r->ReadSample(MF_SOURCE_READER_FIRST_VIDEO_STREAM,
                0, nullptr, nullptr, nullptr, nullptr);
            r->Release();
        }
        return S_OK;
    }
    STDMETHODIMP OnEvent(DWORD, IMFMediaEvent*) { return S_OK; }
    STDMETHODIMP OnFlush(DWORD) { return S_OK; }
};

// Opens the named MF-only device via SourceReader (async RGB32) after the
// DirectShow graph failed. Returns true once the first read is queued.
static bool startMfCapture(const std::wstring& mfLink, const std::wstring& friendly) {
    stopDsCapture();
    if (!g_dsCsInit) { InitializeCriticalSection(&g_dsCs); g_dsCsInit = true; }
    if (!ensureMfStarted()) return false;
    IMFAttributes* cfg = nullptr;
    if (FAILED(MFCreateAttributes(&cfg, 1)) || !cfg) return false;
    cfg->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
    IMFActivate** devs = nullptr; UINT32 n = 0;
    IMFMediaSource* source = nullptr;
    IMFSourceReader* reader = nullptr;
    MfGrabCB* cb = new MfGrabCB();
    bool ok = false;
    if (SUCCEEDED(MFEnumDeviceSources(cfg, &devs, &n)) && devs) {
        for (UINT32 i = 0; i < n && !source; ++i) {
            wchar_t* lk = nullptr; UINT32 ll = 0;
            wchar_t* nm = nullptr; UINT32 nl = 0;
            std::wstring link, name;
            if (SUCCEEDED(devs[i]->GetAllocatedString(
                    MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK, &lk, &ll)) && lk) {
                link = lk; CoTaskMemFree(lk);
            }
            if (SUCCEEDED(devs[i]->GetAllocatedString(
                    MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME, &nm, &nl)) && nm) {
                name = nm; CoTaskMemFree(nm);
            }
            if ((!mfLink.empty() && link == mfLink) || name == friendly)
                devs[i]->ActivateObject(IID_PPV_ARGS(&source));
        }
        for (UINT32 i = 0; i < n; ++i) devs[i]->Release();
        CoTaskMemFree(devs);
    }
    cfg->Release();
    if (source) {
        IMFAttributes* ra = nullptr;
        if (SUCCEEDED(MFCreateAttributes(&ra, 1)) && ra) {
            ra->SetUnknown(MF_SOURCE_READER_ASYNC_CALLBACK, cb);
            IMFMediaType* mt = nullptr;
            if (SUCCEEDED(MFCreateMediaType(&mt)) && mt) {
                mt->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
                mt->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
                const CamPreset& cp = camPreset();
                MFSetAttributeSize(mt, MF_MT_FRAME_SIZE, (UINT32)cp.w, (UINT32)cp.h);
                // Packed ratio (numerator << 32 | denominator): the plain
                // attribute form of MFSetAttributeRatio.
                mt->SetUINT64(MF_MT_FRAME_RATE, ((UINT64)cp.fps << 32) | 1);
                if (SUCCEEDED(MFCreateSourceReaderFromMediaSource(source, ra, &reader)) && reader) {
                    HRESULT setHr = reader->SetCurrentMediaType(
                        MF_SOURCE_READER_FIRST_VIDEO_STREAM, nullptr, mt);
                    if (FAILED(setHr)) { // rate refused: keep the size, let it pick fps
                        mt->DeleteItem(MF_MT_FRAME_RATE);
                        setHr = reader->SetCurrentMediaType(
                            MF_SOURCE_READER_FIRST_VIDEO_STREAM, nullptr, mt);
                    }
                    if (FAILED(setHr)) { // size refused too: let it pick everything
                        mt->DeleteItem(MF_MT_FRAME_SIZE);
                        setHr = reader->SetCurrentMediaType(
                            MF_SOURCE_READER_FIRST_VIDEO_STREAM, nullptr, mt);
                    }
                    if (SUCCEEDED(setHr)) {
                        IMFMediaType* cur = nullptr;
                        UINT32 w = 0, h = 0;
                        if (SUCCEEDED(reader->GetCurrentMediaType(
                                MF_SOURCE_READER_FIRST_VIDEO_STREAM, &cur)) && cur) {
                            MFGetAttributeSize(cur, MF_MT_FRAME_SIZE, &w, &h);
                            // Read the rate back too: the reader answers with
                            // whatever the driver actually granted.
                            UINT64 rate = 0;
                            double fps = 0.0;
                            if (SUCCEEDED(cur->GetUINT64(MF_MT_FRAME_RATE, &rate)) &&
                                    (DWORD)(rate & 0xffffffffu))
                                fps = (double)(rate >> 32) / (double)(DWORD)(rate & 0xffffffffu);
                            setCamFormat((int)w, (int)h, fps);
                            g_camBackend = L"MediaFoundation";
                            cur->Release();
                        }
                        if (w > 0 && h > 0 && w <= 1920 && h <= 1080) {
                            EnterCriticalSection(&g_dsCs);
                            g_dsW = (int)w; g_dsH = (int)h; g_dsBpp = 4;
                            g_dsTopDown = true; // MF RGB32 buffers are packed top-down
                            g_dsRaw.clear(); g_dsRunning = true;
                            g_mfReader = reader; reader = nullptr;
                            g_mfCB = cb; // keep our ref; released in stopDsCapture
                            LeaveCriticalSection(&g_dsCs);
                            if (SUCCEEDED(g_mfReader->ReadSample(
                                    MF_SOURCE_READER_FIRST_VIDEO_STREAM,
                                    0, nullptr, nullptr, nullptr, nullptr)))
                                ok = true;
                        }
                    }
                }
                mt->Release();
            }
            ra->Release();
        }
        source->Release();
    }
    if (reader) reader->Release();
    if (!ok) {
        // Not transferred to globals: drop our ref (attrs/reader already
        // released theirs). Transferred handles stay live for stopDsCapture.
        if (g_mfCB != cb) cb->Release();
        stopDsCapture();
    }
    return ok;
}

static std::wstring dsPathFor(const std::wstring& friendly) {
    for (auto& d : g_dsDevs) if (d.first == friendly) return d.second;
    return L"";
}
// The device identity behind a dropdown entry, preferring DirectShow (the list
// is DS-first). Both embed the instance id that changes on replug; VFW entries
// and the test pattern have neither and come back as kind 0.
static CamIdentity cameraIdentityFor(const std::wstring& friendly) {
    CamIdentity id;
    std::wstring p = dsPathFor(friendly);
    if (!p.empty()) { id.kind = 1; id.path = p; return id; }
    p = mfLinkFor(friendly);
    if (!p.empty()) { id.kind = 2; id.path = p; }
    return id;
}

static void dsShutdown() {
    // The camera worker owns the capture state while it is inside an open; if
    // it will not stop, the process is exiting anyway - leaking the sections
    // is the only safe option.
    if (!stopCameraWorker()) return;
    stopDsCapture();
    if (g_cap) { vfwStopStream(); capDriverDisconnect(g_cap); }
    // A VFW stream callback can still be unwinding after the driver let go;
    // deleting the sections out from under it is an access violation.
    waitCallbacksDone(2000);
    if (g_dsCsInit) { DeleteCriticalSection(&g_dsCs); g_dsCsInit = false; }
    if (g_camCsInit) { DeleteCriticalSection(&g_camCs); g_camCsInit = false; }
}

// ---- Cameras: every DirectShow video-input device + every VFW driver ----
// Broadcast lists real devices, so the dropdown enumerates the DirectShow
// capture category (USB webcams, OBS Virtual Camera, etc.) plus legacy
// VFW drivers, with the test-pattern fallback last.
// PnP instance ID behind a camera path, for both shapes we meet:
//   DirectShow moniker: "@device:pnp:\\?\usb#vid_...#{65e8773d-...}\global"
//   MF symbolic link:   "\\?\swd#vcamdevapi#...#{e5323777-...}\{...}"
// -> "usb\vid_...\6&...&0&0000" / "swd\vcamdevapi\...". Empty for a path that
// carries no PnP device (VFW entries, the test pattern).
static std::wstring deviceIdFromPath(const std::wstring& p) {
    const std::wstring pfx = L"@device:pnp:";
    std::wstring id = p;
    if (id.compare(0, pfx.size(), pfx) == 0) id.erase(0, pfx.size());
    if (id.rfind(L"\\\\?\\", 0) == 0) id.erase(0, 4);
    size_t cls = id.find(L"#{");
    if (cls != std::wstring::npos) id.erase(cls);
    for (auto& c : id) if (c == L'#') c = L'\\';
    return id;
}
// MinGW links no DEVPKEY_Device_* symbols (MSVC gets them from uuid.lib), so
// the two keys used here are spelled out from their documented GUIDs.
static const DEVPROPKEY kPkeyDevFriendlyName =
    { { 0xa45c254e, 0xdf1c, 0x4efd, { 0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0 } }, 14 };
static const DEVPROPKEY kPkeyDevDesc =
    { { 0xa45c254e, 0xdf1c, 0x4efd, { 0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0 } }, 2 };
// Friendly name straight from the PnP manager. Metadata only - it never
// activates the device, which is the difference between a microsecond lookup
// and a hang in devenum/ksproxy when the camera stack is wedged.
static std::wstring friendlyNameForInstance(const std::wstring& inst) {
    if (inst.empty()) return L"";
    DEVINST dev = 0;
    if (CM_Locate_DevNodeW(&dev, (DEVINSTID_W)inst.c_str(), CM_LOCATE_DEVNODE_NORMAL)
            != CR_SUCCESS)
        return L"";
    DEVPROPTYPE type = 0; wchar_t buf[512] = {}; ULONG size = sizeof(buf);
    if (CM_Get_DevNode_PropertyW(dev, &kPkeyDevFriendlyName, &type,
            (PBYTE)buf, &size, 0) == CR_SUCCESS && type == DEVPROP_TYPE_STRING)
        return buf;
    size = sizeof(buf);
    if (CM_Get_DevNode_PropertyW(dev, &kPkeyDevDesc, &type,
            (PBYTE)buf, &size, 0) == CR_SUCCESS && type == DEVPROP_TYPE_STRING)
        return buf;
    return L"";
}
static std::vector<std::pair<std::wstring, std::wstring>> enumDirectShowCamerasDevenum() {
    std::vector<std::pair<std::wstring, std::wstring>> out; // (friendlyName, devicePath)
    ICreateDevEnum* devEnum = nullptr;
    if (FAILED(CoCreateInstance(CLSID_SystemDeviceEnum, nullptr, CLSCTX_INPROC_SERVER,
            IID_ICreateDevEnum, (void**)&devEnum)) || !devEnum)
        return out;
    IEnumMoniker* monEnum = nullptr;
    if (SUCCEEDED(devEnum->CreateClassEnumerator(CLSID_VideoInputDeviceCategory, &monEnum, 0)) && monEnum) {
        IMoniker* mon = nullptr;
        while (monEnum->Next(1, &mon, nullptr) == S_OK) {
            if (mon) {
                std::wstring dispName;
                LPOLESTR dn = nullptr;
                if (SUCCEEDED(mon->GetDisplayName(nullptr, nullptr, &dn)) && dn) {
                    dispName = dn;
                    CoTaskMemFree(dn);
                }
                // Name and identity come from PnP metadata, NEVER from binding
                // the moniker: BindToStorage/BindToObject ACTIVATE the device,
                // and with a wedged camera stack or a camera mid-replug that
                // call blocks the UI thread for good - so the rescan that was
                // supposed to notice the replug hung instead. The display name
                // ("@device:pnp:...") still identifies the device and is what
                // an open resolves later with MkParseDisplayName.
                std::wstring inst = deviceIdFromPath(dispName);
                std::wstring name = friendlyNameForInstance(inst);
                if (!name.empty()) out.emplace_back(name, dispName.empty() ? inst : dispName);
                mon->Release(); mon = nullptr;
            }
        }
        monEnum->Release();
    }
    devEnum->Release();
    return out;
}
// ---- Fast camera enumeration: the PnP interface list, not devenum ----
// ICreateDevEnum::CreateClassEnumerator on the video-input category is the call
// that stalls in this process: once the app's own capture filter holds the
// camera, the in-proc enumeration waits for it and the 2500 ms deadline fires
// on every rescan, so the dropdown kept an old list and a replugged camera
// could never appear. devenum builds that list by walking the KS video-camera
// device interfaces anyway, and those are plain PnP registry data - reading
// them directly costs 0 ms and never touches the driver (measured with
// ds_enum_fast.exe: PnP 0 ms, devenum 125 ms cold / blocked in-process).
//
// The DirectShow device path is reconstructed from the interface path exactly
// as devenum composes it: moniker type prefix + device interface path with the
// category CLSID + the "global" instance name. ds_enum_fast.exe verifies every
// reconstructed path parses with MkParseDisplayName.
static const GUID kGuidKsVideoCameraInterface =
    {0xe5323777, 0xf976, 0x4f5b, {0x9b, 0x55, 0xb9, 0x46, 0x99, 0xc4, 0x6e, 0x44}};
static std::vector<std::wstring> ksVideoCameraInterfacePaths() {
    std::vector<std::wstring> out;
    ULONG len = 0;
    if (CM_Get_Device_Interface_List_SizeW(&len, (LPGUID)&kGuidKsVideoCameraInterface,
            nullptr, CM_GET_DEVICE_INTERFACE_LIST_PRESENT) != CR_SUCCESS || len == 0)
        return out;
    std::vector<wchar_t> buf(len + 2);
    if (CM_Get_Device_Interface_ListW((LPGUID)&kGuidKsVideoCameraInterface, nullptr,
            buf.data(), (ULONG)buf.size(), CM_GET_DEVICE_INTERFACE_LIST_PRESENT) != CR_SUCCESS)
        return out;
    for (const wchar_t* p = buf.data(); *p; p += wcslen(p) + 1) out.emplace_back(p);
    return out;
}
// "\\?\usb#vid_...#{e5323777-...}" -> "@device:pnp:\\?\usb#vid_...#{65e8773d-...}\global"
static std::wstring dsMonikerPathFromInterface(const std::wstring& iface) {
    std::wstring p = iface;
    size_t cls = p.rfind(L"#{");
    if (cls != std::wstring::npos) p.erase(cls);
    return L"@device:pnp:" + p + L"#{65e8773d-8f56-11d0-a3b9-00a0c9223196}\\global";
}
struct CamEnumResult {
    std::vector<std::pair<std::wstring, std::wstring>> ds; // (name, DirectShow device path)
    std::vector<std::pair<std::wstring, std::wstring>> mf; // (name, KS interface path)
};
// One pass over the present KS video interfaces fills BOTH lists: the KS
// interface path is also MediaFoundation's symbolic link, so MF is derived
// instead of asking MFEnumDeviceSources, which activates every camera (the
// second way enumeration used to stall while the app held the device).
static CamEnumResult enumCamerasFromPnp() {
    CamEnumResult r;
    for (auto& iface : ksVideoCameraInterfacePaths()) {
        std::wstring name = friendlyNameForInstance(deviceIdFromPath(iface));
        // No PnP name: one of devenum's name-less software entries (a filter
        // registered without a device node). Those are not real cameras here.
        if (name.empty()) continue;
        r.ds.emplace_back(name, dsMonikerPathFromInterface(iface));
        r.mf.emplace_back(name, iface);
    }
    return r;
}
// VFW driver index behind a dropdown entry ("VFW Camera #N - ..."), or -1.
static int vfwIndexOf(const std::wstring& t) {
    const wchar_t* pfx = L"VFW Camera #";
    size_t n = wcslen(pfx);
    if (t.compare(0, n, pfx) != 0 || t.size() <= n) return -1;
    if (t[n] < L'0' || t[n] > L'9') return -1;
    return (int)wcstol(t.c_str() + n, nullptr, 10);
}
// Is this dropdown entry a VfW driver rather than a named camera?
// VfW publishes one generic wrapper for every camera, so its driver text
// identifies no device and is localized besides. The "VFW Camera #N" index the
// entry was built with is the only stable thing about it, so decide from that
// and never from the text.
static bool isVfwEntry(const std::wstring& e) { return vfwIndexOf(e) >= 0; }
// Persisted device picks (loaded before the window exists, applied after
// each fill; unknown names fall back to index 0). Declared early so the
// camera/audio fills can reference them.
static std::wstring g_micSave, g_spkSave, g_camSave;
static std::wstring ciLower(std::wstring s) {
    for (auto& c : s) if (c >= L'A' && c <= L'Z') c = (wchar_t)(c + 32);
    return s;
}
// This app's own output cameras are not inputs: picking one would feed the
// processed frame back into itself (black preview, or a feedback loop). Both
// of them enumerate as ordinary capture devices, so filter them by name.
static bool isOwnCameraName(const std::wstring& n) {
    return ciLower(n).rfind(ciLower(vcam_shm::kCameraName), 0) == 0;
}
// Windows' own virtual camera is a PnP SOFTWARE DEVICE, not a camera driver: it
// lives at SWD\VCAMDEVAPI\<id> and its hardware ID list is VCAMDEVAPI\VCAMERA.
// That ID ships with the OS image, so it reads the same on a localized Windows -
// unlike the display name (localized) and unlike the swd#vcamdevapi path prefix
// (the framework's enumeration bus, shared by every virtual camera Windows
// hosts, third-party ones included, and those ARE legitimate inputs here).
// Identified by hardware ID, never by name. Key 3 is DEVPKEY_Device_HardwareIds
// (verified against the live device tree: 2=DeviceDesc, 3=HardwareIds,
// 4=CompatibleIds, 6=Service, 9=Class, 13=Manufacturer, 14=FriendlyName).
static const DEVPROPKEY kPkeyDevHardwareIds =
    { { 0xa45c254e, 0xdf1c, 0x4efd, { 0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0 } }, 3 };
static bool isPlatformVirtualCameraNode(const std::wstring& inst) {
    if (inst.empty()) return false;
    DEVINST dev = 0;
    if (CM_Locate_DevNodeW(&dev, (DEVINSTID_W)inst.c_str(), CM_LOCATE_DEVNODE_NORMAL)
            != CR_SUCCESS)
        return false;
    DEVPROPTYPE type = 0; wchar_t ids[512] = {}; ULONG size = sizeof(ids);
    if (CM_Get_DevNode_PropertyW(dev, &kPkeyDevHardwareIds, &type,
            (PBYTE)ids, &size, 0) != CR_SUCCESS || type != DEVPROP_TYPE_STRING_LIST)
        return false;
    // REG_MULTI_SZ: one hardware ID per NUL-terminated string.
    for (const wchar_t* p = ids; *p; p += wcslen(p) + 1)
        if (ciLower(p) == L"vcamdevapi\\vcamera") return true;
    return false;
}
// Anything that must never appear as an INPUT: this app's own output cameras and
// Windows' own virtual camera. Ordered before the real webcam, both of them
// would otherwise be handed back as "the default camera".
static bool isExcludedCameraInput(const std::wstring& name, const std::wstring& path) {
    if (isOwnCameraName(name)) return true;
    return isPlatformVirtualCameraNode(deviceIdFromPath(path));
}
static bool comboHas(HWND b, const std::wstring& t) {
    if (GoldCombo* c = findCombo(b))
        for (auto& e : c->items) if (e == t) return true;
    return false;
}
// Build the list: DirectShow devices first (that is the order Windows uses for
// the default camera), then MediaFoundation-only ones, then VFW, then the
// pattern. Selecting index 0 therefore lands on the default webcam rather than
// on whichever virtual camera happened to enumerate first.
// Enumerate cameras with a DEADLINE, off the calling (UI) thread. A webcam that
// is mid-replug makes devenum/ksproxy block - measured here at ~3 minutes -
// and a frozen window is far worse than a list that refreshes a moment later.
// On timeout the caller keeps the previous list and the probe thread is left to
// finish by itself: it only ever writes into its own buffer.
// One probe at a time. A blocked enumeration can stay blocked for minutes and
// device-change bursts arrive every few seconds, so without this guard each
// burst would leave another blocked thread behind. The flag is owned by the
// probe itself, so it stays set for as long as an abandoned thread keeps
// running and is released when that thread finally returns.
static std::atomic<bool> g_camProbeBusy(false);
// Why the list was not refreshed (UI thread only; empty after a good refresh).
static std::wstring g_camListKeptWhy;
static bool enumCamerasBounded(std::vector<std::pair<std::wstring, std::wstring>>& dsOut,
                               std::vector<std::pair<std::wstring, std::wstring>>& mfOut,
                               DWORD timeoutMs) {
    typedef std::vector<std::pair<std::wstring, std::wstring>> DevList;
    struct Buf { DevList ds, mf; DWORD dsMs = 0, mfMs = 0; };
    bool free = false;
    if (!g_camProbeBusy.compare_exchange_strong(free, true)) {
        g_camListKeptWhy = L"from an earlier rescan is still running";
        return false;
    }
    auto buf = std::make_shared<Buf>();
    auto done = std::make_shared<std::atomic<bool>>(false);
    std::thread th;
    try {
        th = std::thread([buf, done] {
            CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            DWORD t = GetTickCount();
            CamEnumResult r = enumCamerasFromPnp();
            buf->dsMs = GetTickCount() - t;
            if (r.ds.empty()) {
                // Nothing in the PnP list: no real camera device node exists, so
                // fall back to the full devenum + MediaFoundation sweep (that
                // covers filter-only software cameras). Both are the slow calls
                // this path exists to avoid, which is why they are the fallback.
                t = GetTickCount();
                r.ds = enumDirectShowCamerasDevenum();
                buf->dsMs = GetTickCount() - t;
                t = GetTickCount();
                r.mf = enumMediaFoundationCameras();
                buf->mfMs = GetTickCount() - t;
            }
            buf->ds = std::move(r.ds);
            buf->mf = std::move(r.mf);
            CoUninitialize();
            // Released BEFORE "done": a waiter that sees done also sees this.
            g_camProbeBusy.store(false);
            *done = true;
        });
    } catch (const std::exception&) {
        g_camProbeBusy.store(false);
        g_camListKeptWhy = L"thread could not be started";
        return false;
    }
    DWORD start = GetTickCount();
    while (!*done && GetTickCount() - start < timeoutMs) Sleep(20);
    if (!*done) {
        actLog(L"camera enum: still blocked after %lums - keeping the previous list",
            GetTickCount() - start);
        g_camListKeptWhy = L"is still blocked";
        th.detach();
        return false;
    }
    th.join();
    dsOut = std::move(buf->ds);
    mfOut = std::move(buf->mf);
    g_dsEnumMs = buf->dsMs;
    g_mfEnumMs = buf->mfMs;
    return true;
}
static void fillCameraDevs(bool restoreSaved = true) {
    g_camListKeptWhy.clear(); // cleared for every attempt, set by enumCamerasBounded
    {
        std::vector<std::pair<std::wstring, std::wstring>> ds, mf;
        if (enumCamerasBounded(ds, mf, 2500)) {
            g_dsDevs.swap(ds);
            g_mfDevs.swap(mf);
        }
    }
    for (auto& d : g_dsDevs) {
        if (isExcludedCameraInput(d.first, d.second)) {
            actLog(L"  cam ds: %ls | skipped (%ls)", d.first.c_str(),
                isOwnCameraName(d.first) ? L"this app's own output camera"
                                         : L"Windows' own virtual-camera node");
            continue;
        }
        actLog(L"  cam ds: %ls | %ls", d.first.c_str(),
            d.second.empty() ? L"(no moniker name)" : d.second.c_str());
        addUniqueDev(g_camSrc, d.first);
    }
    for (auto& d : g_mfDevs) {
        if (isExcludedCameraInput(d.first, d.second)) {
            actLog(L"  cam mf: %ls | skipped (%ls)", d.first.c_str(),
                isOwnCameraName(d.first) ? L"this app's own output camera"
                                         : L"Windows' own virtual-camera node");
            continue;
        }
        addUniqueDev(g_camSrc, d.first);
    }
    g_vfwEntryText.clear();
    for (int i = 0; i < 10; ++i) {
        wchar_t name[128] = {}, ver[128] = {};
        if (capGetDriverDescription(i, name, 128, ver, 128)) {
            std::wstring e = L"VFW Camera #" + std::to_wstring(i) + L" - " + name;
            goldComboAdd(g_camSrc, e.c_str());
            g_vfwEntryText.emplace_back(i, e);
        }
    }
    goldComboAdd(g_camSrc, L"Test pattern");
    goldComboSetSel(g_camSrc, 0);
    if (restoreSaved && !g_camSave.empty()) {
        if (comboHas(g_camSrc, g_camSave)) {
            goldComboSelectText(g_camSrc, g_camSave);
        } else {
            // Never adopt a different camera silently: say which one is used.
            actLog(L"saved camera \"%ls\" is not present - using \"%ls\"",
                g_camSave.c_str(), goldComboTextW(g_camSrc).c_str());
        }
    }
    // A restored pick can be VfW's generic wrapper rather than a camera. That
    // entry names no device - VfW maps it to whichever KS video device answers
    // first - so keeping it selected hides the real camera and, on a machine
    // with a failing capture stack, quietly opens something else entirely.
    // When a named camera is listed, use that instead and say so.
    {
        std::wstring sel = goldComboTextW(g_camSrc);
        if (isVfwEntry(sel)) {
            if (GoldCombo* c = findCombo(g_camSrc)) {
                for (auto& e : c->items) {
                    if (e == L"Test pattern" || isVfwEntry(e)) continue;
                    goldComboSelectText(g_camSrc, e);
                    actLog(L"camera \"%ls\" is VfW's generic wrapper, not a device "
                           L"- using \"%ls\" instead", sel.c_str(), e.c_str());
                    break;
                }
            }
        }
    }
}
// First listed entry that is a real camera (not the placeholder), or empty.
static std::wstring firstRealCamera() {
    if (GoldCombo* c = findCombo(g_camSrc))
        for (auto& e : c->items) if (e != L"Test pattern") return e;
    return L"";
}
// Re-enumerate after a device change or a repair, keeping intent: the camera
// the user picked if it is still listed, else what was on screen, else the
// first real camera. Whatever replaced the old selection is reopened, so a
// camera that comes back is used again instead of leaving a placeholder up.
static void refreshCameraDevs() {
    if (!g_camSrc) return;
    std::wstring cur = goldComboTextW(g_camSrc);
    goldComboClear(g_camSrc);
    fillCameraDevs(false);          // the selection is resolved here
    bool gone = !cur.empty() && !comboHas(g_camSrc, cur);
    std::wstring want;
    // A VfW entry names no device (VfW maps it to whichever KS device answers
    // first), so it is never the intent while a named camera is listed. When
    // the camera was away at startup the app had to adopt that wrapper; if it
    // stayed the intent, the camera coming back only refreshed the list and
    // left the wrapper on screen. Prefer the camera that was saved before the
    // wrapper took over, else the first named one.
    std::wstring desired = g_camDesired;
    if (isVfwEntry(desired))
        desired = (comboHas(g_camSrc, g_camSave) && !isVfwEntry(g_camSave)) ? g_camSave : L"";
    if (!desired.empty() && comboHas(g_camSrc, desired)) want = desired;
    else if (!gone && !isVfwEntry(cur)) want = cur; // still listed: do not disturb the view
    else want = firstRealCamera();
    if (!want.empty()) goldComboSelectText(g_camSrc, want);
    want = goldComboTextW(g_camSrc);
    GoldCombo* c = findCombo(g_camSrc);
    // A kept list must say so: reporting a "refresh" with the timings of an
    // older successful probe would hide exactly the case that matters (the
    // device never got re-enumerated, so no identity change could be seen).
    if (g_camListKeptWhy.empty()) {
        actLog(L"camera list refreshed: %d entries, was \"%ls\", now \"%ls\"%ls (ds %lums, mf %lums)",
            c ? (int)c->items.size() : 0, cur.c_str(), want.c_str(),
            gone ? L" (selected camera is gone)" : L"", g_dsEnumMs, g_mfEnumMs);
    } else {
        actLog(L"camera list kept: %d entries, was \"%ls\", now \"%ls\"%ls - the probe %ls",
            c ? (int)c->items.size() : 0, cur.c_str(), want.c_str(),
            gone ? L" (selected camera is gone)" : L"", g_camListKeptWhy.c_str());
    }
    // Same friendly name, new instance path: unplugged and plugged back in, so
    // the capture object behind it is dead even though "gone" is false.
    CamIdentity id = cameraIdentityFor(want);
    bool reenumerated = !gone && id.kind != 0 && id.kind == g_camOpenId.kind &&
        !g_camOpenId.path.empty() && id.path != g_camOpenId.path;
    // The selection itself moved (off a VfW wrapper onto the named camera that
    // just came back): that is a real switch even though nothing was removed.
    bool switched = !want.empty() && want != cur;
    if (!gone && !reenumerated && !switched) return; // nothing moved: stream left alone
    if (gone) {
        // The dropdown now names a device other than the one that was
        // streaming: say so and reopen it, so the label and the picture cannot
        // disagree. The removed camera stays the user's intent (userIntent
        // false) and is restored if it comes back.
        setStatus(true, L"\"" + cur + L"\" was removed - switching to \"" + want + L"\"");
    } else if (switched) {
        actLog(L"camera list: \"%ls\" is available again - using it", want.c_str());
        setStatus(true, L"Camera \"" + want + L"\" is back - switching to it");
    } else {
        actLog(L"camera \"%ls\" re-enumerated (new instance path) - reopening", want.c_str());
        setStatus(true, L"\"" + want + L"\" was re-enumerated - reopening");
    }
    requestCameraOpen(want, !gone);
}
// A camera a driver just let go of is not instantly available again: the
// kernel can still hold the device for a moment, so the first open fails as
// "in use" and the switch lands on a black preview / "could not open". Retry
// briefly instead of failing on the first refusal (bounded, so a genuinely
// dead device still reports quickly).
static bool openCaptureRetry(const std::wstring& t, int attempts, int gapMs) {
    for (int i = 1; ; ++i) {
        // DirectShow refuses fast when the device is still held, so retrying it
        // is what the gap is for. MediaFoundation activation BLOCKS instead
        // (mfksproxy waits on the KS proxy while the device is busy), so it is
        // tried on the first and last attempt only: an MF-only camera that is
        // a moment late gets a second chance, while the worst case is still a
        // single blocking call - a blocked call never reaches a later attempt.
        if (startDsCapture(dsPathFor(t), t)) return true;
        if (i >= attempts) break;
        Sleep(gapMs);
    }
    // MediaFoundation only after the DirectShow retries: MF activation BLOCKS
    // while the device is still held, so calling it on the first refusal ate
    // the remaining attempts and wedged the only camera worker.
    return startMfCapture(mfLinkFor(t), t);
}
// Dropdown text for a VFW driver index (the truth when the fallback opens it).
static std::wstring vfwEntryFor(int idx) {
    for (auto& e : g_vfwEntryText) if (e.first == idx) return e.second;
    return L"";
}
// Driver description behind a VFW index (empty when there is none).
static std::wstring vfwDriverName(int idx) {
    for (auto& e : g_vfwEntryText) {
        if (e.first != idx) continue;
        size_t dash = e.second.find(L" - ");
        return dash == std::wstring::npos ? e.second : e.second.substr(dash + 3);
    }
    return L"";
}
// The VFW driver that IS this dropdown entry, or -1: either the entry already
// names a VFW index, or its friendly name equals the driver's. Used instead of
// blindly opening driver 0, which showed a different camera than the one the
// dropdown claimed.
static int vfwIndexForName(const std::wstring& t) {
    int v = vfwIndexOf(t);
    if (v >= 0) return v;
    std::wstring want = ciLower(t);
    if (want.empty()) return -1;
    for (auto& e : g_vfwEntryText)
        if (ciLower(vfwDriverName(e.first)) == want) return e.first;
    for (auto& e : g_vfwEntryText) {
        std::wstring n = ciLower(vfwDriverName(e.first));
        if (n.size() < 6) continue;        // "Camera" must not match everything
        if (n.find(want) != std::wstring::npos || want.find(n) != std::wstring::npos)
            return e.first;
    }
    return -1;
}
static bool vfwConnectRetry(int idx, int attempts, int gapMs) {
    for (int i = 1; ; ++i) {
        if (g_cap && capDriverConnect(g_cap, idx)) return true;
        if (i >= attempts) return false;
        Sleep(gapMs);
    }
}
// Opens the named camera entry: VFW drivers reconnect the VFW capture,
// DirectShow devices render through the capture graph, Test pattern stops all.
// Always called from the worker thread created by startCameraOpenAsync(): it
// touches only camera state (serialized by g_camCs/g_dsCs) plus the status
// line, which Windows accepts from any thread.
static void openCameraSource(const std::wstring& t) {
    if (t.empty() || t == L"Test pattern") {
        stopDsCapture();
        g_openSource = t; // nothing streams; the pattern is what the preview shows
        setStatus(true, L"Test pattern selected");
        return;
    }
    int vfw = vfwIndexOf(t);
    if (vfw >= 0) {
        stopDsCapture();
        if (g_cap) {
            vfwStopStream(); // also drops the cached format + raw frame
            capDriverDisconnect(g_cap);
            if (vfwConnectRetry(vfw, 3, 200)) {
                vfwStartStream();
                // Short label: the full driver string overflows the status bar.
                g_openSource = t;
                setStatus(true, camStatusText(L"VFW Camera #" + std::to_wstring(vfw)));
            } else {
                g_openSource.clear();
                setStatus(false, L"Could not open " + t);
            }
        } else {
            g_openSource.clear();
            setStatus(false, L"Could not open " + t);
        }
        return;
    }
    // Preflight is ADVICE, not a veto. It used to skip the open entirely when
    // Frame Server could not start, on the theory that MF/KS activation then
    // waits forever - but that made a working capture path unreachable: on this
    // machine ks_pin_probe opens this camera's capture pin through ksproxy in
    // ~0 ms with 36 media types while Frame Server is dead, because in-process
    // pin creation never asks Frame Server for anything. So record the verdict
    // ("Retry" and the stuck-worker replacement still use it) and TRY anyway;
    // only a failed open reports the service problem.
    DWORD preErr = 0;
    bool stackDead = camPreflightBlocks(&preErr);
    if (stackDead) {
        wchar_t code[16] = {};
        swprintf(code, 16, L"0x%08lX", (unsigned long)preErr);
        actLog(L"camera preflight: Windows Camera Frame Server cannot start (%ls) - "
               L"trying %ls anyway (in-process pin creation does not need it)",
               code, t.c_str());
    }
    // Listed device: DirectShow graph first, MediaFoundation reader next
    // (VFW and DS cannot share one physical camera, so VFW disconnects first).
    if (g_cap) { vfwStopStream(); capDriverDisconnect(g_cap); }
    g_openSource.clear(); // torn down: nothing is live until one of these works
    if (openCaptureRetry(t, 3, 150)) {
        g_openSource = t;
        setStatus(true, camStatusText(t));
    } else {
        // VFW fallback, but only for a driver that names the SAME device (a
        // USB webcam publishes both a DirectShow and a VFW entry under one
        // name). Driver 0 stood in for "some camera" and is exactly how the
        // preview ended up showing a device the dropdown never named.
        int idx = vfwIndexForName(t);
        if (idx >= 0 && vfwConnectRetry(idx, 3, 200)) {
            vfwStartStream();
            g_openSource = vfwEntryFor(idx);
            bool sameDevice = ciLower(vfwDriverName(idx)) == ciLower(t);
            if (sameDevice) setStatus(true, camStatusText(g_openSource));
            else setStatus(false, L"Could not open " + t +
                (g_openSource.empty() ? L"" : L" - showing " + g_openSource));
        } else {
            // Only name the service when the probe actually saw it dead: an
            // ordinary busy/missing camera must not be blamed on Frame Server.
            std::wstring why = L"Could not open " + t;
            if (stackDead) {
                wchar_t code[16] = {};
                swprintf(code, 16, L"0x%08lX", (unsigned long)preErr);
                why += std::wstring(L" - camera service can't start (") + code +
                       L"); press Retry camera";
            }
            setStatus(false, why);
        }
    }
}

static std::wstring prefsPath() {
    wchar_t app[MAX_PATH] = {};
    if (SUCCEEDED(SHGetFolderPath(nullptr, CSIDL_APPDATA, nullptr, 0, app)))
        return std::wstring(app) + L"\\GTXBroadcast\\settings.bin";
    return L"";
}
// Last-action trail (%APPDATA%\GTXBroadcast\action.log): one line per
// user-visible action plus a ~10s heartbeat, flushed on every write. If the
// process ever vanishes again, the tail shows exactly what it was doing.
static std::wstring actLogPath() {
    std::wstring p = prefsPath();
    if (p.empty()) return L"";
    size_t bs = p.find_last_of(L'\\');
    if (bs == std::wstring::npos) return L"action.log";
    return p.substr(0, bs) + L"\\action.log";
}
// Both logs share the discipline: rotate at 98 KB or 7 days so a bug report
// never pastes a week-old session as "current" behaviour. `keep` generations
// survive: the previous run is always .bak, older ones are .2, .3 ... A single
// .bak was too little - a busy startup can roll a 96 KB log more than once in
// a day, and the run that actually disappeared was then overwritten.
static std::wstring logGenName(const std::wstring& lp, int gen) {
    if (gen <= 1) return lp + L".bak";
    return lp + L"." + std::to_wstring(gen);
}
static void rotateLogIfStale(const std::wstring& lp, int keep = 1) {
    HANDLE fh = CreateFile(lp.c_str(), GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (fh == INVALID_HANDLE_VALUE) return;
    LARGE_INTEGER sz{}; GetFileSizeEx(fh, &sz);
    FILETIME wt{}; GetFileTime(fh, nullptr, nullptr, &wt);
    CloseHandle(fh);
    bool tooBig = sz.QuadPart > 98304;
    bool tooOld = false;
    if (wt.dwLowDateTime || wt.dwHighDateTime) {
        FILETIME nowFt{}; GetSystemTimeAsFileTime(&nowFt);
        ULARGE_INTEGER nowU{}, wtU{};
        nowU.LowPart = nowFt.dwLowDateTime; nowU.HighPart = nowFt.dwHighDateTime;
        wtU.LowPart = wt.dwLowDateTime; wtU.HighPart = wt.dwHighDateTime;
        const ULONGLONG kSevenDays = 7ULL * 24 * 3600 * 10000000ULL;
        if (nowU.QuadPart > wtU.QuadPart &&
            nowU.QuadPart - wtU.QuadPart > kSevenDays) tooOld = true;
    }
    if (tooBig || tooOld) {
        if (keep < 1) keep = 1;
        DeleteFile(logGenName(lp, keep).c_str()); // oldest goes
        for (int i = keep - 1; i >= 1; --i)
            MoveFileEx(logGenName(lp, i).c_str(), logGenName(lp, i + 1).c_str(),
                MOVEFILE_REPLACE_EXISTING);
        MoveFile(lp.c_str(), logGenName(lp, 1).c_str());
    }
}
static void actLog(const wchar_t* fmt, ...) {
    if (!fmt) return;
    // Serialized: the camera worker logs too, and two writers appending to a
    // file that is also opened for the size/rotation check dropped lines
    // (a whole "camera open begin" vanished during a busy startup).
    static std::mutex logMu;
    std::lock_guard<std::mutex> logLk(logMu);
    std::wstring lp = actLogPath();
    if (lp.empty()) return;
    rotateLogIfStale(lp, 3); // current + .bak + .2 + .3 (3 older runs)
    wchar_t msg[512] = {};
    va_list ap; va_start(ap, fmt);
    _vsnwprintf_s(msg, _countof(msg), _TRUNCATE, fmt, ap);
    va_end(ap);
    SYSTEMTIME st{}; GetLocalTime(&st);
    wchar_t line[640] = {};
    swprintf(line, 640, L"%02d/%02d %02d:%02d:%02d %ls\r\n",
        st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, msg);
    char utf8[2560] = {};
    int n = WideCharToMultiByte(CP_UTF8, 0, line, -1, utf8, (int)sizeof utf8 - 1,
        nullptr, nullptr);
    if (n <= 0) return;
    FILE* f = nullptr;
    _wfopen_s(&f, lp.c_str(), L"ab");
    if (f) { fwrite(utf8, 1, (size_t)(n - 1), f); fclose(f); }
}
// ---- "The previous run did not finish" marker ----
// Strengthens the log's weakest point: a process that is killed, ended by a
// Windows shutdown or lost to a power cut writes nothing, so the trail just
// stops and the next start cannot tell that from a crash. A tiny marker file is
// written once the app really owns the session and removed only by WM_DESTROY
// (the one path that logs "exit"); whatever is left at the next start names the
// run that never finished.
static std::wstring runMarkerPath() {
    std::wstring p = prefsPath();
    if (p.empty()) return L"";
    size_t bs = p.find_last_of(L'\\');
    if (bs == std::wstring::npos) return L"run.marker";
    return p.substr(0, bs) + L"\\run.marker";
}
static void writeRunMarker() {
    std::wstring p = runMarkerPath();
    if (p.empty()) return;
    SYSTEMTIME st{}; GetLocalTime(&st);
    wchar_t line[96] = {};
    swprintf(line, 96, L"started %02d/%02d %02d:%02d:%02d pid=%lu",
        st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond,
        (unsigned long)GetCurrentProcessId());
    char utf8[192] = {};
    int n = WideCharToMultiByte(CP_UTF8, 0, line, -1, utf8,
        (int)sizeof utf8 - 1, nullptr, nullptr);
    FILE* f = nullptr;
    _wfopen_s(&f, p.c_str(), L"wb");
    if (f) { if (n > 0) fwrite(utf8, 1, (size_t)(n - 1), f); fclose(f); }
}
static void clearRunMarker() {
    std::wstring p = runMarkerPath();
    if (!p.empty()) DeleteFile(p.c_str());
}
// Called once, after the single-instance gate has been passed: with multiple
// instances allowed the marker can belong to a copy that is still running, and
// reporting it would be a lie. Logs a leftover marker, then claims the file.
static void checkRunMarker() {
    if (g_instanceMode != 0) return;
    std::wstring p = runMarkerPath();
    if (p.empty()) return;
    char prev[160] = {};
    FILE* f = nullptr;
    _wfopen_s(&f, p.c_str(), L"rb");
    if (f) {
        size_t got = fread(prev, 1, sizeof prev - 1, f);
        fclose(f);
        prev[got] = 0;
    }
    if (prev[0]) {
        wchar_t prevW[160] = {};
        MultiByteToWideChar(CP_UTF8, 0, prev, -1, prevW, (int)_countof(prevW));
        actLog(L"previous run ended without exit (%ls) - stopped from outside, "
            L"shut down or crashed",
            prevW[0] ? prevW : L"marker unreadable");
    }
    writeRunMarker();
}
// ---- Start with Windows (HKCU Run) ----
// A per-user entry needs no elevation and no installer support: ticking the
// box writes "<exe>" under Run\GTXBroadcast, unticking deletes it. The value is
// read back for the checkbox rather than mirrored into settings.bin, so the two
// can never disagree (Windows also lets the entry be disabled from Task Manager
// -> Startup, which leaves the file in place but stop launches - the checkbox
// reports the file, which is what this app can see).
static const wchar_t* kRunKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
static const wchar_t* kRunValue = L"GTXBroadcast";
static std::wstring autostartCommand() {
    wchar_t exe[MAX_PATH] = {};
    if (!GetModuleFileNameW(nullptr, exe, (DWORD)_countof(exe))) return L"";
    return L"\"" + std::wstring(exe) + L"\""; // quoted: paths hold spaces
}
static bool autostartOn() {
    HKEY k = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKey, 0, KEY_QUERY_VALUE, &k)
            != ERROR_SUCCESS)
        return false;
    wchar_t val[MAX_PATH * 2] = {};
    DWORD sz = (DWORD)sizeof val, type = 0;
    LONG r = RegQueryValueExW(k, kRunValue, nullptr, &type, (BYTE*)val, &sz);
    RegCloseKey(k);
    return r == ERROR_SUCCESS && type == REG_SZ && val[0] != 0;
}
static bool setAutostart(bool on, DWORD* err) {
    if (err) *err = 0;
    HKEY k = nullptr;
    LONG r = RegCreateKeyExW(HKEY_CURRENT_USER, kRunKey, 0, nullptr, 0,
        KEY_SET_VALUE, nullptr, &k, nullptr);
    if (r != ERROR_SUCCESS) { if (err) *err = (DWORD)r; return false; }
    if (on) {
        std::wstring cmd = autostartCommand();
        r = RegSetValueExW(k, kRunValue, 0, REG_SZ, (const BYTE*)cmd.c_str(),
            (DWORD)((cmd.size() + 1) * sizeof(wchar_t)));
    } else {
        r = RegDeleteValueW(k, kRunValue);
        if (r == ERROR_FILE_NOT_FOUND) r = ERROR_SUCCESS; // already off
    }
    RegCloseKey(k);
    if (r != ERROR_SUCCESS) { if (err) *err = (DWORD)r; return false; }
    return true;
}
// ---- Restart after a crash (RegisterApplicationRestart) ----
// The second half of "Start with Windows": the Run entry brings the app back
// after a reboot, this brings it back after an unhandled fault. Windows Error
// Reporting performs the relaunch, which is why the crash filter has to hand the
// exception back to it (see crashFilter) - a process that ends itself is simply
// gone, and no registration can change that. Registration belongs to the
// process and is spent when it restarts, so the relaunched copy registers again
// on its own startup.
static const wchar_t* kRestartArg = L"--restarted-after-crash";
static void setCrashRestart(bool on) {
    // RESTART_NO_HANG: a window that stops answering is not a crash, and the app
    // already answers a stalled device with its own timeouts. RESTART_NO_REBOOT:
    // after an update reboot the Run entry of this same setting starts the app,
    // so a second, Error-Reporting-driven copy would only race it at the mutex.
    HRESULT hr = RegisterApplicationRestart(on ? kRestartArg : L"",
        RESTART_NO_HANG | RESTART_NO_REBOOT);
    g_restartOnCrash = on && SUCCEEDED(hr);
    if (!on) {
        // The flag alone is enough: even if Windows kept a stale registration,
        // the crash filter will not hand it an exception to act on.
        actLog(L"crash restart: off - a crash leaves the app closed");
    } else if (SUCCEEDED(hr)) {
        actLog(L"crash restart: on - Windows relaunches after an unhandled crash "
            L"(a run that quit normally is never relaunched)");
    } else {
        actLog(L"crash restart: registration refused (hr=0x%08lx)",
            (unsigned long)hr);
    }
}
// status.log: the status messages that used to exist only until the next one
// replaced them. Same directory, same format and rotation as action.log, so an
// older build's log and this one are read by the same rule (last N lines).
static std::wstring statusLogPath() {
    std::wstring p = prefsPath();
    if (p.empty()) return L"";
    size_t bs = p.find_last_of(L'\\');
    if (bs == std::wstring::npos) return L"status.log";
    return p.substr(0, bs) + L"\\status.log";
}
static void statusLogAppend(const std::wstring& text, const std::wstring& note) {
    std::wstring lp = statusLogPath();
    if (lp.empty()) return;
    rotateLogIfStale(lp);
    SYSTEMTIME st{}; GetLocalTime(&st);
    wchar_t line[1024] = {};
    swprintf(line, 1024, L"%02d/%02d %02d:%02d:%02d %ls\r\n", st.wMonth, st.wDay,
        st.wHour, st.wMinute, st.wSecond, text.c_str());
    std::wstring all = line;
    if (!note.empty()) {
        // The dim note rides its own indented line, under its message's stamp.
        wchar_t nl[768] = {};
        swprintf(nl, 768, L"         %ls\r\n", note.c_str());
        all += nl;
    }
    char utf8[4096] = {};
    int n = WideCharToMultiByte(CP_UTF8, 0, all.c_str(), -1, utf8, (int)sizeof utf8 - 1,
        nullptr, nullptr);
    if (n <= 0) return;
    FILE* f = nullptr;
    _wfopen_s(&f, lp.c_str(), L"ab");
    if (f) { fwrite(utf8, 1, (size_t)(n - 1), f); fclose(f); }
}
// The last maxLines lines of a UTF-8 log, as wide text (empty when the file is
// missing or holds nothing). Shared by the status history and the action tail.
static std::wstring readLogTail(const std::wstring& lp, size_t maxBytes, size_t maxLines) {
    if (lp.empty()) return std::wstring();
    HANDLE fh = CreateFile(lp.c_str(), GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (fh == INVALID_HANDLE_VALUE) return std::wstring();
    LARGE_INTEGER sz{}; GetFileSizeEx(fh, &sz);
    ULONGLONG n = (ULONGLONG)sz.QuadPart;
    ULONGLONG off = n > maxBytes ? n - maxBytes : 0;
    LARGE_INTEGER li{}; li.QuadPart = (LONGLONG)off;
    std::string raw;
    if (SetFilePointerEx(fh, li, nullptr, FILE_BEGIN)) {
        DWORD left = (DWORD)(n - off);
        raw.resize(left);
        DWORD rd = 0;
        if (!ReadFile(fh, &raw[0], left, &rd, nullptr)) raw.clear();
        else raw.resize(rd);
    }
    CloseHandle(fh);
    if (raw.empty()) return std::wstring();
    std::vector<std::string> lines;
    size_t pos = 0;
    while (pos < raw.size()) {
        size_t e = raw.find('\n', pos);
        if (e == std::string::npos) e = raw.size();
        std::string ln = raw.substr(pos, e - pos);
        if (!ln.empty() && ln.back() == '\r') ln.pop_back();
        lines.push_back(ln);
        pos = e + 1;
    }
    while (lines.size() > maxLines) lines.erase(lines.begin());
    std::string tail;
    for (auto& ln : lines) { tail += ln; tail += "\r\n"; }
    if (tail.empty()) return std::wstring();
    int w = MultiByteToWideChar(CP_UTF8, 0, tail.c_str(), -1, nullptr, 0);
    if (w <= 0) return L"(log is not readable as text)";
    std::wstring out((size_t)w, 0);
    MultiByteToWideChar(CP_UTF8, 0, tail.c_str(), -1, &out[0], w);
    if (!out.empty() && out.back() == 0) out.pop_back();
    return out;
}
// ---- Crash diagnostics ---------------------------------------------------
// A camera can die inside a driver callback (an earlier build faulted with an
// access violation in the VFW stream path). Diagnosing that used to take a
// round trip with the user; now every fatal exception leaves two local
// artifacts next to action.log - a minidump for a debugger, and ONE action.log
// line naming the exception code and the faulting module+offset, which is
// usually enough to place the fault without opening the dump.
// Deliberately allocation-free and lock-free on the faulting thread: a crash
// can happen while another thread holds actLog's mutex, so taking it here would
// deadlock, and the heap may be the reason we are running at all.
struct CrashJob {
    EXCEPTION_POINTERS* ep; // null for std::terminate (no exception record)
    DWORD tid;              // the faulting thread (MiniDumpWriteDump needs it)
    const wchar_t* why;     // human reason when ep is null
    bool dumpOk;
    wchar_t dumpName[96];
    wchar_t logPath[MAX_PATH * 2];
    wchar_t dumpPath[MAX_PATH * 2];
};
static volatile LONG g_crashBusy = 0; // one report per run; also recursion guard

// Stack-buffer text builder (no CRT printf, no std::wstring).
struct CrashLine {
    wchar_t b[1400];
    int n;
    CrashLine() : n(0) { b[0] = 0; }
    void add(const wchar_t* s) {
        if (!s) return;
        while (*s && n < (int)_countof(b) - 1) b[n++] = *s++;
        b[n] = 0;
    }
    void hex(unsigned long long v, int minDigits) {
        wchar_t t[20]; int k = 0;
        if (!v) t[k++] = L'0';
        while (v) { int d = (int)(v & 0xF); t[k++] = (wchar_t)(d < 10 ? L'0' + d : L'A' + d - 10); v >>= 4; }
        while (k < minDigits) t[k++] = L'0';
        while (k > 0 && n < (int)_countof(b) - 1) { b[n++] = t[--k]; b[n] = 0; }
    }
    void dec(unsigned long long v) {
        wchar_t t[24]; int k = 0;
        if (!v) t[k++] = L'0';
        while (v) { t[k++] = (wchar_t)(L'0' + (int)(v % 10)); v /= 10; }
        while (k > 0 && n < (int)_countof(b) - 1) { b[n++] = t[--k]; b[n] = 0; }
    }
};
static const wchar_t* crashCodeName(DWORD code) {
    switch (code) {
    case 0xC0000005: return L"access violation";
    case 0xC000001D: return L"illegal instruction";
    case 0xC0000025: return L"noncontinuable exception";
    case 0xC000008C: return L"array bounds exceeded";
    case 0xC0000094: return L"integer divide by zero";
    case 0xC0000095: return L"integer overflow";
    case 0xC0000096: return L"privileged instruction";
    case 0xC00000FD: return L"stack overflow";
    case 0xC0000374: return L"heap corruption";
    case 0xC0000409: return L"stack buffer overrun / fast fail";
    case 0x80000003: return L"breakpoint";
    case 0xE06D7363: return L"C++ exception (MSVC)";
    case 0x20474343: return L"C++ exception (uncaught throw)";
    default: return nullptr;
    }
}
// Module basename + offset for an address: "ZanpharVcamMF.dll+0x1A2C" is what
// makes a report actionable, and it needs no symbol store.
static void crashModuleFor(const void* addr, wchar_t* baseName, int n,
        DWORD_PTR* off) {
    baseName[0] = 0; *off = 0;
    HMODULE hm = nullptr;
    // FROM_ADDRESS alone: the reference-count bump is irrelevant while we are
    // dying, and UNPINNED does not exist in MinGW's headers.
    if (addr && GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
            (LPCWSTR)addr, &hm) && hm) {
        wchar_t full[MAX_PATH] = {};
        if (GetModuleFileNameW(hm, full, MAX_PATH)) {
            const wchar_t* b = wcsrchr(full, L'\\');
            wcsncpy(baseName, b ? b + 1 : full, (size_t)n - 1);
            baseName[n - 1] = 0;
        }
        *off = (DWORD_PTR)addr - (DWORD_PTR)hm;
    }
}
// ---- Dump retention ------------------------------------------------------
// action.log rotates at 98 KB / 7 days; minidumps need the same discipline,
// because one is written per crash (~60-120 KB each) and a wedged driver can
// produce them in a burst. Keep the newest few, delete the rest - once at
// startup and again right after a dump is written. Stack buffers only: this
// also runs on the crash helper thread, which must not allocate (the heap may
// be the reason we are running at all).
static bool crashDumpDir(wchar_t* dir, int n) {
    if (!dir || n <= 0) return false;
    dir[0] = 0;
    wchar_t app[MAX_PATH] = {};
    if (FAILED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, app))) return false;
    lstrcpynW(dir, app, n);
    lstrcatW(dir, L"\\GTXBroadcast");
    return dir[0] != 0;
}
static int crashPruneDumps(const wchar_t* dir) {
    if (!dir || !dir[0]) return 0;
    const int kKeep = 5, kMax = 32;
    struct Ent { wchar_t name[72]; ULARGE_INTEGER wt; };
    Ent ents[kMax];
    int n = 0, removed = 0;
    wchar_t pat[MAX_PATH * 2] = {};
    lstrcpynW(pat, dir, (int)_countof(pat));
    lstrcatW(pat, L"\\crash-*.dmp");
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return 0;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        if (n >= kMax) break;
        lstrcpynW(ents[n].name, fd.cFileName, (int)_countof(ents[n].name));
        ents[n].wt.LowPart = fd.ftLastWriteTime.dwLowDateTime;
        ents[n].wt.HighPart = fd.ftLastWriteTime.dwHighDateTime;
        ++n;
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    if (n <= kKeep) return 0;
    // Newest first (insertion sort: the list is tiny).
    for (int i = 1; i < n; ++i) {
        Ent k = ents[i];
        int j = i - 1;
        while (j >= 0 && ents[j].wt.QuadPart < k.wt.QuadPart) { ents[j + 1] = ents[j]; --j; }
        ents[j + 1] = k;
    }
    for (int i = kKeep; i < n; ++i) {
        wchar_t full[MAX_PATH * 2] = {};
        lstrcpynW(full, dir, (int)_countof(full));
        lstrcatW(full, L"\\");
        lstrcatW(full, ents[i].name);
        if (DeleteFileW(full)) ++removed;
    }
    return removed;
}
static void crashPathsFor(CrashJob* j) {
    j->logPath[0] = 0; j->dumpPath[0] = 0; j->dumpName[0] = 0; j->dumpOk = false;
    wchar_t app[MAX_PATH] = {};
    if (FAILED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, app))) return;
    wchar_t dir[MAX_PATH] = {};
    lstrcpynW(dir, app, MAX_PATH);
    lstrcatW(dir, L"\\GTXBroadcast");
    CreateDirectoryW(dir, nullptr); // normally exists (settings.bin lives here)
    lstrcpynW(j->logPath, dir, (int)_countof(j->logPath));
    lstrcatW(j->logPath, L"\\action.log");
    SYSTEMTIME st{}; GetLocalTime(&st);
    wsprintfW(j->dumpName, L"crash-%04d%02d%02d-%02d%02d%02d-%u.dmp",
        st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond,
        (unsigned)GetCurrentProcessId());
    lstrcpynW(j->dumpPath, dir, (int)_countof(j->dumpPath));
    lstrcatW(j->dumpPath, L"\\");
    lstrcatW(j->dumpPath, j->dumpName);
}
// Same encoding actLog writes (UTF-8), appended atomically at EOF.
static void crashAppendUtf8(const wchar_t* path, const wchar_t* line) {
    if (!path[0] || !line[0]) return;
    char utf8[4200] = {};
    int n = WideCharToMultiByte(CP_UTF8, 0, line, -1, utf8, (int)sizeof utf8 - 1,
        nullptr, nullptr);
    if (n <= 0) return;
    HANDLE f = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    DWORD wrote = 0;
    WriteFile(f, utf8, (DWORD)(n - 1), &wrote, nullptr);
    WriteFile(f, "\r\n", 2, &wrote, nullptr);
    CloseHandle(f);
}
// Helper thread: MiniDumpWriteDump must not run on the faulting thread (it can
// deadlock on the loader lock the crash may be holding).
static DWORD WINAPI crashWriteDump(LPVOID param) {
    CrashJob* j = (CrashJob*)param;
    CrashLine L;
    L.add(L"crash: ");
    EXCEPTION_RECORD* er = (j->ep ? j->ep->ExceptionRecord : nullptr);
    if (er) {
        L.add(L"code=0x"); L.hex(er->ExceptionCode, 8); L.add(L" ");
        const wchar_t* what = crashCodeName(er->ExceptionCode);
        if (what) L.add(what); else L.add(L"exception");
        if (er->ExceptionCode == 0xC0000005 && er->NumberParameters >= 2) {
            L.add(er->ExceptionInformation[0] == 1 ? L" (write to 0x" :
                  er->ExceptionInformation[0] == 8 ? L" (execute at 0x" : L" (read of 0x");
            L.hex((unsigned long long)(DWORD_PTR)er->ExceptionInformation[1], 1);
            L.add(L")");
        }
        L.add(L" at ");
        wchar_t mod[64] = {}; DWORD_PTR off = 0;
        crashModuleFor((const void*)er->ExceptionAddress, mod, 64, &off);
        if (mod[0]) { L.add(mod); L.add(L"+0x"); L.hex(off, 1); }
        else { L.add(L"0x"); L.hex((unsigned long long)(DWORD_PTR)er->ExceptionAddress, 1); }
    } else {
        L.add(j->why ? j->why : L"unhandled exception");
    }
    L.add(L" tid="); L.dec(j->tid);
    {   // the dump itself (dbghelp is loaded on demand: no import to fail)
        HANDLE f = CreateFileW(j->dumpPath, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
            FILE_ATTRIBUTE_NORMAL, nullptr);
        if (f != INVALID_HANDLE_VALUE) {
            HMODULE dbg = LoadLibraryW(L"dbghelp.dll");
            typedef BOOL (WINAPI* PFN_MDWD)(HANDLE, DWORD, HANDLE, MINIDUMP_TYPE,
                const MINIDUMP_EXCEPTION_INFORMATION*,
                const MINIDUMP_USER_STREAM_INFORMATION*,
                const MINIDUMP_CALLBACK_INFORMATION*);
            PFN_MDWD fn = dbg ? (PFN_MDWD)GetProcAddress(dbg, "MiniDumpWriteDump") : nullptr;
            if (fn) {
                MINIDUMP_EXCEPTION_INFORMATION mei{};
                mei.ThreadId = j->tid;
                mei.ExceptionPointers = j->ep;
                mei.ClientPointers = FALSE;
                j->dumpOk = fn(GetCurrentProcess(), GetCurrentProcessId(), f,
                    MiniDumpNormal, er ? &mei : nullptr, nullptr, nullptr) == TRUE;
            }
            CloseHandle(f);
            if (!j->dumpOk) DeleteFileW(j->dumpPath); // never leave a torn dump
        }
    }
    if (j->dumpOk) {
        // This run added one, so thin the folder to the newest few here too:
        // a restarting/repeating fault must not fill the disk before the next
        // startup prune gets a chance to run. Directory comes from the dump
        // path we already have (no known-folder lookup on this thread).
        wchar_t dd[MAX_PATH * 2] = {};
        lstrcpynW(dd, j->dumpPath, (int)_countof(dd));
        wchar_t* bs = wcsrchr(dd, L'\\');
        if (bs) { *bs = 0; crashPruneDumps(dd); }
    }
    L.add(L" dump=");
    L.add(j->dumpOk ? j->dumpName : L"FAILED");
    crashAppendUtf8(j->logPath, L.b);
    return 0;
}
static void crashRun(CrashJob* j, DWORD waitMs) {
    HANDLE th = CreateThread(nullptr, 0, crashWriteDump, j, 0, nullptr);
    if (!th) { crashWriteDump(j); return; } // no thread available: best effort
    WaitForSingleObject(th, waitMs);
    CloseHandle(th);
}
static LONG WINAPI crashFilter(EXCEPTION_POINTERS* ep) {
    if (InterlockedExchange(&g_crashBusy, 1) != 0)
        return EXCEPTION_EXECUTE_HANDLER; // already reporting: just die
    CrashJob j{};
    j.ep = ep;
    j.tid = GetCurrentThreadId();
    crashPathsFor(&j);
    crashRun(&j, 20000);
    // With "Start with Windows" ticked the process is registered for crash
    // restart (setCrashRestart), and only the default Windows Error Reporting
    // path can relaunch it - so the dump above is the last thing this thread
    // does before handing the exception over. Without the option, terminate as
    // before: no WER dialog, no restart.
    if (g_restartOnCrash) return EXCEPTION_CONTINUE_SEARCH;
    return EXCEPTION_EXECUTE_HANDLER; // terminate: no WER dialog, no restart
}
static void crashOnTerminate() {
    if (InterlockedExchange(&g_crashBusy, 1) == 0) {
        CrashJob j{};
        j.ep = nullptr; // std::terminate has no exception record
        j.tid = GetCurrentThreadId();
        j.why = L"std::terminate (uncaught C++ exception)";
        crashPathsFor(&j);
        crashRun(&j, 20000);
    }
    TerminateProcess(GetCurrentProcess(), 3);
}
static void installCrashHandler() {
    // Housekeeping before this run can add another dump: keep the newest few.
    {
        wchar_t dir[MAX_PATH] = {};
        if (crashDumpDir(dir, MAX_PATH) && dir[0]) {
            int removed = crashPruneDumps(dir);
            if (removed > 0) actLog(L"crash dumps: pruned %d older dump(s)", removed);
        }
    }
    SetUnhandledExceptionFilter(crashFilter);
    std::set_terminate(crashOnTerminate);
}

static int g_wmOpSave = 85, g_wmSzSave = 52; // restored slider positions
static bool writeWStr(FILE* f, const std::wstring& s) {
    uint32_t n = (uint32_t)std::min(s.size(), (size_t)1024);
    return fwrite(&n, 4, 1, f) == 1 &&
        (n == 0 || fwrite(s.data(), sizeof(wchar_t), n, f) == n);
}
static bool readWStr(FILE* f, std::wstring& s) {
    uint32_t n = 0;
    if (fread(&n, 4, 1, f) != 1 || n > 1024) return false;
    s.resize(n);
    return n == 0 || fread(&s[0], sizeof(wchar_t), n, f) == n;
}
static void savePrefs() {
    std::wstring p = prefsPath();
    if (p.empty()) return;
    size_t bs = p.find_last_of(L"\\");
    if (bs != std::wstring::npos) CreateDirectory(p.substr(0, bs).c_str(), nullptr);
    // Atomic write (temp + rename): a kill mid-write must never leave a
    // truncated settings.bin — that silently reset tray behavior to
    // "Keep in taskbar" and made the tray modes look broken.
    std::wstring tmp = p + L".tmp";
    FILE* f = nullptr;
    _wfopen_s(&f, tmp.c_str(), L"wb");
    if (!f) return;
    fwrite(&g_trayBehavior, sizeof g_trayBehavior, 1, f);
    fwrite(&g_instanceMode, sizeof g_instanceMode, 1, f);
    // Extended block (v2): background + watermark choices. Old 2-int files
    // simply end here and load with extended defaults.
    uint32_t magic = 0x58474232; // 'XBG2'
    int op = goldSliderPos(g_wmOp), sz = goldSliderPos(g_wmSz);
    fwrite(&magic, 4, 1, f);
    writeWStr(f, g_bgPath);
    writeWStr(f, g_wmPath);
    fwrite(&op, 4, 1, f); fwrite(&sz, 4, 1, f);
    fwrite(&g_wmX, 4, 1, f); fwrite(&g_wmY, 4, 1, f);
    fwrite(&g_confirmQuit, 4, 1, f); fwrite(&g_bgSel, 4, 1, f);
    // Tail block (v3): picked devices by name (stable across rescans and
    // replugs; missing entries fall back to index 0 on load). Read from
    // the live combos when they exist; otherwise keep the loaded values.
    if (g_micSrc) { std::wstring t = goldComboTextW(g_micSrc); if (!t.empty()) g_micSave = t; }
    if (g_spkSrc) { std::wstring t = goldComboTextW(g_spkSrc); if (!t.empty()) g_spkSave = t; }
    if (g_camSrc) { std::wstring t = goldComboTextW(g_camSrc); if (!t.empty()) g_camSave = t; }
    writeWStr(f, g_micSave);
    writeWStr(f, g_spkSave);
    writeWStr(f, g_camSave);
    // Tail block (v4): mic-mute hotkey (MOD mask + VK). Older files simply
    // end before this; load keeps defaults when the reads fail. The STORED
    // choice is written, never the live substitute a busy chord forced on this
    // session (an unrelated save used to persist that substitute and quietly
    // replace the user's pick).
    int hm = (int)g_hotWantMod, hv = (int)g_hotWantVk;
    fwrite(&hm, 4, 1, f); fwrite(&hv, 4, 1, f);
    // Tail block (v5): speaker-mute hotkey. Same older-file rule.
    int sm = (int)g_spkHotWantMod, sv = (int)g_spkHotWantVk;
    fwrite(&sm, 4, 1, f); fwrite(&sv, 4, 1, f);
    // Tail block (v6): device master switches (mic/spk/cam on=1/off=0).
    int mon = g_micOn ? 1 : 0, son = g_spkOn ? 1 : 0, con = g_camOn ? 1 : 0;
    fwrite(&mon, 4, 1, f); fwrite(&son, 4, 1, f); fwrite(&con, 4, 1, f);
    // Tail block (v7): the machine-wide setup offer was declined, so it is not
    // repeated on every launch.
    fwrite(&g_setupAskDismissed, 4, 1, f);
    // Tail block (v8): camera sharing (release the physical device when idle).
    int cshare = g_camShareIdle ? 1 : 0;
    fwrite(&cshare, 4, 1, f);
    // Tail block (v9): microphone monitor opt-in (off unless ticked).
    int mmon = g_monitorMic ? 1 : 0;
    fwrite(&mmon, 4, 1, f);
    // Tail block (v10): capture format preset (resolution + fps).
    fwrite(&g_camPreset, 4, 1, f);
    // Tail block (v11): watermark text and its spot. Only the string is
    // stored; the overlay image is re-rendered from it at startup.
    writeWStr(f, g_wmText);
    fwrite(&g_wmTextX, 4, 1, f); fwrite(&g_wmTextY, 4, 1, f);
    // Tail block (v12): keep the mic and camera powered (no idle release).
    int kp = g_keepPowered ? 1 : 0;
    fwrite(&kp, 4, 1, f);
    // Tail block (v13): interface size (0 = automatic).
    fwrite(&g_uiScalePct, 4, 1, f);
    // Tail block (v14): start minimized in the system tray.
    fwrite(&g_startTray, 4, 1, f);
    bool ok = ferror(f) == 0;
    if (fclose(f) != 0) ok = false;
    // Publish only a complete write; otherwise the old file stands.
    if (ok) MoveFileEx(tmp.c_str(), p.c_str(), MOVEFILE_REPLACE_EXISTING);
    else DeleteFile(tmp.c_str());
}
static void loadPrefs() {
    std::wstring p = prefsPath();
    if (p.empty()) return;
    FILE* f = nullptr;
    _wfopen_s(&f, p.c_str(), L"rb");
    if (f) {
        // Checked reads: a truncated settings.bin must not leave half-old values.
        bool ok = fread(&g_trayBehavior, sizeof g_trayBehavior, 1, f) == 1 &&
                  fread(&g_instanceMode, sizeof g_instanceMode, 1, f) == 1;
        if (!ok) {
            fclose(f);
            g_trayBehavior = 0; g_instanceMode = 0; return;
        }
        if (g_trayBehavior < 0 || g_trayBehavior > 2) g_trayBehavior = 0;
        if (g_instanceMode < 0 || g_instanceMode > 1) g_instanceMode = 0;
        // Extended block (v2): background + watermark choices. Missing or bad
        // magic (older file) keeps extended defaults; tray/instance stand.
        uint32_t magic = 0;
        bool ext = fread(&magic, 4, 1, f) == 1 && magic == 0x58474232 &&
            readWStr(f, g_bgPath) && readWStr(f, g_wmPath) &&
            fread(&g_wmOpSave, 4, 1, f) == 1 && fread(&g_wmSzSave, 4, 1, f) == 1 &&
            fread(&g_wmX, 4, 1, f) == 1 && fread(&g_wmY, 4, 1, f) == 1;
        // Tail fields (quit confirm, background choice): read separately so
        // older files simply keep their defaults instead of wiping ext.
        int cq = 1, bs = -1;
        if (ext) {
            if (fread(&cq, 4, 1, f) == 1) g_confirmQuit = (cq != 0) ? 1 : 0;
            int tmp = 0;
            if (fread(&tmp, 4, 1, f) == 1 && tmp >= 0 && tmp <= 4) bs = tmp;
        }
        if (!ext) {
            g_bgPath.clear(); g_wmPath.clear();
            g_wmOpSave = 85; g_wmSzSave = 52; g_wmX = g_wmY = 0.85f;
            g_confirmQuit = 1;
        }
        // Tail block (v3): picked devices. Older files simply end here and
        // keep the defaults (index 0 after fill).
        readWStr(f, g_micSave); readWStr(f, g_spkSave); readWStr(f, g_camSave);
        // Tail block (v4): mic-mute hotkey. Older files end above; a
        // failed/foreign binding keeps the Ctrl+Alt+F3 default. (The close
        // moved here so every tail read happens on a live stream.)
        int hm = 0, hv = 0;
        if (fread(&hm, 4, 1, f) == 1 && fread(&hv, 4, 1, f) == 1 &&
                hotkeyValid((UINT)hm, (UINT)hv)) {
            g_hotWantMod = (UINT)hm; g_hotWantVk = (UINT)hv;
            g_hotMod = g_hotWantMod; g_hotVk = g_hotWantVk;
        }
        // Tail block (v5): speaker-mute hotkey. Must differ from the mic
        // binding, or one key would toggle both.
        int sm = 0, sv = 0;
        if (fread(&sm, 4, 1, f) == 1 && fread(&sv, 4, 1, f) == 1 &&
                hotkeyValid((UINT)sm, (UINT)sv) &&
                ((UINT)sm != g_hotWantMod || (UINT)sv != g_hotWantVk)) {
            g_spkHotWantMod = (UINT)sm; g_spkHotWantVk = (UINT)sv;
            g_spkHotMod = g_spkHotWantMod; g_spkHotVk = g_spkHotWantVk;
        }
        // Tail block (v6): device master switches. Older files end above
        // and keep everything enabled.
        int mon = 1, son = 1, con = 1;
        if (fread(&mon, 4, 1, f) == 1 && fread(&son, 4, 1, f) == 1 &&
                fread(&con, 4, 1, f) == 1) {
            g_micOn = (mon != 0); g_spkOn = (son != 0); g_camOn = (con != 0);
        }
        // Tail block (v7): setup-offer dismissal. Older files end above.
        int sad = 0;
        if (fread(&sad, 4, 1, f) == 1 && sad >= 0 && sad <= 1) g_setupAskDismissed = sad;
        // Tail block (v8): camera sharing. Older files end above and keep the
        // default (on: sharing is the point of the switch).
        int cshare = 1;
        if (fread(&cshare, 4, 1, f) == 1 && cshare >= 0 && cshare <= 1)
            g_camShareIdle = (cshare != 0);
        // Tail block (v9): microphone monitor. Older files end above and keep
        // it off - nobody should hear themselves without asking for it.
        int mmon = 0;
        if (fread(&mmon, 4, 1, f) == 1 && mmon >= 0 && mmon <= 1)
            g_monitorMic = (mmon != 0);
        // Tail block (v10): capture format preset. Older files end above and
        // keep 720p30.
        int pres = kCamPresetDefault;
        if (fread(&pres, 4, 1, f) == 1 && pres >= 0 && pres < kCamPresetCount)
            g_camPreset = pres;
        // Tail block (v11): watermark text. Older files end above and load
        // with no text overlay, exactly as before this build.
        std::wstring wt;
        if (readWStr(f, wt)) {
            g_wmText = wt;
            float tx = 0.f, ty = 0.f;
            if (fread(&tx, 4, 1, f) == 1 && fread(&ty, 4, 1, f) == 1) {
                g_wmTextX = std::clamp(tx, 0.f, 1.f);
                g_wmTextY = std::clamp(ty, 0.f, 1.f);
            }
        }
        // Tail block (v12): keep mic & camera powered. Older files end above
        // and keep the default (on: nothing is powered down while idle).
        int kp = 1;
        if (fread(&kp, 4, 1, f) == 1 && kp >= 0 && kp <= 1) g_keepPowered = (kp != 0);
        // Tail block (v13): interface size. Older files end above and stay
        // automatic. Only the values the Settings list offers are accepted, so
        // a hand-edited file cannot ask for a 40% or 900% UI.
        int uip = 0;
        if (fread(&uip, 4, 1, f) == 1 &&
                (uip == 0 || uip == 100 || uip == 125 || uip == 150 || uip == 200))
            g_uiScalePct = uip;
        // Tail block (v14): start minimized in the system tray. Older files end
        // above and get the default (on), which is what a new install gets too.
        int st = 1;
        if (fread(&st, 4, 1, f) == 1 && st >= 0 && st <= 1) g_startTray = st;
        fclose(f);
        // Migrate pre-selector files: a saved custom path means Custom,
        // otherwise the first built-in (never a dead blur fallback).
        if (bs < 0) bs = g_bgPath.empty() ? 0 : 3;
        g_bgSel = bs;
        g_wmOpSave = std::clamp(g_wmOpSave, 0, 100);
        g_wmSzSave = std::clamp(g_wmSzSave, 0, 100);
        g_wmX = std::clamp(g_wmX, 0.f, 1.f);
        g_wmY = std::clamp(g_wmY, 0.f, 1.f);
    }
}

// ---- Elevation (opt-in, never automatic) ----
// A normal launch runs as the current user and never shows a UAC prompt.
// Driver install/remove/repair and the HKLM camera registration are admin
// operations, and each of those actions asks for admin on its own when it is
// triggered. `--admin` relaunches the app once, elevated, for a machine that
// still needs the machine-wide setup written in one prompt. `--no-admin` is
// still accepted - it is simply the default now - so existing shortcuts and
// scripts keep working.
// Windows 11 24H2+ arbitrates each camera between apps: the second app to open
// one is refused with "camera is being used by another application" unless
// multi-app camera mode is on for that camera. AutoShare is the documented
// machine-wide form of that switch (Administrative Templates > Windows
// Components > Camera > Configure Camera Options = AutoShare) and it covers
// every camera, virtual ones included - so one elevated launch is all it takes
// and users never have to hunt the per-camera toggle in Settings. Our
// frame-server stream is already marked shareable; this removes the OS refusal
// on top of it. Writing the policy needs admin, so it only lands on an
// elevated run (`--admin`) or an installed product - a normal launch logs that
// and carries on.
static void ensureMultiAppCameraMode() {
    const wchar_t* kPath = L"SOFTWARE\\Policies\\Microsoft\\Camera";
    const wchar_t* kName = L"ConfigureCameraOptions";
    HKEY k = nullptr;
    LONG o = RegCreateKeyExW(HKEY_LOCAL_MACHINE, kPath, 0, nullptr, 0,
        KEY_QUERY_VALUE | KEY_SET_VALUE, nullptr, &k, nullptr);
    if (o != ERROR_SUCCESS) {
        actLog(L"multi-app camera: policy key unavailable %ld (needs admin)", o);
        return;
    }
    DWORD v = 0, sz = sizeof(v), type = 0;
    LONG q = RegQueryValueExW(k, kName, nullptr, &type, (BYTE*)&v, &sz);
    if (q == ERROR_SUCCESS && type == REG_DWORD && v == 1) {
        RegCloseKey(k);
        actLog(L"multi-app camera: on (AutoShare policy)");
        return;
    }
    DWORD one = 1;
    LONG w = RegSetValueExW(k, kName, 0, REG_DWORD, (const BYTE*)&one, sizeof(one));
    RegCloseKey(k);
    if (w == ERROR_SUCCESS) actLog(L"multi-app camera: enabled (AutoShare policy)");
    else actLog(L"multi-app camera: write failed %ld", w);
}
// Settings > Privacy & security > Camera lists desktop apps under "Let
// desktop apps access your camera". Windows only creates those entries for apps
// that go through the Capability Access Manager; the broadcaster captures with
// DirectShow/VFW, so it never appeared there and its camera permission could
// not be seen or changed. Create the same per-user entry Windows would create
// (key = exe path with '\' turned into '#') so Zanphar is listed and the user
// gets a working Allow/Deny switch. An entry that already exists keeps the
// user's own choice; only the usage timestamps are refreshed.
static void ensureCameraPrivacyEntry() {
    wchar_t exe[MAX_PATH]{};
    if (!GetModuleFileNameW(nullptr, exe, MAX_PATH)) return;
    std::wstring id = exe;
    for (wchar_t& c : id) if (c == L'\\') c = L'#';
    std::wstring key = L"Software\\Microsoft\\Windows\\CurrentVersion\\"
        L"CapabilityAccessManager\\ConsentStore\\webcam\\NonPackaged\\" + id;
    HKEY k = nullptr;
    LONG o = RegCreateKeyExW(HKEY_CURRENT_USER, key.c_str(), 0, nullptr, 0,
        KEY_QUERY_VALUE | KEY_SET_VALUE, nullptr, &k, nullptr);
    if (o != ERROR_SUCCESS) { actLog(L"camera permission entry: create failed %ld", o); return; }
    // Match the shape Windows itself writes for a desktop app it lists: the
    // Capability Access Manager stamps PersistedInDatabase=1 and names the row
    // from the executable's FileDescription (see src/app.rc.in), so a build
    // without version metadata stays invisible however complete the key is.
    DWORD persisted = 1, label = 2; // label 2 == user-annotated entry
    RegSetValueExW(k, L"PersistedInDatabase", 0, REG_DWORD,
        (const BYTE*)&persisted, sizeof(persisted));
    RegSetValueExW(k, L"LastUserAnnotatedLabel", 0, REG_DWORD,
        (const BYTE*)&label, sizeof(label));
    FILETIME ft{};
    GetSystemTimeAsFileTime(&ft);
    ULARGE_INTEGER t{};
    t.LowPart = ft.dwLowDateTime; t.HighPart = ft.dwHighDateTime;
    ULONGLONG now = t.QuadPart;
    // A real session has a stop later than its start. Stamping both with the
    // same tick looks like a zero-length usage and the page keeps hiding it,
    // so back the start off five seconds (a plausible connect/negotiate delay).
    ULONGLONG start = now > 50000000ULL ? now - 50000000ULL : now;
    RegSetValueExW(k, L"LastUsedTimeStart", 0, REG_QWORD, (const BYTE*)&start, sizeof(start));
    RegSetValueExW(k, L"LastUsedTimeStop", 0, REG_QWORD, (const BYTE*)&now, sizeof(now));
    RegCloseKey(k);
    actLog(L"camera permission entry: listed in Settings > Privacy > Camera");
}
static bool isProcessElevated() {
    HANDLE tok = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok)) return false;
    TOKEN_ELEVATION te{};
    DWORD sz = sizeof te;
    bool elevated = GetTokenInformation(tok, TokenElevation, &te, sizeof te, &sz) &&
        te.TokenIsElevated != 0;
    CloseHandle(tok);
    return elevated;
}
// Value of a `--switch=value` argument (empty when the switch is absent).
static std::wstring argValue(const wchar_t* prefix) {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::wstring out;
    const size_t n = wcslen(prefix);
    for (int i = 1; argv && i < argc; ++i)
        if (_wcsnicmp(argv[i], prefix, n) == 0) { out = argv[i] + n; break; }
    if (argv) LocalFree(argv);
    return out;
}
static bool hasArg(const wchar_t* want) {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    bool found = false;
    for (int i = 1; argv && i < argc; ++i)
        if (_wcsicmp(argv[i], want) == 0) { found = true; break; }
    if (argv) LocalFree(argv);
    return found;
}
// Diagnosis only, never part of a normal run: on a machine whose Frame Server is
// dead the preflight's pass-through verdict cannot be observed with a real
// camera, so the same probe is pointed at services that are healthy.
//   GTXBroadcast.exe --cam-preflight-selftest    (exit 0 = all expectations held)
static int camPreflightSelfTest() {
    struct Case { const wchar_t* svc; bool wantBroken; const wchar_t* note; };
    const Case cases[] = {
        { L"EventLog",                   false, L"running: the ordinary case" },
        { L"RpcSs",                      false, L"running, core service" },
        { L"PlugPlay",                   false, L"running, device-related" },
        { L"NoSuchService_GTX_selftest", false, L"missing: no answer, must not block" },
    };
    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    auto say = [&](const wchar_t* s) {
        DWORD n = 0;
        if (out && out != INVALID_HANDLE_VALUE)
            WriteConsoleW(out, s, (DWORD)wcslen(s), &n, nullptr); // best effort
        actLog(L"%ls", s); // durable copy in action.log
    };
    say(L"camera preflight self-test:\r\n");
    int bad = 0;
    for (const Case& c : cases) {
        DWORD err = 0;
        bool broken = camStackBrokenNow(&err, c.svc);
        bool ok = broken == c.wantBroken;
        if (!ok) ++bad;
        wchar_t line[256];
        swprintf(line, 256, L"  %-30ls %-13ls err=0x%08lX  %ls  %ls\r\n", c.svc,
                 broken ? L"BLOCKED" : L"pass through", (unsigned long)err, c.note,
                 ok ? L"ok" : L"UNEXPECTED");
        say(line);
    }
    wchar_t fin[160];
    swprintf(fin, 160, L"camera preflight self-test: %ls\r\n",
             bad ? L"FAILED" : L"all expectations held");
    say(fin);
    return bad ? 1 : 0;
}
// Diagnosis only: the app loads onnxruntime.dll and the models only while
// Virtual Background is not off, so a plain launch of a package cannot show
// that its copy of the vision path works. This runs the same load on its own
// exe folder, prints what the loader made of it, and exits with the verdict.
//   GTXBroadcast.exe --vision-selftest
//     0 = person segmentation and face tracking both loaded
//     1 = person segmentation not usable
//     2 = segmentation loaded, face model not usable
static int visionSelfTest() {
    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD mode = 0;
    const bool haveOut = out && out != INVALID_HANDLE_VALUE;
    const bool console = haveOut && GetConsoleMode(out, &mode) != 0;
    auto say = [&](const wchar_t* s) {
        const DWORD len = (DWORD)wcslen(s);
        DWORD n = 0;
        if (console) WriteConsoleW(out, s, len, &n, nullptr); // best effort
        else if (haveOut) {
            // Piped or redirected (a packaging check does that): UTF-8 bytes.
            char utf8[4096];
            int k = WideCharToMultiByte(CP_UTF8, 0, s, (int)len, utf8,
                                        (int)sizeof utf8 - 1, nullptr, nullptr);
            if (k > 0) WriteFile(out, utf8, (DWORD)k, &n, nullptr);
        }
        actLog(L"%ls", s); // durable copy in action.log
    };
    const std::wstring dir = exeFolder();
    gtx::AiVision vision; // the same object and loader the video path uses
    const bool seg = vision.load(dir);
    const bool face = vision.faceReady();
    wchar_t line[1024];
    swprintf(line, 1024, L"vision self-test: %ls\r\n", dir.c_str());
    say(line);
    swprintf(line, 1024, L"  %-22ls %ls\r\n", L"loader note", vision.note().c_str());
    say(line);
    swprintf(line, 1024, L"  %-22ls %ls\r\n", L"person segmentation", seg ? L"ready" : L"MISSING");
    say(line);
    swprintf(line, 1024, L"  %-22ls %ls\r\n", L"face tracking", face ? L"ready" : L"MISSING");
    say(line);
    const int code = seg && face ? 0 : (seg ? 2 : 1);
    swprintf(line, 1024, L"vision self-test: %ls (exit %d)\r\n",
             code == 0 ? L"both models ready"
                       : (code == 1 ? L"FAILED: segmentation unusable"
                                    : L"FAILED: face model unusable"),
             code);
    say(line);
    return code;
}
// Re-quote one argument the way CreateProcess parses it back.
static std::wstring quoteArg(const std::wstring& a) {
    if (!a.empty() && a.find_first_of(L" \t\"") == std::wstring::npos) return a;
    std::wstring out = L"\"";
    for (size_t i = 0; i < a.size(); ++i) {
        size_t bs = 0;
        while (i < a.size() && a[i] == L'\\') { ++bs; ++i; }
        if (i == a.size()) { out.append(bs * 2, L'\\'); break; }
        if (a[i] == L'"') { out.append(bs * 2 + 1, L'\\'); out += L'"'; }
        else { out.append(bs, L'\\'); out += a[i]; }
    }
    out += L'"';
    return out;
}
// Original arguments minus our own switches, so the elevated copy behaves the
// same (tray/restore switches, future options).
static std::wstring forwardedArgs() {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::wstring out;
    for (int i = 1; argv && i < argc; ++i) {
        std::wstring a = argv[i];
        if (a == L"--no-admin") continue;
        if (!out.empty()) out += L' ';
        out += quoteArg(a);
    }
    if (argv) LocalFree(argv);
    return out;
}
// True = the elevated copy is starting, so this process must exit.
// False = UAC declined or the launch failed: keep running unelevated.
static bool relaunchElevated(bool* declined, int show) {
    if (declined) *declined = false;
    wchar_t exe[MAX_PATH]{};
    if (!GetModuleFileNameW(nullptr, exe, MAX_PATH)) return false;
    std::wstring params = forwardedArgs();
    std::wstring folder = exeFolder();
    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof sei;
    sei.fMask = SEE_MASK_NOCLOSEPROCESS;
    sei.lpVerb = L"runas"; // UAC prompt, then the elevated token
    sei.lpFile = exe;
    sei.lpParameters = params.empty() ? nullptr : params.c_str();
    sei.lpDirectory = folder.empty() ? nullptr : folder.c_str();
    sei.nShow = show;
    if (!ShellExecuteExW(&sei)) {
        if (declined) *declined = (GetLastError() == ERROR_CANCELLED);
        return false;
    }
    if (sei.hProcess) CloseHandle(sei.hProcess);
    return true;
}

// Machine-wide setup needs admin exactly once: the AutoShare camera policy,
// the ProgramData copy the Frame Server loads, and its HKLM registration.
// While all three are in place the app runs as a normal user, so an ordinary
// launch never shows a UAC prompt. A rebuilt DLL (newer than the published
// copy) also counts as missing, so an upgrade reaches the Frame Server
// instead of being shadowed by the stale file.
// ---- single-exe distribution -------------------------------------------
// The camera DLLs are in-proc COM servers: Windows loads them into OTHER
// processes (Frame Server, browsers), so they cannot live inside this exe at
// runtime - but they can travel in it. They are embedded as RCDATA (201/202)
// and written next to the executable when missing, after which every existing
// sibling-path and registration path keeps working unchanged. A failure here
// is not fatal: the installer ships the DLLs anyway, and a stale pair is left
// alone (the timestamp check further down decides about upgrades).
static void materializeEmbeddedDrivers() {
    wchar_t exe[MAX_PATH]{};
    if (!GetModuleFileNameW(nullptr, exe, MAX_PATH)) return;
    std::wstring dir(exe);
    size_t slash = dir.find_last_of(L'\\');
    if (slash == std::wstring::npos) return;
    dir = dir.substr(0, slash + 1);
    struct Item { int id; const wchar_t* name; };
    const Item items[] = { { 201, L"ZanpharVcam.dll" },
                           { 202, L"ZanpharVcamMF.dll" } };
    HMODULE self = GetModuleHandleW(nullptr);
    for (const Item& it : items) {
        std::wstring dst = dir + it.name;
        if (GetFileAttributesW(dst.c_str()) != INVALID_FILE_ATTRIBUTES) continue;
        HRSRC r = FindResourceW(self, MAKEINTRESOURCEW(it.id), RT_RCDATA);
        if (!r) continue;
        DWORD size = SizeofResource(self, r);
        HGLOBAL h = LoadResource(self, r);
        const void* src = h ? LockResource(h) : nullptr;
        if (!src || !size) continue;
        HANDLE f = CreateFileW(dst.c_str(), GENERIC_WRITE, 0, nullptr,
            CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (f == INVALID_HANDLE_VALUE) continue; // read-only folder: installer covers it
        DWORD wrote = 0;
        bool ok = WriteFile(f, src, size, &wrote, nullptr) && wrote == size;
        CloseHandle(f);
        actLog(ok ? L"camera: extracted %ls from the app payload"
                  : L"camera: could not extract %ls", it.name);
    }
}
static bool machineSetupMissing() {
    // The DirectShow filter must be registered machine-wide: Frame Server
    // (Camera, WhatsApp, Messenger) is a LocalService in session 0 and cannot
    // see HKCU\Software\Classes, so a per-user-only registration leaves those
    // apps with no camera to open at all. Missing HKLM entry = machine setup
    // still missing. Nothing prompts for it any more: an unelevated launch just
    // logs the hint and each admin action asks for admin when it runs.
    if (!regKeyExists(HKEY_LOCAL_MACHINE, dsClsidKey() + L"\\InprocServer32")) return true;
    HKEY k = nullptr;
    DWORD v = 0, sz = sizeof v, type = 0;
    bool policy = false;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Policies\\Microsoft\\Camera", 0,
            KEY_QUERY_VALUE, &k) == ERROR_SUCCESS) {
        policy = RegQueryValueExW(k, L"ConfigureCameraOptions", nullptr, &type,
            (BYTE*)&v, &sz) == ERROR_SUCCESS && type == REG_DWORD && v == 1;
        RegCloseKey(k);
    }
    if (!policy) return true;
    wchar_t pd[MAX_PATH]{}, exe[MAX_PATH]{};
    DWORD n = GetEnvironmentVariableW(L"ProgramData", pd, MAX_PATH);
    if (!n || n >= MAX_PATH || !GetModuleFileNameW(nullptr, exe, MAX_PATH)) return true;
    std::wstring local(exe);
    size_t slash = local.find_last_of(L'\\');
    if (slash == std::wstring::npos) return true;
    local = local.substr(0, slash + 1) + L"ZanpharVcamMF.dll";
    WIN32_FILE_ATTRIBUTE_DATA lf{};
    if (!GetFileAttributesExW(local.c_str(), GetFileExInfoStandard, &lf)) return true;
    std::wstring dir = std::wstring(pd) + L"\\Zanphar\\GTXBroadcaster";
    WIN32_FIND_DATAW fd{};
    HANDLE hf = FindFirstFileW((dir + L"\\ZanpharVcamMF*.dll").c_str(), &fd);
    bool found = hf != INVALID_HANDLE_VALUE;
    FILETIME newest{};
    if (found) {
        do {
            if (CompareFileTime(&fd.ftLastWriteTime, &newest) > 0) newest = fd.ftLastWriteTime;
        } while (FindNextFileW(hf, &fd));
        FindClose(hf);
    }
    if (!found || CompareFileTime(&newest, &lf.ftLastWriteTime) < 0) return true;
    wchar_t path[MAX_PATH]{};
    DWORD cb = sizeof(path);
    if (RegGetValueW(HKEY_LOCAL_MACHINE,
            L"SOFTWARE\\Classes\\CLSID\\{9C4E3A1F-7B2D-4E6A-8F1C-3D5A7B9E2C04}\\InprocServer32",
            nullptr, RRF_RT_REG_SZ, nullptr, path, &cb) != ERROR_SUCCESS) return true;
    return false;
}
// The visible action behind WM_SETUPOFFER: one elevated PowerShell run does both
// regsvr32 calls (the DirectShow filter and the COM server Frame Server loads)
// and writes the AutoShare camera policy, so the user sees exactly one UAC
// prompt and no console window. The per-user half is written in-process first,
// which keeps the camera usable for desktop apps even if the prompt is declined.
static void cameraAllAppsThread(HWND hw) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    std::wstring dir = exeFolder();
    std::wstring ds = exeSiblingFile(L"ZanpharVcam.dll");
    std::wstring mf = exeSiblingFile(L"ZanpharVcamMF.dll");
    if (dir.empty() || ds.empty() || mf.empty()) {
        actLog(L"machine setup offer: driver DLLs missing next to the app");
        setStatus(false, L"Camera registration failed \u2014 ZanpharVcam.dll / ZanpharVcamMF.dll are missing next to the app");
        return;
    }
    if (HMODULE m = LoadLibraryW(ds.c_str())) {
        typedef HRESULT (STDAPICALLTYPE *PReg)();
        if (PReg reg = (PReg)GetProcAddress(m, "DllRegisterServer")) reg();
        FreeLibrary(m);
    }
    std::wstring body =
        L"$ErrorActionPreference = 'SilentlyContinue'\n"
        L"$rs = Join-Path $env:SystemRoot 'System32\\regsvr32.exe'\n"
        L"& $rs /s \"" + ds + L"\"\n"
        L"& $rs /s \"" + mf + L"\"\n"
        L"$k = 'HKLM:\\SOFTWARE\\Policies\\Microsoft\\Camera'\n"
        L"New-Item -Path $k -Force | Out-Null\n"
        L"New-ItemProperty -Path $k -Name ConfigureCameraOptions -Value 1 -PropertyType DWord -Force | Out-Null\n"
        L"exit 0\n";
    DWORD code = 1;
    bool ran = runPowerShellScript(hw, L"gtx-camera-allapps.ps1", body, 120000, &code);
    if (!ran && code == ERROR_CANCELLED) {
        actLog(L"machine setup offer: administrator prompt declined");
        setStatus(true, L"Camera registration cancelled \u2014 it stays available to desktop apps only");
        return;
    }
    // Frame Server resolves the DirectShow filter through the HKLM entry the
    // script just wrote. The Media Foundation virtual camera is registered too:
    // browsers default to MF cameras, so it has to be there and working.
    SetEnvironmentVariableW(L"ZANPHAR_VCAM_REFRESH", L"1");
    HRESULT mfInit = MFStartup(MF_VERSION, MFSTARTUP_FULL);
    if (HMODULE m = LoadLibraryW(mf.c_str())) {
        typedef HRESULT (STDAPICALLTYPE *POp)();
        if (POp ens = (POp)GetProcAddress(m, "EnsureZanpharMFCamera")) ens();
        FreeLibrary(m);
    }
    if (SUCCEEDED(mfInit)) MFShutdown();
    bool ok = !machineSetupMissing();
    actLog(L"machine setup offer: %ls (script exit %lu)", ok ? L"done" : L"incomplete",
           (unsigned long)code);
    setStatus(ok,
        ok ? L"Camera registered for all apps \u2014 Camera, WhatsApp and Messenger can pick it now"
           : L"Camera registration incomplete \u2014 allow the administrator prompt and retry from Virtual devices");
}

int WINAPI WinMain(HINSTANCE h, HINSTANCE, LPSTR, int show) {
    // First thing: a fatal exception anywhere (UI thread, camera worker, a VFW
    // callback) leaves a local .dmp plus one action.log line instead of a
    // silent exit that needs a round trip to diagnose.
    installCrashHandler();
    g_uiThread = GetCurrentThreadId(); // setStatus marshals every other thread
    // Layout-check switches (see dumpLayout): a forced scale and a dump path.
    if (std::wstring v = argValue(L"--ui-scale="); !v.empty()) {
        float forced = (float)_wtof(v.c_str());
        if (forced >= 0.5f && forced <= 4.0f) g_uiScaleOverride = forced;
    }
    g_layoutDumpPath = argValue(L"--layout-dump=");
    // Popup check: same run, same forced scale, but the three dialogs.
    g_dialogDumpPath = argValue(L"--dialog-dump=");
    g_dialogShotDir = argValue(L"--dialog-shot=");
    // One flag for all three: a dump run is a measurement, never the user's
    // session, so it must not take the single-instance slot or touch the
    // autostart/crash-restart registration - the smoke test runs these switches
    // while the user's own copy is open.
    const bool dumpRun = !g_layoutDumpPath.empty() || !g_dialogDumpPath.empty() ||
        !g_dialogShotDir.empty();
    // Layout check: `--dpi-step=96,144` sends WM_DPICHANGED for each value
    // before dumping (one file per step), so the smoke test drives the
    // per-monitor path itself instead of a person posting the message by hand.
    // Only acts together with --layout-dump (see the dump hook in WinMain).
    for (std::wstring v = argValue(L"--dpi-step="); !v.empty();) {
        const size_t comma = v.find(L',');
        const std::wstring item = v.substr(0, comma);
        v = comma == std::wstring::npos ? std::wstring() : v.substr(comma + 1);
        const int dpi = (int)_wtoi(item.c_str());
        if (dpi >= 48 && dpi <= 480) g_dpiSteps.push_back(dpi);
    }
    // Diagnostic, before anything touches the machine or the single-instance
    // gate: prove the camera preflight passes a healthy service through.
    if (hasArg(L"--cam-preflight-selftest")) return camPreflightSelfTest();
    // Same contract for the vision path: load onnxruntime.dll and the models
    // from this exe's own folder, say what happened, exit with the verdict.
    if (hasArg(L"--vision-selftest")) return visionSelfTest();
    // Elevated half of Settings > Reset Frame Server (see resetFrameServer):
    // no window, no single-instance gate, just the service restart. Exit 0 =
    // the service ended RUNNING, which is the only thing the caller checks.
    if (hasArg(L"--restart-frame-server")) {
        DWORD err = 0;
        bool ok = restartService(L"FrameServer", &err);
        actLog(L"frame server: elevated restart %ls (service error %lu)",
            ok ? L"ok" : L"failed", (unsigned long)err);
        return ok ? 0 : 2;
    }
    // Crash restart follows the Start with Windows box - one choice for "come
    // back after a reboot" and "come back after a crash". Registered before
    // anything can fault and before the single-instance gate: a second launch
    // that hands off to the running copy exits normally and is never restarted,
    // so registering early costs nothing.
    // A layout-check run must not re-arm the crash relaunch or take the
    // single-instance lock: it is a short-lived build of the UI, not a launch.
    if (!dumpRun) setCrashRestart(autostartOn());
    // Elevation is opt-in, never automatic: this launch stays as the current
    // user unless `--admin` was passed, and it then elevates BEFORE the
    // single-instance mutex so the elevated copy becomes the one instance
    // instead of handing off to this process.
    materializeEmbeddedDrivers();
    if (hasArg(L"--admin") && !isProcessElevated()) {
        bool declined = false;
        if (relaunchElevated(&declined, show)) return 0; // admin copy takes over
        if (declined) actLog(L"elevation declined: running unelevated");
        else actLog(L"elevation failed: running unelevated");
    }
    actLog(isProcessElevated() ? L"start (administrator)" : L"start (standard user)");
    // Names the relaunch itself instead of leaving it to be inferred from the
    // leftover run.marker the line below this one already reports.
    if (hasArg(kRestartArg))
        actLog(L"restarted by Windows after a crash - the previous run ended without exit");
    // A normal launch cannot write the machine-wide registration, so it is
    // offered in the window once the UI is up (WM_SETUPOFFER): the log is never
    // read and the status line alone is too easy to miss.
    const bool setupMissing = !isProcessElevated() && machineSetupMissing();
    if (setupMissing) actLog(L"machine setup missing: offering the one-prompt registration");
    ensureCameraPrivacyEntry();
    // Settings load BEFORE the scale is chosen: Settings > Interface size
    // overrides the automatic scale, so the saved choice has to be in hand for
    // the very first window. (They used to load after COM init, i.e. after
    // chooseUiScale, which is why the setting could only have applied on the
    // next launch.) Nothing in loadPrefs needs COM or a window.
    loadPrefs();
    // 4K / DPI: claim awareness and pick the UI scale, once, before any window
    // exists (see chooseUiScale).
    chooseUiScale();
    // COM for WMI queries (memory type fallback). Ignore failures: every
    // consumer degrades gracefully to another source.
    if (SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE)))
        CoInitializeSecurity(nullptr, -1, nullptr, nullptr, RPC_C_AUTHN_LEVEL_DEFAULT,
            RPC_C_IMP_LEVEL_IMPERSONATE, nullptr, EOAC_NONE, nullptr);
    // Single-instance gate (unless the user enabled multiple instances).
    // Mutex is held for the process lifetime so the check is race-free.
    if (g_instanceMode == 0 && !dumpRun) {
        g_instMutex = CreateMutex(nullptr, TRUE, L"GTXBroadcast-SingleInstance");
        if (!g_instMutex || GetLastError() == ERROR_ALREADY_EXISTS) {
            // Hand off to the running copy: ask IT to restore (it owns the
            // tray icon + hidden state; a bare SW_RESTORE here cannot unhide
            // a SW_HIDE tray window, so double-clicking the icon while the
            // app sat in the tray did nothing at all).
            HWND other = FindWindow(L"GTXBroadcast", nullptr);
            if (other) {
                PostMessage(other, WM_RESTOREAPP, 0, 0);
                SetForegroundWindow(other);
                actLog(L"second launch: handoff sent, exiting");
            } else {
                MessageBox(nullptr, L"Zanphar's GTX Broadcaster is already running.", L"Zanphar's GTX Broadcaster", MB_OK | MB_ICONINFORMATION);
            }
            if (g_instMutex) CloseHandle(g_instMutex);
            return 0;
        }
    }
    // "Did the last run finish?" - reads the marker the previous process left
    // behind and claims the file for this one (see checkRunMarker).
    checkRunMarker();
    INITCOMMONCONTROLSEX ic{sizeof ic, ICC_BAR_CLASSES};
    InitCommonControlsEx(&ic);
    g_bgBrush = CreateSolidBrush(COL_BG);
    gtx::AudioConfig ac; g_audio = new gtx::AudioProcessor(ac);
    gtx::VideoConfig vc; vc.width = 640; vc.height = 360;
    g_video = new gtx::VideoProcessor(vc);

    const wchar_t* CLS = L"GTXBroadcast";
    WNDCLASSEX wc{}; wc.cbSize = sizeof wc; wc.lpfnWndProc = WndProc; wc.hInstance = h;
    wc.lpszClassName = CLS; wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = g_bgBrush;
    wc.hIcon = LoadIcon(h, MAKEINTRESOURCE(IDI_APPICON));
    wc.hIconSm = wc.hIcon; // title bar + taskbar + Alt-Tab
    RegisterClassEx(&wc);
    // Resizable + maximizable: WM_SIZE reflows via layoutWindow() (right
    // column anchors right, center stretches, bottom status anchors bottom).
    // Min track size equals this design size so nothing ever shrinks.
    // Launch centered: work area (taskbar excluded) minus the 1120x680
    // design size, halved. Clamped so a tiny display still shows top-left.
    // Work area of the monitor the scale was measured on (the cursor's monitor
    // at launch), not the primary display's.
    RECT wa{};
    {
        MONITORINFO mi{}; mi.cbSize = sizeof mi;
        if (!g_openMonitor || !GetMonitorInfoW(g_openMonitor, &mi))
            SystemParametersInfo(SPI_GETWORKAREA, 0, &wa, 0);
        else wa = mi.rcWork;
    }
    if (wa.right <= wa.left || wa.bottom <= wa.top)
        { wa.left = 0; wa.top = 0; wa.right = GetSystemMetrics(SM_CXSCREEN); wa.bottom = GetSystemMetrics(SM_CYSCREEN); }
    // Created at the scaled design size, not the bare 1120x680: the window's
    // own minimum tracking size (WM_GETMINMAXINFO) is the scaled one, so a
    // design-size creation would be bumped up to it by Windows before the
    // child-scaling pass ran, and the two would compound.
    LONG ww = S(1120), wh = S(680);
    clientToWindow(&ww, &wh); // the design box is the client, not the frame
    int wx = wa.left + ((wa.right - wa.left) - (int)ww) / 2;
    int wy = wa.top + ((wa.bottom - wa.top) - (int)wh) / 2;
    if (wx < wa.left) wx = wa.left;
    if (wy < wa.top) wy = wa.top;
    HWND hw = CreateWindowEx(0, CLS, L"Zanphar's GTX Broadcaster",
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
        wx, wy, (int)ww, (int)wh,
        nullptr, nullptr, h, nullptr);
    {
        // Reflow baseline: the client above already includes the UI scale, so
        // the child-scaling pass below leaves dx/dy at 0 for the first paint.
        RECT drc{}; GetClientRect(hw, &drc);
        g_designCW = drc.right - drc.left; g_designCH = drc.bottom - drc.top;
    }

    // Header like Broadcast top bar (logo/title left, settings gear right)
    label(h, hw, L"ZANPHAR'S GTX BROADCASTER", 12, 8, 600, 26, true, 15);
    // Owner-drawn gear (vector-drawn, no font-dependent glyph).
    // Opens Settings directly; the specs report lives at its bottom.
    g_gear = CreateWindow(L"BUTTON", L"Settings", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, 1060, 10, 32, 32, hw, nullptr, h, nullptr);

    // Left nav like Broadcast device tabs
    label(h, hw, L"SOURCE", 12, 66, 200, 18, true);
    // Owner-drawn device tabs: black bg, gold text, yellow selection bar (Broadcast nav feel).
    // Plain labels: icons are vector-drawn in drawNavButton (no emoji font dependency).
    g_navMic = CreateWindow(L"BUTTON", L"Microphone", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, 12, 90, 200, 30, hw, nullptr, h, nullptr);
    g_navSpk = CreateWindow(L"BUTTON", L"Speakers", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, 12, 124, 200, 30, hw, nullptr, h, nullptr);
    g_navCam = CreateWindow(L"BUTTON", L"Camera", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, 12, 158, 200, 30, hw, nullptr, h, nullptr);
    // Settings + Specs live in the top-right gear menu now (no nav tabs).
    g_navSet = nullptr; g_navSpecs = nullptr;
    // Hint lines sit below the three device tabs (Mic/Spk/Cam end at y=188).
    // Live output status: the processed camera is always served as
    // "Zanphar Broadcaster Camera" (pick it in OBS/Streamlabs/Messenger);
    // the mic line tracks Test vs the CABLE auto-feed (the virtual mic).
    g_outCam = label(h, hw, L"Output: Zanphar Camera (live)", 12, 200, 200, 18, false);
    g_outMic = label(h, hw, L"Mic out: test mode only", 12, 220, 200, 18, false);
    g_outSpk = label(h, hw, L"Spk out: live", 12, 240, 200, 18, false);
    g_gpu = label(h, hw, L"GPU: --", 12, 560, 200, 20, false);
    // Status spans the full bottom width and wraps to two lines: device
    // guidance (e.g. the CABLE-default warnings) and the end-of-test messages
    // are too long for one line. The status font's line height is 15 px, so
    // 32 px holds two lines (584..616); a message that needs the second line
    // pushes into it instead of being cut off.
    g_status = CreateWindow(L"STATIC", L"\u25CF Ready \u2014 no errors", WS_CHILD | WS_VISIBLE, 12, 584, 1096, 32, hw, nullptr, h, nullptr);
    SendMessage(g_status, WM_SETFONT, (WPARAM)uiFontShared(16, true), TRUE);
    // The Windows-mute note that ends a session gets its own line (616..632)
    // instead of riding at the end of the message, so both stay readable.
    // Hidden until a status actually carries one.
    g_statusNote = CreateWindow(L"STATIC", L"", WS_CHILD, 12, 616, 1096, 16, hw, nullptr, h, nullptr);
    SendMessage(g_statusNote, WM_SETFONT, (WPARAM)uiFontShared(15, false), TRUE);

    // Center preview (Broadcast camera page style)
    g_centerTitle = label(h, hw, L"PREVIEW", 232, 66, 300, 18, true);
    // SS_NOTIFY is what makes this static reachable by the mouse: a static
    // without it answers WM_NCHITTEST with HTTRANSPARENT, so the pointer goes
    // to the parent window and the preview never sees a hover, the watermark
    // drag never starts and no hand cursor is ever set. (The drag was written
    // against this window and worked when messages were sent to it directly,
    // which is exactly how a silent dead zone survives a test.) The notification
    // it then sends the parent is STN_CLICKED, which the WM_COMMAND switch
    // ignores - only its handle is used, for painting and for this gesture.
    g_preview = CreateWindow(L"STATIC", nullptr,
        WS_CHILD | WS_VISIBLE | SS_OWNERDRAW | SS_NOTIFY, 232, 90, 560, 470,
        hw, nullptr, h, nullptr);
    SetWindowSubclass(g_preview, PreviewProc, 0, 0);
    // 18 px, not 20: the status bar starts at 584, so a 20 px box ended 2 px
    // inside it - the one visible overlap the chrome check found.
    g_compareHint = label(h, hw, L"Side-by-side compare: disable before calls (as in Broadcast).", 232, 566, 560, 18, false);

    // Right: per-page effect stack (Broadcast style). X=812.
    const int X = kPageX, W = kPageW;
    // shared camera controls live on camera page; device combos per page
    const wchar_t* svModes[] = {L"off", L"default", L"bright", L"full", L"warm"};
    const wchar_t* bgModes[] = {L"off", L"blur", L"remove", L"replace"};
    // Capture format presets: resolution + rate. These drive the driver
    // request, the DSP size and the worker tick rate (see kCamPresets).
    const wchar_t* res[kCamPresetCount];
    for (int i = 0; i < kCamPresetCount; ++i) res[i] = kCamPresets[i].label;
    // Color-filter + lens presets (engine keys; "none" = bypass).
    const wchar_t* fxFilters[] = {L"none", L"warm", L"cool", L"vivid",
        L"mono", L"sepia", L"cinematic", L"fade"};
    const wchar_t* fxLenses[] = {L"none", L"fisheye", L"wide",
        L"tilt-shift", L"prism", L"mirror"};

    // One spacing vocabulary for the four pages, so every column shares a rhythm
    // instead of each block carrying its own: an 18 px section header with 8 px
    // under it, a 16 px field label with its control 2 px below, 26 px combos,
    // 30 px sliders, 22 px toggle rows, 28 px buttons, and a 135 + 10 + 135
    // two-column split that puts both halves on the column's two edges.
    const int kHdrH = 18, kHdrGap = 8;
    const int kLblH = 16, kLblGap = 2, kCtlH = 26, kSliderH = 30, kRowGap = 6;
    const int kChkH = 22, kBtnH = 28, kBtnGap = 8;
    const int kColW = 135, kCol2 = kPageCol2;
    auto pageLabel = [&](const wchar_t* t, int x, int y, int w, int hh, bool gold = false) {
        return label(h, hw, t, x, y, w, hh, gold, gold ? kHeadSz : kTextSz);
    };
    auto pageCheck = [&](const wchar_t* t, int x, int y, int w) {
        return checkW(h, hw, t, x, y, w, kTextSz);
    };
    // The grid the pages share, declared from these constants: the layout dump
    // prints it, so the check reads the columns from here rather than from a
    // copy of the numbers.
    pageGrid("mic", 66, { PageCol{ X, 0 }, PageCol{ kCol2, kColW }, PageCol{ X + W - 36, 36 } });
    pageGrid("spk", 66, { PageCol{ X, 0 }, PageCol{ kCol2, kColW }, PageCol{ X + W - 36, 36 } });
    pageGrid("cam", 66, { PageCol{ X, 0 }, PageCol{ kCol2, kColW } });

    // --- Microphone page ---
    // Source first under its own header, then the effects: every effect is one
    // 22 px line (name left, switch flush with the column's right edge) with its
    // strength control directly under, and the two device actions share the last
    // row instead of stacking, which is what pays for the source section.
    int y = 66;
    g_micCtrls.push_back(pageLabel(L"MICROPHONE", X, y, W, kHdrH, true)); y += kHdrH + kHdrGap;
    g_micCtrls.push_back(pageLabel(L"Microphone source", X, y, W, kLblH, false)); y += kLblH + kLblGap;
    g_micSrc = combo(h, hw, nullptr, 0, X, y, W); g_micCtrls.push_back(g_micSrc); y += kCtlH + kRowGap;
    g_micCtrls.push_back(pageLabel(L"EFFECTS", X, y, W, kHdrH, true)); y += kHdrH + kHdrGap;
    auto effectRow = [&](const wchar_t* name) {
        g_micCtrls.push_back(pageLabel(name, X, y, W - 44, kChkH, false));
        HWND t = pageCheck(L"", X + W - 36, y, 36);
        g_micCtrls.push_back(t);
        y += kChkH + kRowGap;
        return t;
    };
    auto sliderRow = [&](const wchar_t* name) {
        g_micCtrls.push_back(pageLabel(name, X, y, W, kLblH, false)); y += kLblH + kLblGap;
        HWND s = slider(h, hw, X, y, W); g_micCtrls.push_back(s); y += kSliderH + kRowGap;
        return s;
    };
    g_nr = effectRow(L"Noise Removal");
    g_nrStr = sliderRow(L"Strength");
    g_echo = effectRow(L"Room Echo Removal");
    g_echoStr = sliderRow(L"Echo strength");
    g_sv = effectRow(L"Studio Voice");
    g_svMode = combo(h, hw, svModes, 5, X, y, W); g_micCtrls.push_back(g_svMode); y += kCtlH + kRowGap;
    // The live-feed controls and their meter moved to the Speakers page: the
    // feed is the chain that reaches those speakers (and the cable others
    // hear), so the output page owns it and this page keeps the input side.
    // The selected device's Windows endpoint properties stay here: mute state
    // and input level are visible up front instead of only surfacing in an
    // error line after something has already gone silent.
    g_micProps = pageLabel(L"Windows input: \u2014", X, y, W, 18, false);
    g_micCtrls.push_back(g_micProps); y += 18 + kRowGap;
    // Mute/unmute toggle for the selected device's Windows endpoint. The tick
    // shows it as soon as the state is known and relabels it to the action a
    // click takes (Mute / Unmute in Windows).
    g_btnUnmute = CreateWindow(L"BUTTON", L"Mute in Windows",
        WS_CHILD | BS_OWNERDRAW, X, y, kColW, kBtnH, hw, nullptr, h, nullptr);
    g_micCtrls.push_back(g_btnUnmute);
    // New mic/headset plugged in while running: re-list without restart. Both
    // secondary actions share the row, so the column ends above the status bar.
    g_btnRescanMic = CreateWindow(L"BUTTON", L"Rescan audio devices", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, kCol2, y, kColW, kBtnH, hw, nullptr, h, nullptr);
    g_micCtrls.push_back(g_btnRescanMic);

    // --- Speakers page: output routing only ---
    // There is one audio chain and it carries the microphone (see
    // syncUiToEngines), so nothing ever captures what the speakers play.
    // This page used to show "Noise Removal (incoming)" and "Room Echo
    // Removal" toggles that no code read - controls for a feature the app
    // does not have. State the row's real job instead of advertising it.
    y = 66;
    g_spkCtrls.push_back(pageLabel(L"OUTPUT ROUTING", X, y, W, kHdrH, true)); y += kHdrH + kHdrGap;
    // Three lines at this width; the box is sized to the text so the gap under
    // it is the same 6 px every other row uses (it used to be 84 px tall with
    // 54 px of text, which read as a hole in the column).
    g_spkCtrls.push_back(label(h, hw,
        L"Incoming sound is not processed. Noise Removal and Room Echo Removal "
        L"clean your microphone \u2014 see the Microphone page.",
        X, y, W, 54, false)); y += 54 + kRowGap;
    const size_t spkG2 = g_spkCtrls.size(); // group breaks, for the fill below
    g_spkCtrls.push_back(pageLabel(L"Speaker source", X, y, W, kLblH, false)); y += kLblH + kLblGap;
    g_spkSrc = combo(h, hw, nullptr, 0, X, y, W); g_spkCtrls.push_back(g_spkSrc); y += kCtlH + kRowGap;
    // Talkback is a deliberate choice, not the default: ticking this is the
    // only way your own voice reaches these speakers through the app.
    const size_t spkG3 = g_spkCtrls.size();
    g_spkCtrls.push_back(pageLabel(L"Hear myself while testing", X, y, W - 44, kChkH, false));
    g_monChk = pageCheck(L"", X + W - 36, y, 36);
    g_spkCtrls.push_back(g_monChk); y += kChkH + kRowGap;
    // Live feed + its meter: the feed is what reaches these speakers (and the
    // cable others hear), so the pair sits with the monitor toggle instead of
    // under the input effects. "Test microphone" auditions the monitored
    // signal through this device, which is the same routing question.
    g_testBtn = CreateWindow(L"BUTTON", L"Resume live feed", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, X, y, kColW, kBtnH, hw, nullptr, h, nullptr);
    g_spkCtrls.push_back(g_testBtn);
    g_micTestBtn = CreateWindow(L"BUTTON", L"Test microphone", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, kCol2, y, kColW, kBtnH, hw, nullptr, h, nullptr);
    g_spkCtrls.push_back(g_micTestBtn);
    y += kBtnH + kRowGap;
    // Test hooks: let the gtx_* tools address both buttons deterministically.
    SetProp(hw, L"testBtnHwnd", (HANDLE)g_testBtn);
    SetProp(hw, L"testMicBtnHwnd", (HANDLE)g_micTestBtn);
    // Feed level: the meter that used to sit under the input effects, on the
    // signal it actually measures on this page - captioned, because a bare
    // stripe on an output page says nothing about what it is showing.
    g_spkCtrls.push_back(pageLabel(L"Feed level", X, y, W, kLblH, false));
    y += kLblH + kLblGap;
    g_meter = CreateWindow(L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_NOTIFY, X, y, W, 16, hw, nullptr, h, nullptr);
    SetWindowSubclass(g_meter, MeterProc, 0, 0);
    g_spkCtrls.push_back(g_meter);
    y += 16 + kRowGap;
    // The three device master switches stay together on Settings (a 2x2 grid
    // there), so this page carries the routing and the chord, not a fourth copy
    // of a switch that turns the whole device off.
    // Speaker mute hotkey, with the device it mutes (the microphone's chord is
    // still on Settings, where the two used to sit together). Two 135 px
    // columns: chord on the left, the two actions stacked on the right.
    g_spkCtrls.push_back(pageLabel(L"SPEAKER MUTE HOTKEY", X, y, W, kHdrH, true));
    y += kHdrH + kHdrGap;
    g_spkHotCur = pageLabel(L"Ctrl + Alt + F2", X, y, kColW, kLblH, false);
    g_spkCtrls.push_back(g_spkHotCur);
    g_btnSpkHotChange = CreateWindow(L"BUTTON", L"Change\u2026", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
        kCol2, y, kColW, kBtnH, hw, nullptr, h, nullptr);
    g_spkCtrls.push_back(g_btnSpkHotChange);
    g_btnSpkHotReset = CreateWindow(L"BUTTON", L"Reset", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
        kCol2, y + kBtnH + kBtnGap, kColW, kBtnH, hw, nullptr, h, nullptr);
    g_spkCtrls.push_back(g_btnSpkHotReset);
    y += kBtnH + kBtnGap + kBtnH + kRowGap;
    // Virtual-mic install + rescan live here (output page owns the routing), on
    // one row: they are the same kind of action. "and" not "&": a static eats
    // the ampersand as a mnemonic.
    const size_t spkG4 = g_spkCtrls.size();
    g_spkCtrls.push_back(pageLabel(L"Virtual microphone (calls and streaming)", X, y, W, kLblH, false));
    y += kLblH + kLblGap;
    g_btnCableInstall = CreateWindow(L"BUTTON", L"Install VB-CABLE\u2026", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, X, y, kColW, kBtnH, hw, nullptr, h, nullptr);
    g_spkCtrls.push_back(g_btnCableInstall);
    g_btnRescanSpk = CreateWindow(L"BUTTON", L"Rescan audio devices", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, kCol2, y, kColW, kBtnH, hw, nullptr, h, nullptr);
    g_spkCtrls.push_back(g_btnRescanSpk);
    // --- Camera page ---
    // Same 280 px column as the microphone page, on one 135 + 10 + 135 grid:
    // every paired label, combo and slider starts and ends on the same edges.
    // The list is also compact enough to finish above the bottom status bar —
    // the old rhythm ran ~30 px under it, so Opacity and Size were never on
    // screen at all.
    y = 66;
    g_camCtrls.push_back(pageLabel(L"EFFECTS", X, y, W, kHdrH, true)); y += kHdrH + kHdrGap;
    // Source and the recovery path share one row: Retry used to sit on the label
    // line, 1 px taller than the gap, so its box touched the combo it exists to
    // rescue. Same height as the field now, on the same two-column grid.
    g_camCtrls.push_back(pageLabel(L"Camera source", X, y, kColW, kLblH, false));
    y += kLblH + kLblGap;
    g_camSrc = combo(h, hw, nullptr, 0, X, y, kColW); g_camCtrls.push_back(g_camSrc);
    g_btnCamRetry = CreateWindow(L"BUTTON", L"Retry camera",
        WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, kCol2, y, kColW, kCtlH, hw,
        nullptr, h, nullptr);
    g_camCtrls.push_back(g_btnCamRetry); y += kCtlH + kRowGap;
    // Resolution + Virtual Background share one row (short items fit half
    // width; res uses compact "720p (30fps)" text — display-only).
    g_resLbl = pageLabel(L"Resolution", X, y, kColW, kLblH, false);
    g_camCtrls.push_back(g_resLbl);
    g_bgModeLbl = pageLabel(L"Virtual Background", kCol2, y, kColW, kLblH, false);
    g_camCtrls.push_back(g_bgModeLbl); y += kLblH + kLblGap;
    g_camRes = combo(h, hw, res, kCamPresetCount, X, y, kColW);
    goldComboSetSel(g_camRes, g_camPreset);
    g_camCtrls.push_back(g_camRes);
    g_bgMode = combo(h, hw, bgModes, 4, kCol2, y, kColW); g_camCtrls.push_back(g_bgMode);
    y += kCtlH + kRowGap;
    // Two independent strengths share one row, like Filter/Lens below.
    g_camCtrls.push_back(pageLabel(L"Blur strength", X, y, kColW, kLblH, false));
    g_klLbl = pageLabel(L"Key light strength", kCol2, y, kColW, kLblH, false);
    g_camCtrls.push_back(g_klLbl); y += kLblH + kLblGap;
    g_blurStr = slider(h, hw, X, y, kColW); g_camCtrls.push_back(g_blurStr);
    g_klStr = slider(h, hw, kCol2, y, kColW); g_camCtrls.push_back(g_klStr);
    y += kSliderH + kRowGap;
    // The toggles are a two-column grid as well: at 13 px every label fits its
    // 135 px half, which is what keeps the whole stack above the status bar.
    g_af = pageCheck(L"Auto Frame", X, y, kColW); g_camCtrls.push_back(g_af);
    g_vg = pageCheck(L"Vignette", kCol2, y, kColW); g_camCtrls.push_back(g_vg);
    y += kChkH + kRowGap;
    g_dn = pageCheck(L"Video Noise Removal", X, y, kColW); g_camCtrls.push_back(g_dn);
    g_ec = pageCheck(L"Eye Contact (Lite)", kCol2, y, kColW); g_camCtrls.push_back(g_ec);
    y += kChkH + kRowGap;
    g_kl = pageCheck(L"Virtual Key Light", X, y, kColW); g_camCtrls.push_back(g_kl);
    g_compare = pageCheck(L"Side-by-side compare", kCol2, y, kColW);
    g_camCtrls.push_back(g_compare); y += kChkH + kRowGap;
    // Color filter + lens effect (independent strengths, like Blur/Key light).
    g_filterLbl = pageLabel(L"Color filter", X, y, kColW, kLblH, false);
    g_camCtrls.push_back(g_filterLbl);
    g_lensLbl = pageLabel(L"Lens effect", kCol2, y, kColW, kLblH, false);
    g_camCtrls.push_back(g_lensLbl); y += kLblH + kLblGap;
    g_filterMode = combo(h, hw, fxFilters, 8, X, y, kColW); g_camCtrls.push_back(g_filterMode);
    g_lensMode = combo(h, hw, fxLenses, 6, kCol2, y, kColW); g_camCtrls.push_back(g_lensMode);
    y += kCtlH + kRowGap;
    g_filtStrLbl = pageLabel(L"Filter strength", X, y, kColW, kLblH, false);
    g_camCtrls.push_back(g_filtStrLbl);
    g_lensStrLbl = pageLabel(L"Lens strength", kCol2, y, kColW, kLblH, false);
    g_camCtrls.push_back(g_lensStrLbl); y += kLblH + kLblGap;
    g_filterStr = slider(h, hw, X, y, kColW); g_camCtrls.push_back(g_filterStr);
    g_lensStr = slider(h, hw, kCol2, y, kColW); g_camCtrls.push_back(g_lensStr);
    y += kSliderH + kRowGap;
    // Replace-mode image: built-ins shipped in the binary + custom file +
    // none. The field names the active image (no separate label needed).
    g_bgSrc = combo(h, hw, kBgNames, 5, X, y, W); g_camCtrls.push_back(g_bgSrc);
    y += kCtlH + kRowGap;
    // Watermark row: equal-width picker + Clear, one shared gap (no overlap).
    g_wmBtn = CreateWindow(L"BUTTON", L"Choose watermark", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, X, y, kColW, 24, hw, nullptr, h, nullptr);
    g_camCtrls.push_back(g_wmBtn);
    g_wmClearBtn = CreateWindow(L"BUTTON", L"Clear watermark", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, kCol2, y, kColW, 24, hw, nullptr, h, nullptr);
    g_camCtrls.push_back(g_wmClearBtn); y += 24 + kRowGap;
    // Opacity + Size share one row (narrow sliders); position is drag-on-preview.
    g_camCtrls.push_back(pageLabel(L"Opacity", X, y, kColW, kLblH, false));
    g_wmSzLbl = pageLabel(L"Size", kCol2, y, kColW, kLblH, false);
    g_camCtrls.push_back(g_wmSzLbl); y += kLblH + kLblGap;
    g_wmOp = slider(h, hw, X, y, kColW); g_camCtrls.push_back(g_wmOp);
    g_wmSz = slider(h, hw, kCol2, y, kColW); g_camCtrls.push_back(g_wmSz);
    y += kSliderH + kRowGap;
    // Watermark text: the last row the column has above the status bar. The cue
    // banner is its label (there is no room for one), and its position is the
    // same drag/double-click gesture the image mark uses. Empty = no text; it
    // draws on its own, so it works with or without an image mark.
    g_wmTextEdit = CreateWindow(L"EDIT", L"",
        WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL | ES_LEFT, X, y, W, 22,
        hw, nullptr, h, nullptr);
    SendMessage(g_wmTextEdit, WM_SETFONT, (WPARAM)uiFontShared(15, false), TRUE);
    SendMessage(g_wmTextEdit, EM_SETLIMITTEXT, 120, 0);
    SendMessageW(g_wmTextEdit, EM_SETCUEBANNER, TRUE,
        (LPARAM)L"Watermark text \u2014 drag it in the preview");
    g_camCtrls.push_back(g_wmTextEdit);

    // --- Settings page (gear): lives in the CENTER column ---
    // (right column stays empty on this page; gear menu is the entry point).
    {
        // One grid for the whole page: a 272 px label column at CX, a 272 px
        // control column at CX+288 (both end exactly on the 560 px page
        // edge), 28 px control rows and the same 22 px label->control gap in
        // every section. The settings that used to be a full-width label
        // stacked above a full-width control now read label | control on one
        // line, which is what freed the height the page needed and stopped
        // the hotkey buttons hiding under their own value label.
        const int CX = 232, CW = 560;
        const int RX = CX + 288, RW = 272; // right (control) column
        const int LW = 272;                // left (label) column
        // Settings has its own grid: label column, control column, and the
        // 144 px hotkey action at the page edge (120 + 16 + 144 = the column).
        pageGrid("set", 90, { PageCol{ CX, 0 }, PageCol{ RX, 0 }, PageCol{ CX + 416, 144 } });
        y = 90;
        // Green section headers now break the page into its three groups
        // (devices, hotkeys, maintenance); the rows above them are window
        // behaviour and need no header under the page's own title.
        g_setCtrls.push_back(pageLabel(L"Window behavior", CX, y + 4, LW, 18, false));
        const wchar_t* behav[] = {L"Keep in taskbar", L"Minimize to system tray", L"Close to system tray"};
        g_closeBehav = combo(h, hw, behav, 3, RX, y, RW); g_setCtrls.push_back(g_closeBehav);
        y += kCtlH + kRowGap;
        // "next launch" stays in the label: the dropdown holds the choice only.
        g_setCtrls.push_back(pageLabel(L"Instances (next launch)", CX, y + 4, LW, 18, false));
        const wchar_t* imodes[] = {L"Single instance (default)", L"Multiple instances (not recommended)"};
        g_instMode = combo(h, hw, imodes, 2, RX, y, RW); g_setCtrls.push_back(g_instMode);
        y += kCtlH + kRowGap;
        // Interface size: the override for the automatic 4K scale (prefs v13).
        // Restart-to-apply is the honest promise: the whole UI is laid out once
        // at the chosen scale and there is no live re-scale pass.
        g_setCtrls.push_back(pageLabel(L"Interface size (applies on restart)", CX, y + 4, LW, 18, false));
        const wchar_t* sizes[] = {L"Automatic", L"100%", L"125%", L"150%", L"200%"};
        g_uiSize = combo(h, hw, sizes, 5, RX, y, RW); g_setCtrls.push_back(g_uiSize);
        y += kCtlH + kRowGap;
        g_confirmQuitChk = pageCheck(L"Confirm before quitting", CX, y, LW);
        g_setCtrls.push_back(g_confirmQuitChk);
        // Same row, right column: keeps the app coming back after a reboot or
        // sign-in instead of staying closed (nothing else starts it at logon).
        g_startWinChk = pageCheck(L"Start with Windows", RX, y, RW);
        g_setCtrls.push_back(g_startWinChk); y += kChkH + kRowGap;
        // Next row (left column): the launch that stays out of the way. Kept
        // apart from the combo above because it is about the first window, not
        // about what the X or the minimize button does.
        g_startTrayChk = pageCheck(L"Start minimized in system tray", CX, y, LW);
        g_setCtrls.push_back(g_startTrayChk); y += kChkH + kRowGap;
        // Device master switches: same state as the tray menu/hotkeys (all
        // three persist to settings.bin on every toggle, so a hard kill
        // keeps them). Mirrored here so the page shows the live state.
        g_setCtrls.push_back(pageLabel(L"DEVICES", CX, y, CW, kHdrH, true));
        y += kHdrH + kHdrGap;
        g_setMicChk = pageCheck(L"Microphone enabled", CX, y, LW); g_setCtrls.push_back(g_setMicChk);
        g_setSpkChk = pageCheck(L"Speakers enabled", RX, y, RW); g_setCtrls.push_back(g_setSpkChk);
        y += kChkH + kRowGap;
        g_setCamChk = pageCheck(L"Camera enabled", CX, y, LW); g_setCtrls.push_back(g_setCamChk);
        // Same row, right column: keeps both devices awake (prefs v12). "and"
        // not "&": a static would eat the ampersand as a mnemonic.
        g_setKeepPowerChk = pageCheck(L"Keep mic and camera powered", RX, y, RW);
        g_setCtrls.push_back(g_setKeepPowerChk); y += kChkH + kRowGap;
        // Global mute hotkeys (work even hidden in the tray). Change arms
        // a low-level capture: the next Ctrl/Alt chord wins, Esc cancels.
        // Value row: live chord left, the two actions right-aligned on the
        // page edge (120 + 16 + 144 = the same 272 px control column).
        g_setCtrls.push_back(pageLabel(L"MUTE HOTKEYS", CX, y, CW, kHdrH, true));
        y += kHdrH + kHdrGap;
        g_hotLbl = pageLabel(L"Microphone mute hotkey", CX, y, CW, 18, false);
        g_setCtrls.push_back(g_hotLbl); y += 18 + kRowGap;
        g_hotCur = pageLabel(L"Ctrl + Alt + F3", CX, y + 4, 280, 20, false);
        g_setCtrls.push_back(g_hotCur);
        g_btnHotChange = CreateWindow(L"BUTTON", L"Change\u2026", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, RX, y, 120, kBtnH, hw, nullptr, h, nullptr);
        g_setCtrls.push_back(g_btnHotChange);
        g_btnHotReset = CreateWindow(L"BUTTON", L"Reset to default", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, CX + 416, y, 144, kBtnH, hw, nullptr, h, nullptr);
        g_setCtrls.push_back(g_btnHotReset); y += kBtnH + kRowGap;
        // The speaker chord lives on the Speakers page, with its device.
        // Maintenance: three button rows on the two-column grid. The captions
        // that used to sit above them ("Graphics driver - flickers the screen",
        // "System specs & diagnostics") only repeated what the buttons say and
        // cost the page the 44 px it needed to stay above the status bar.
        // The graphics-driver caveat rides on the header line as a subtitle: it
        // is the one warning that has to stay, and a separate line cost the
        // page more height than it has (the last row ended on the status bar).
        g_setCtrls.push_back(pageLabel(L"MAINTENANCE", CX, y, LW, kHdrH, true));
        g_setCtrls.push_back(pageLabel(L"Flickers the screen (Win+Ctrl+Shift+B)",
            RX, y + 2, RW, 16, false));
        y += kHdrH + kHdrGap;
        // Audio + video virtual device drivers (install / remove / repair)
        // live in one dialog: the page has no room for six more buttons.
        g_btnGpuRestart = CreateWindow(L"BUTTON", L"Restart graphics driver", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, CX, y, RW, kBtnH, hw, nullptr, h, nullptr);
        g_setCtrls.push_back(g_btnGpuRestart);
        g_btnDrvDlg = CreateWindow(L"BUTTON", L"Virtual device drivers\u2026", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, RX, y, RW, kBtnH, hw, nullptr, h, nullptr);
        g_setCtrls.push_back(g_btnDrvDlg); y += kBtnH + kRowGap;
        // Camera service: a wedged Frame Server is the documented cause of
        // "camera not responding", and only an administrator may restart it.
        g_btnFsReset = CreateWindow(L"BUTTON", L"Reset Frame Server", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, CX, y, RW, kBtnH, hw, nullptr, h, nullptr);
        g_setCtrls.push_back(g_btnFsReset);
        g_setCtrls.push_back(pageLabel(L"Restarts Windows' camera service (admin)", RX, y + 5, RW, 18, false));
        y += kBtnH + kRowGap;
        // System specs + diagnostics live in their own dialogs: one row, one grid.
        g_btnSpecShow = CreateWindow(L"BUTTON", L"Show system specs\u2026", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, CX, y, RW, kBtnH, hw, nullptr, h, nullptr);
        g_setCtrls.push_back(g_btnSpecShow);
        g_btnDiagShow = CreateWindow(L"BUTTON", L"Show diagnostics\u2026", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, RX, y, RW, kBtnH, hw, nullptr, h, nullptr);
        g_setCtrls.push_back(g_btnDiagShow);
    }

    setCheck(g_nr, true);
    setCheck(g_echo, true);
    // Filter/lens strengths: full intensity overwhelms; 80/60 is the demo
    // sweet spot (combos default to "none" = bypass, so this only stages).
    goldSliderSet(g_filterStr, 80);
    goldSliderSet(g_lensStr, 60);
    setCheck(g_confirmQuitChk, g_confirmQuit != 0);
    setCheck(g_setKeepPowerChk, g_keepPowered); // prefs v12
    // Read, not remembered: the Run value Windows will use is the state, so
    // removing the entry from Task Manager -> Startup shows up as unticked.
    setCheck(g_startWinChk, autostartOn());
    setCheck(g_startTrayChk, g_startTray != 0); // prefs v14
    syncDeviceChecks(); // reflect the persisted v6 on/off switches
    fillAudioDevs(g_micSrc, g_spkSrc);
    // Restore the picked devices (names survive rescans/replugs; unknown
    // names fall back to index 0 inside goldComboSelectText).
    if (!g_micSave.empty()) goldComboSelectText(g_micSrc, g_micSave);
    if (!g_spkSave.empty()) goldComboSelectText(g_spkSrc, g_spkSave);
    setCheck(g_monChk, g_monitorMic); // monitor opt-in reflects prefs v9
    updateCableButton();
    warnIfCableDefault();
    // Reflect saved prefs in the Settings dropdowns.
    goldComboSetSel(g_closeBehav, g_trayBehavior >= 0 && g_trayBehavior <= 2 ? g_trayBehavior : 0);
    goldComboSetSel(g_instMode, g_instanceMode == 1 ? 1 : 0);
    goldComboSetSel(g_uiSize, g_uiScalePct == 100 ? 1 : g_uiScalePct == 125 ? 2 :
        g_uiScalePct == 150 ? 3 : g_uiScalePct == 200 ? 4 : 0);

    // Built-ins first (the combo + engine both reference them below).
    for (int i = 0; i < 3; ++i) g_builtinBg[i] = makeBuiltinBg(i);
    // Restore the saved background: built-in, custom file (if still there),
    // or nothing (Replace falls back to blur). A lost custom file drops to
    // Emerald Studio so Replace mode always has something to show.
    if (g_bgSel < 0 || g_bgSel > 4) g_bgSel = 0;
    if (g_bgSel <= 2) {
        g_bgImage = g_builtinBg[g_bgSel];
    } else if (g_bgSel == 3) {
        gtx::Image img = g_bgPath.empty() ? gtx::Image{} : gtx::loadImageFileW(g_bgPath);
        if (!img.empty()) g_bgImage = img;
        else { g_bgPath.clear(); g_bgSel = 0; g_bgImage = g_builtinBg[0]; }
    }
    goldComboSetSel(g_bgSrc, g_bgSel);
    if (!g_wmPath.empty()) {
        gtx::Image img = gtx::loadImageFileW(g_wmPath);
        if (!img.empty()) {
            g_wmImage = img;
            SetWindowText(g_wmBtn, (L"Watermark: " + baseName(g_wmPath)).c_str());
        } else g_wmPath.clear();
    }
    goldSliderSet(g_wmOp, g_wmOpSave);
    goldSliderSet(g_wmSz, g_wmSzSave);
    // Watermark text: render the saved string once (fonts are not persisted)
    // and show it in the field. A string too long to render at the reference
    // size is dropped rather than left silently invisible.
    if (!g_wmText.empty()) {
        g_wmTextImage = renderWatermarkText(g_wmText);
        if (!g_wmTextImage.empty()) {
            g_wmTextLoading = true;
            SetWindowTextW(g_wmTextEdit, g_wmText.c_str());
            g_wmTextLoading = false;
        } else g_wmText.clear();
    }

    // List every camera Windows can open: DirectShow devices first (real
    // names, incl. virtual cameras like OBS), then VFW drivers, then fallback.
    fillCameraDevs();

    g_inst = h; g_mainWnd = hw;
    // Top-level hidden window (NOT a WS_CHILD of hw): a child capture
    // window stalls whenever the main window is minimized or hidden to the
    // tray, so the camera "lost control" the moment the app left the screen.
    // Decoupled, the driver streams regardless of our visibility; the window
    // is never shown (frames arrive via camStreamCb, not on-screen preview).
    g_cap = capCreateCaptureWindow(L"cap", WS_POPUP, 0, 0, 32, 32, nullptr, 1);
    if (g_cap) {
        // The frame lock must exist before any producer can call into it.
        InitializeCriticalSection(&g_camCs);
        g_camCsInit = true;
        // Connect ONLY the VFW driver the selection actually names. The old
        // code fell back to driver 0 (then tried every driver) when a
        // DirectShow camera was selected, so a second, unrelated camera could
        // feed the preview while the dropdown said something else.
        int startIdx = vfwIndexOf(goldComboTextW(g_camSrc));
        if (startIdx < 0) {
            actLog(L"startup: selection is not a VFW driver - VFW capture stays disconnected");
        } else if (!vfwConnectRetry(startIdx, 3, 200)) {
            // Keep the window: it is still usable for any later VFW pick.
            actLog(L"startup: VFW driver #%d refused the connect", startIdx);
        } else {
            vfwStartStream();
        }
    }

    showPage(0);
    actLog(L"start mic=%d spk=%d cam=%d", g_micOn ? 1 : 0, g_spkOn ? 1 : 0, g_camOn ? 1 : 0);
    setStatus(true, L"Ready \u2014 no errors");
    // Global mute hotkeys (mic F3 / speaker F2 unless Settings says
    // otherwise). Registered on the main window so they fire even hidden; a
    // chord another app owns falls back to a free neighbour instead of leaving
    // the mute key dead for the session.
    std::wstring hotNote;
    hotkeyStartup(hw, &hotNote);
    hotkeyShowCur(); // Settings always names the binding actually registered
    {
        wchar_t mb[64]; hotkeyName(mb, 64);
        wchar_t sb[64]; spkHotkeyName(sb, 64);
        actLog(L"hotkeys mic=%ls spk=%ls", mb, sb);
    }
    // UI FIRST, camera second: ShowWindow used to run after the initial
    // switchCameraSelection(), so a camera that blocks in MF/KS activation
    // (measured at launch: mfksproxy waiting on the KS proxy) kept the window
    // from ever appearing. The open is now posted to the message loop.
    // Everything is built in design pixels; grow the controls to the real
    // scale once, before the first paint (see scaleChildren).
    scaleChildren(hw);
    const bool anyDump = dumpRun;
    if (anyDump) { // layout check: write it out and leave
        // Only when asked: a plain --layout-dump must not pay for three dialog
        // opens (system specs reads WMI) on its way out.
        const bool wantDialogs = !g_dialogDumpPath.empty() || !g_dialogShotDir.empty();
        if (g_layoutDumpPath.empty() || g_dpiSteps.empty()) {
            if (!g_layoutDumpPath.empty()) dumpLayout(hw, g_layoutDumpPath);
            if (wantDialogs) dumpDialogs(hw);
            return 0;
        }
        // Each step wants the DPI to decide, so the saved Interface size is not
        // part of the measurement (it would only mirror this machine's prefs).
        g_uiScalePct = 0;
        MONITORINFO mi{}; mi.cbSize = sizeof mi;
        RECT sug{ 0, 0, S(1120), S(680) };
        if (g_openMonitor && GetMonitorInfoW(g_openMonitor, &mi)) {
            sug.left = mi.rcWork.left;
            sug.top = mi.rcWork.top;
            sug.right = sug.left + S(1120);
            sug.bottom = sug.top + S(680);
        }
        for (int dpi : g_dpiSteps) {
            SendMessageW(hw, WM_DPICHANGED, MAKEWPARAM(dpi, dpi), (LPARAM)&sug);
            dumpLayout(hw, g_layoutDumpPath + L"." + std::to_wstring(dpi));
        }
        if (!g_dialogDumpPath.empty() || !g_dialogShotDir.empty()) dumpDialogs(hw);
        return 0;
    }
    // Start minimized in the system tray (prefs v14): the window is never
    // shown, so there is no flash and no taskbar button, and the icon (up below)
    // is the way in. Everything else is a normal run - timers, hotkeys and the
    // virtual devices work while hidden, exactly as after a hide to the tray.
    // A sign-in launch can reach this line before Explorer's notification area
    // exists, so the add is retried for a few seconds (timer 4, never a wait
    // loop): a window in the user's face is the opposite of what this option
    // asks for. The window is NOT shown while the retries run - it stays hidden
    // until the icon is up, and appears only if they all fail, because no icon
    // means no way back.
    const bool startInTray = g_startTray != 0 && startTrayBegin(hw, show);
    if (startInTray) {
        ShowWindow(hw, SW_HIDE);
        trayHiddenNote(hw, L"startup");
        actLog(L"startup: hidden in the system tray (Settings: start minimized)");
    } else if (!g_startTray) {
        ShowWindow(hw, show);
    }
    SetTimer(hw, 1, 1000 / camPreset().fps, nullptr);
    // A DirectShow (or test-pattern) initial selection renders from launch.
    if (vfwIndexOf(goldComboTextW(g_camSrc)) < 0) PostMessage(hw, WM_OPENCAM, 0, 0);
    // Say the fallback AFTER the camera line, which used to erase it before
    // anyone could read which chord is live.
    if (!hotNote.empty()) {
        auto* p = new std::wstring(hotNote);
        if (!PostMessage(hw, WM_HOTNOTE, 0, (LPARAM)p)) delete p;
    }
    // Permanent tray icon (Broadcast-style): the mic/speaker/camera toggles
    // plus Show/Quit live here, so the icon exists from launch — not only
    // while the window hides in the tray. Removed once, at WM_DESTROY.
    trayEnsure(hw);
    // Ask about the machine-wide camera registration, but only on a window the
    // user can see. When this launch is hidden to the tray (or started
    // minimized) the offer stays pending and WM_SHOWWINDOW releases it the
    // first time the window is opened. Declining persists (prefs v7).
    g_setupOfferPending = setupMissing && !g_setupAskDismissed;
    if (g_setupOfferPending) PostMessage(hw, WM_SETUPOFFER, 0, 0);
    // Publish the Media Foundation virtual camera. Chromium-based browsers
    // enumerate MF devices before DirectShow ones, so this is the camera a
    // site opens without the user picking one; it serves the same bus as the
    // DirectShow filter (NV12, 1080p first). Ensure runs on its own thread:
    // MFCreateVirtualCamera::Start talks to the Frame Server and must not
    // delay the window appearing.
    std::thread([hw] {
        ensureMultiAppCameraMode();
        HMODULE mf = LoadLibraryW(L"ZanpharVcamMF.dll");
        if (!mf) {
            wchar_t exe[MAX_PATH]{};
            GetModuleFileName(nullptr, exe, MAX_PATH);
            wchar_t* bs = wcsrchr(exe, L'\\');
            std::wstring p = bs ? std::wstring(exe, bs + 1) + L"ZanpharVcamMF.dll"
                                : L"ZanpharVcamMF.dll";
            mf = LoadLibraryW(p.c_str());
        }
        if (!mf) return;
        typedef HRESULT (STDAPICALLTYPE *POp)();
        HRESULT hr = E_FAIL;
        if (POp ens = (POp)GetProcAddress(mf, "EnsureZanpharMFCamera")) hr = ens();
        FreeLibrary(mf);
        if (SUCCEEDED(hr))
            actLog(L"MF virtual camera registered for browsers");
        else if (hr == E_NOTIMPL)
            actLog(L"MF virtual camera unavailable (pre-Win11)");
        else actLog(L"MF virtual camera ensure hr=%08lx", hr);
    }).detach();
    s_taskbarMsg = RegisterWindowMessage(L"TaskbarCreated");
    MSG msg;
    while (GetMessage(&msg, nullptr, 0, 0)) { TranslateMessage(&msg); DispatchMessage(&msg); }
    return 0;
}
