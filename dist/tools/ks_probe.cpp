// ks_probe: does the camera answer below the Windows Camera Frame Server?
//
// Media Foundation and DirectShow both sit on the Frame Server proxy on
// Windows 11, so when that service cannot start it is not obvious whether the
// camera driver is healthy. This asks the driver directly: for every camera
// interface class it lists the interfaces belonging to the camera, tries to
// open each one and, for the capture pin, asks for its pin counts. A driver
// that answers here is fine and the fault is above it.
//
// Usage: ks_probe.exe [instance-substring]
//        ks_probe.exe "<raw device interface path>"   open exactly that link
// Exit: 0 = every interface opened, 5 = nothing matched, 6 = an open failed
#define UNICODE
#define _UNICODE
#define WIN32_LEAN_AND_MEAN
#define WINVER 0x0A00
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <winioctl.h>
#include <cfgmgr32.h>
#include <initguid.h>
#include <ks.h>
#include <ksmedia.h>
#include <cstdio>
#include <string>

// MinGW's ks libraries do not always export these; define them locally.
static const GUID kKsCategoryCapture = {0x65e8773d, 0x8f56, 0x11d0,
    {0xa3, 0xb9, 0x00, 0xa0, 0xc9, 0x22, 0x31, 0x96}};
static const GUID kKsCategoryVideoCamera = {0xe5323777, 0xf976, 0x4f5b,
    {0x9b, 0x55, 0xb9, 0x46, 0x99, 0xc4, 0x6e, 0x44}};
static const GUID kKsCategoryRender = {0x65e8773e, 0x8f56, 0x11d0,
    {0xa3, 0xb9, 0x00, 0xa0, 0xc9, 0x22, 0x31, 0x96}};
static const GUID kKsCategoryVideo = {0xcc7bfb41, 0xf175, 0x11d1,
    {0xa3, 0x92, 0x00, 0xe0, 0x29, 0x1f, 0x39, 0x59}};
static const GUID kKsPropSetIdPin = {0x8c134960, 0x51ad, 0x11cf,
    {0x87, 0x8a, 0x94, 0xf8, 0x01, 0xc1, 0xe5, 0xa3}};

#ifndef FILE_DEVICE_KS
#define FILE_DEVICE_KS 0x0000002f
#endif
#ifndef IOCTL_KS_PROPERTY
#define IOCTL_KS_PROPERTY CTL_CODE(FILE_DEVICE_KS, 0, METHOD_NEITHER, FILE_ANY_ACCESS)
#endif

struct IfaceKind { const GUID* guid; const char* name; };
static const IfaceKind kKinds[] = {
    {&kKsCategoryCapture, "capture"},
    {&kKsCategoryVideoCamera, "video-camera"},
    {&kKsCategoryRender, "render"},
    {&kKsCategoryVideo, "video"},
};

static volatile LONG g_step = 0;
static DWORD WINAPI watchdog(LPVOID) {
    for (int i = 1; i <= 15; ++i) {
        Sleep(1000);
        printf("[wd] %2ds step=%ld\n", i, (long)g_step);
        fflush(stdout);
    }
    printf("[wd] blocked past 15s - aborting\n");
    fflush(stdout);
    ExitProcess(3);
}
static std::wstring widen(const char* s) {
    wchar_t b[512] = {};
    MultiByteToWideChar(CP_UTF8, 0, s, -1, b, 511);
    return b;
}
static bool containsCI(const std::wstring& hay, const std::wstring& needle) {
    std::wstring a = hay, b = needle;
    for (auto& c : a) c = towlower(c);
    for (auto& c : b) c = towlower(c);
    return a.find(b) != std::wstring::npos;
}
// One open attempt, reported with its timing so a blocking driver is obvious.
static bool tryOpen(const std::wstring& path, bool queryPins) {
    DWORD t = GetTickCount();
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                           OPEN_EXISTING, 0, nullptr);
    DWORD e = GetLastError();
    DWORD ms = GetTickCount() - t;
    if (h == INVALID_HANDLE_VALUE) {
        printf("    open FAILED err=%lu in %lu ms\n", e, ms);
        return false;
    }
    printf("    open ok in %lu ms\n", ms);
    if (queryPins) {
        KSPROPERTY prop{};
        KSPIN_CINSTANCES pins{};
        struct { KSPROPERTY p; KSPIN_CINSTANCES c; } in{};
        in.p.Set = kKsPropSetIdPin;
        in.p.Id = KSPROPERTY_PIN_CINSTANCES;
        in.p.Flags = KSPROPERTY_TYPE_GET;
        DWORD bytes = 0;
        BOOL ok = DeviceIoControl(h, IOCTL_KS_PROPERTY, &in, sizeof(in), &in,
                                  sizeof(in), &bytes, nullptr);
        printf("    PIN_CINSTANCES ok=%d err=%lu pins=%lu\n", (int)ok, GetLastError(),
               (unsigned long)in.c.PossibleCount);
        (void)prop; (void)pins;
    }
    CloseHandle(h);
    return true;
}

int main(int argc, char** argv) {
    CreateThread(nullptr, 0, watchdog, nullptr, 0, nullptr);
    std::wstring want = argc > 1 ? widen(argv[1]) : L"vid_048e";

    // Raw-path mode: open exactly this link, nothing enumerated in between.
    if (!want.empty() && want[0] == L'\\') {
        printf("raw: %ls\n", want.c_str());
        return tryOpen(want, false) ? 0 : 6;
    }

    g_step = 1;
    int matched = 0, failed = 0;
    for (const auto& kind : kKinds) {
        ULONG len = 0;
        if (CM_Get_Device_Interface_List_SizeW(&len, (LPGUID)kind.guid, nullptr,
                CM_GET_DEVICE_INTERFACE_LIST_PRESENT) != CR_SUCCESS || !len)
            continue;
        std::wstring list(len, L'\0');
        if (CM_Get_Device_Interface_ListW((LPGUID)kind.guid, nullptr, &list[0],
                len, CM_GET_DEVICE_INTERFACE_LIST_PRESENT) != CR_SUCCESS)
            continue;
        for (size_t off = 0; off < list.size();) {
            std::wstring path = list.c_str() + off;
            if (path.empty()) break;
            off += path.size() + 1;
            if (!containsCI(path, want)) continue;
            ++matched;
            printf("%s: %ls\n", kind.name, path.c_str());
            if (!tryOpen(path, kind.guid == &kKsCategoryCapture)) ++failed;
        }
    }
    g_step = 2;
    printf("matched=%d failed=%d\n", matched, failed);
    if (!matched) { printf("RESULT: FAIL - no camera interface found for '%ls'\n", want.c_str()); return 5; }
    if (failed) { printf("RESULT: FAIL - %d interface(s) did not open\n", failed); return 6; }
    printf("RESULT: PASS - every camera interface answered without the Frame Server\n");
    return 0;
}
