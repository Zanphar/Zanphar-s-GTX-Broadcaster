// Shared-memory bus: the app publishes its processed output frame here;
// the camera DLLs (Media Foundation virtual camera, DirectShow source filter)
// serve it to Camera / WhatsApp / Chrome / OBS as a plain webcam.
// Fixed max size (no resize protocol): header + 1920x1080 RGB24 top-down.
//
// Two namespaces, because the consumers do not run where the app runs:
//  * "Global\..." is what Frame Server needs. Frame Server hosts the MF
//    virtual camera in session 0 as LocalService, so a section created in the
//    user's session is invisible to it (every frame would look idle/black).
//  * The plain name is a session-local fallback for same-session DirectShow
//    consumers when no privileged process is around to create the global one.
// Only a privileged process (Frame Server / an elevated run) may create in the
// global namespace, so readers create-or-open and the app attaches to whatever
// exists, preferring the global one.
#pragma once
#include <windows.h>
#include <sddl.h>
#include <cstdint>

namespace vcam_shm {

// Friendly name both camera DLLs publish (the MF one shows up with
// " (Windows Virtual Camera)" appended). app_win32.cpp keeps any device with
// this name out of its own capture list, because it is this app's OUTPUT, so
// the name lives here instead of being retyped in three places.
constexpr wchar_t kCameraName[] = L"Zanphar Broadcaster Camera";

constexpr wchar_t kMapNameGlobal[] = L"Global\\ZanpharGTXBroadcasterCam";
constexpr wchar_t kMutexNameGlobal[] = L"Global\\ZanpharGTXBroadcasterCamMtx";
constexpr wchar_t kMapName[] = L"ZanpharGTXBroadcasterCam";
constexpr wchar_t kMutexName[] = L"ZanpharGTXBroadcasterCamMtx";
constexpr uint32_t kMagic = 0x4356545A; // 'ZTVC' little-endian
// v2 adds reader leases (below). The bump is deliberate: a DLL built against
// v1 refuses the frame, so any consumer that IS serving frames is guaranteed
// to be a build that also pings - the app may then trust "no readers" and
// release the physical camera. All three artifacts ship together.
constexpr uint32_t kVersion = 2;
constexpr int kMaxW = 1920, kMaxH = 1080;
constexpr size_t kMaxPx = (size_t)kMaxW * kMaxH * 3;

struct Header {
    uint32_t magic;   // kMagic
    uint32_t version; // kVersion
    int32_t w, h;     // frame size (RGB24 top-down follows)
    uint32_t seq;     // increments per published frame
    uint32_t tick;    // GetTickCount at publish (staleness check)
};

constexpr size_t kMapSize = sizeof(Header) + kMaxPx;

// DACL for the bus: SYSTEM + LOCAL SERVICE (Frame Server) + the interactive
// user (the app, and browsers/OBS running in the user's session). Without
// this, a section created inside Frame Server would be unopenable by the app
// and the camera would stay black for a completely different reason.
inline SECURITY_ATTRIBUTES* secAttrs() {
    static SECURITY_ATTRIBUTES sa{};
    static bool ready = false;
    if (!ready) {
        PSECURITY_DESCRIPTOR sd = nullptr;
        ConvertStringSecurityDescriptorToSecurityDescriptorW(
            L"D:(A;;GA;;;SY)(A;;GA;;;LS)(A;;GA;;;IU)", SDDL_REVISION_1, &sd, nullptr);
        sa.nLength = sizeof(sa);
        sa.lpSecurityDescriptor = sd;
        sa.bInheritHandle = FALSE;
        ready = true;
    }
    return &sa;
}

// ---- reader leases -------------------------------------------------------
// The bus is one-way (app -> consumers), so the app cannot tell whether
// anybody is watching its virtual camera. That matters because the PHYSICAL
// webcam takes exactly one streaming client: the app must hold it only while
// something needs frames, and let go when nobody does. Consumers therefore
// announce themselves in a second, tiny section and refresh a lease while they
// are actually pulling frames. A lease older than kReaderLeaseMs is ignored, so
// a crashed consumer cannot pin the camera forever.
constexpr wchar_t kReaderMapNameGlobal[] = L"Global\\ZanpharGTXBroadcasterCamReaders";
constexpr wchar_t kReaderMapName[] = L"ZanpharGTXBroadcasterCamReaders";
constexpr uint32_t kReaderMagic = 0x5256545A; // 'ZTVR' little-endian
constexpr uint32_t kReaderVersion = 1;
constexpr int kMaxReaders = 16;
constexpr DWORD kReaderLeaseMs = 2500;

struct ReaderSlot {
    uint32_t pid;  // 0 = free slot
    uint32_t tick; // GetTickCount at the last served frame
};
struct ReaderHeader {
    uint32_t magic;
    uint32_t version;
    uint32_t reserved[2];
    ReaderSlot slots[kMaxReaders];
};
constexpr size_t kReaderMapSize = sizeof(ReaderHeader);

inline HANDLE readerOpen(const wchar_t* name) {
    HANDLE h = OpenFileMapping(FILE_MAP_WRITE, FALSE, name);
    if (!h)
        h = CreateFileMappingW(INVALID_HANDLE_VALUE, secAttrs(),
            PAGE_READWRITE, 0, (DWORD)kReaderMapSize, name);
    return h;
}

// Called by a camera DLL whenever it has just handed a sample to a consuming
// graph (DirectShow Receive / MF delivery). Throttled: at most every 400 ms.
inline void readerPing() {
    static DWORD last = 0;
    DWORD now = GetTickCount();
    if (last && (DWORD)(now - last) < 400) return;
    last = now;
    static ReaderHeader* view = nullptr;
    static HANDLE map = nullptr;
    if (!view) {
        // Global first (Frame Server / session 0), then the session-local
        // fallback for a same-session DirectShow consumer.
        const wchar_t* names[2] = { kReaderMapNameGlobal, kReaderMapName };
        for (const wchar_t* n : names) {
            HANDLE h = readerOpen(n);
            if (!h) continue;
            void* v = MapViewOfFile(h, FILE_MAP_WRITE, 0, 0, kReaderMapSize);
            if (!v) { CloseHandle(h); continue; }
            map = h; view = (ReaderHeader*)v;
            break;
        }
    }
    if (!view) return;
    if (view->magic != kReaderMagic || view->version != kReaderVersion) {
        // First user of a fresh section. Benign race: both sides write the
        // same constants, and a slot wiped here re-appears within 400 ms.
        view->magic = kReaderMagic;
        view->version = kReaderVersion;
        for (int i = 0; i < kMaxReaders; ++i) {
            view->slots[i].pid = 0; view->slots[i].tick = 0;
        }
    }
    uint32_t pid = (uint32_t)GetCurrentProcessId();
    for (int i = 0; i < kMaxReaders; ++i)
        if (view->slots[i].pid == pid) { view->slots[i].tick = now; return; }
    for (int i = 0; i < kMaxReaders; ++i)
        if (view->slots[i].pid == 0 ||
                (DWORD)(now - view->slots[i].tick) > kReaderLeaseMs) {
            view->slots[i].pid = pid;
            view->slots[i].tick = now;
            return;
        }
}

// App side: how many processes are pulling frames right now (0 = idle).
inline int readerCount() {
    static ReaderHeader* views[2] = {};
    static HANDLE maps[2] = {};
    static DWORD nextOpen = 0;
    DWORD now = GetTickCount();
    if ((!views[0] || !views[1]) && (!nextOpen || (DWORD)(now - nextOpen) > 2000)) {
        nextOpen = now;
        const wchar_t* names[2] = { kReaderMapNameGlobal, kReaderMapName };
        for (int i = 0; i < 2; ++i) {
            if (views[i]) continue;
            HANDLE h = OpenFileMapping(FILE_MAP_READ, FALSE, names[i]);
            if (!h) continue;
            void* v = MapViewOfFile(h, FILE_MAP_READ, 0, 0, kReaderMapSize);
            if (!v) { CloseHandle(h); continue; }
            maps[i] = h; views[i] = (ReaderHeader*)v;
        }
    }
    int n = 0;
    for (int i = 0; i < 2; ++i) {
        if (!views[i] || views[i]->magic != kReaderMagic) continue;
        for (int s = 0; s < kMaxReaders; ++s)
            if (views[i]->slots[s].pid &&
                    (DWORD)(now - views[i]->slots[s].tick) <= kReaderLeaseMs)
                ++n;
    }
    return n;
}

} // namespace vcam_shm
