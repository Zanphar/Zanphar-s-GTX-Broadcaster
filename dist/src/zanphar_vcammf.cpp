// ZanpharVcamMF: MediaFoundation virtual-camera media source
// ("Zanphar Broadcaster Camera").
//
// Why this exists: modern Chromium/Edge enumerate cameras through
// MediaFoundation only. Our DirectShow filter is invisible to them
// (proven: MFEnumDeviceSources lists 1 camera, the real webcam;
// Chromium enumerateDevices shows 1 videoinput), so Messenger can never
// select it. This IMFMediaSource, registered via MFCreateVirtualCamera
// (Windows 11, per-user, System lifetime), serves the SAME shared-memory
// bus as the DirectShow filter, as NV12 — the format MF/Chromium prefer.
//
// Hand-rolled COM (no ATL/WRL: MinGW has no base classes), mirroring the
// DirectShow filter's behavior: 1280x720 / 640x480 @30fps NV12, black
// frames when the app isn't running or its frame is stale, per-user
// HKCU COM registration (no admin needed).
#define UNICODE
#define _UNICODE
#include <windows.h>
#include <aclapi.h>
#include <sddl.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfobjects.h>
#include <mferror.h>
#include <cstdlib>
// NOTE 3: ks.h's IKsControl block is unreachable in this MinGW setup, so
// the interface is hand-declared (exact SDK layout) in vcammf_if.h.
// NOTE: no mfvirtualcamera.h in MinGW — IMFVirtualCamera is driven through
// its vtable (documented layout) via MFCreateVirtualCamera from
// mfsensorgroup.dll, loaded dynamically (Win11+ only).
// NOTE 2: MinGW's IMFMediaEventGenerator/IMFMediaEventQueue declarations
// order the methods wrong (GetEvent first). The true SDK order is
// BeginGetEvent, EndGetEvent, GetEvent, QueueEvent — see vcammf_if.h, which
// is the layout this DLL and its tools use everywhere.
#include <vector>
#include <deque>
#include <algorithm>
#include <string>
#include <wchar.h>
#include <new>
#include "vcam_shm.h"
#include "vcammf_if.h"
#include "crash_report.h" // faults in here kill the HOST process (Frame Server)

// {9C4E3A1F-7B2D-4E6A-8F1C-3D5A7B9E2C04}
// ---- host diagnostics (opt-in) ----
// This DLL runs inside Frame Server, where stderr goes nowhere, so a file log
// is the only way to see what the host actually asked for and returned. It is
// recorded only while the same trace flag the DirectShow filter uses exists:
// create C:\ProgramData\ZanpharGTXBroadcast\trace.on, reproduce the failed
// start, read vcam-host.log, delete the flag. Without it no file is opened and
// a normal camera open writes nothing.
#include <cstdarg>
static bool mfTraceOn() {
    static volatile LONG s_checked = 0; // tick of the last probe (ms)
    static volatile LONG s_on = 0;
    DWORD now = GetTickCount();
    LONG last = (LONG)now;
    // Re-checked every half second: deleting the flag stops the recording at
    // once, and while it is absent this costs two attribute lookups a second.
    if ((int32_t)((uint32_t)now - (uint32_t)s_checked) >= 500 || !s_checked) {
        s_checked = last;
        s_on = GetFileAttributesW(L"C:\\ProgramData\\ZanpharGTXBroadcast\\trace.on") !=
                INVALID_FILE_ATTRIBUTES ? 1 : 0;
    }
    return s_on != 0;
}
static void vlog(const char* fmt, ...) {
    if (!mfTraceOn()) return;
    char line[1024];
    va_list ap; va_start(ap, fmt);
    vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    SYSTEMTIME st; GetLocalTime(&st);
    char full[1200];
    snprintf(full, sizeof(full), "%02d:%02d:%02d.%03d [%lu] %s\r\n",
        st.wHour, st.wMinute, st.wSecond, st.wMilliseconds,
        (unsigned long)GetCurrentProcessId(), line);
    static const wchar_t* paths[2] = {
        L"C:\\ProgramData\\Zanphar\\GTXBroadcaster\\vcam-host.log",
        L"C:\\Windows\\Temp\\vcam-host.log" };
    for (int i = 0; i < 2; ++i) {
        HANDLE h = CreateFileW(paths[i], FILE_APPEND_DATA,
            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS,
            FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            DWORD written = 0;
            WriteFile(h, full, (DWORD)strlen(full), &written, nullptr);
            CloseHandle(h);
            return;
        }
    }
}

// ---- handshake flight recorder ----
// Every event-generator and control entry point logs here, so a client that
// stops half way through the handshake (measured: SetMediaType, then a wait
// that never becomes Start) leaves the exact last call it made.
static const char* evName(MediaEventType t) {
    switch (t) {
    case MENewStream: return "MENewStream";
    case MEUpdatedStream: return "MEUpdatedStream";
    case MESourceStarted: return "MESourceStarted";
    case MEStreamStarted: return "MEStreamStarted";
    case MESourceStopped: return "MESourceStopped";
    case MEStreamStopped: return "MEStreamStopped";
    case MESourcePaused: return "MESourcePaused";
    case MEStreamPaused: return "MEStreamPaused";
    case MEMediaSample: return "MEMediaSample";
    case MEEndOfStream: return "MEEndOfStream";
    case MEEndOfPresentation: return "MEEndOfPresentation";
    default: return "ME?";
    }
}
static const char* ssName(MF_STREAM_STATE s) {
    switch (s) {
    case MF_STREAM_STATE_STOPPED: return "STOPPED";
    case MF_STREAM_STATE_PAUSED: return "PAUSED";
    case MF_STREAM_STATE_RUNNING: return "RUNNING";
    }
    return "?";
}
static LONG g_srcSeq = 0, g_stmSeq = 0;
// Plain KSPROPERTY header: ks.h keeps IKsControl out of reach in this build,
// but the layout (Set, Id, Flags) is public and stable.
struct KsPropHead { GUID Set; ULONG Id; ULONG Flags; };
static void logKs(const char* what, const char* tag, unsigned id, void* prop,
        ULONG propLen, ULONG dataLen, ULONG* retBytes) {
    if (retBytes) *retBytes = 0;
    if (!prop || propLen < sizeof(KsPropHead)) {
        vlog("%s#%u %s propLen=%lu -> 0xC00000BB (short header)", tag, id,
            what, (unsigned long)propLen);
        return;
    }
    const KsPropHead* h = (const KsPropHead*)prop;
    wchar_t* s = nullptr;
    StringFromIID(h->Set, &s);
    vlog("%s#%u %s set=%ls id=%lu flags=%lx data=%lu -> 0xC00000BB", tag, id,
        what, s ? s : L"?", (unsigned long)h->Id, (unsigned long)h->Flags,
        (unsigned long)dataLen);
    if (s) CoTaskMemFree(s);
}

static const GUID CLSID_ZanpharMFSource = { 0x9c4e3a1f, 0x7b2d, 0x4e6a,
    { 0x8f, 0x1c, 0x3d, 0x5a, 0x7b, 0x9e, 0x2c, 0x04 } };
// {B84D2F1A-3E5C-4A7B-9D2E-6F8A0B4C7D21} — the IMFActivate entry point the
// MF virtual-camera engine binds (the source CLSID above stays for direct
// IMFMediaSource consumers like mf_verify).
static const GUID CLSID_ZanpharMFActivator = { 0xb84d2f1a, 0x3e5c, 0x4a7b,
    { 0x9d, 0x2e, 0x6f, 0x8a, 0x0b, 0x4c, 0x7d, 0x21 } };
// MF_VIRTUALCAMERA_PROVIDE_ASSOCIATED_CAMERA_SOURCES (documented in
// mfvirtualcamera.h; MinGW lacks it): F0273718-4A4D-4AC5-A15D-305EB5E90667.
static const GUID kAttrProvideSources = { 0xf0273718, 0x4a4d, 0x4ac5,
    { 0xa1, 0x5d, 0x30, 0x5e, 0xb5, 0xe9, 0x06, 0x67 } };
// MFT_TRANSFORM_CLSID_Attribute: 6821C42B-65A4-4E82-99BC-9A88205ECD0C.
static const GUID kAttrTransformClsid = { 0x6821c42b, 0x65a4, 0x4e82,
    { 0x99, 0xbc, 0x9a, 0x88, 0x20, 0x5e, 0xcd, 0x0c } };
static const wchar_t* kFilterName = vcam_shm::kCameraName;
// MF_DEVICESTREAM_* keys + PINNAME_VIDEO_CAPTURE value, all verified
// against the Windows 10 SDK (mfidl.h/mfapi.h/shared/ksmedia.h) and
// VCamSample's MediaStream::Initialize. The Frame Server reads these from
// GetStreamAttributes during IMFVirtualCamera::Start.
static const GUID kAttrStreamCategory = { 0x2939e7b8, 0xa62e, 0x4579,
    { 0xb6, 0x74, 0xd4, 0x07, 0x3d, 0xfa, 0xbb, 0xba } };
static const GUID kAttrStreamId = { 0x11bd5120, 0xd124, 0x446b,
    { 0x88, 0xe6, 0x17, 0x06, 0x02, 0x57, 0xff, 0xf9 } };
static const GUID kAttrFrameserverShared = { 0x1cb378e9, 0xb279, 0x41d4,
    { 0xaf, 0x97, 0x34, 0xa2, 0x43, 0xe6, 0x83, 0x20 } };
static const GUID kAttrFramesourceTypes = { 0x17145fd1, 0x1b2b, 0x423c,
    { 0x80, 0x01, 0x2b, 0x68, 0x33, 0xed, 0x35, 0x88 } };
static const GUID kPinVideoCapture = { 0xfb6c4281, 0x0353, 0x11d1,
    { 0x90, 0x5f, 0x00, 0x00, 0xc0, 0xcc, 0x16, 0xba } };
// MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK: published by the
// pipeline once Start() really registered the camera. Reading it back is the
// only proof that apps can enumerate us (a successful Start is not).
static const GUID kAttrVidcapLink = { 0x095ea9c4, 0x4079, 0x4af7,
    { 0x83, 0x23, 0x9d, 0xa1, 0xcd, 0xbf, 0xa0, 0xe9 } };

static LONG g_locks = 0, g_objs = 0;
static HINSTANCE g_hInst = nullptr;

struct Offer { int w, h; };
// 1080p first: the bus carries up to 1920x1080, so a client that takes the
// default should get the real frame instead of a 720p downscale. Clients that
// want a smaller size select it (SetCurrentMediaType) and get it scaled.
static const Offer kOffers[] = { {1920,1080}, {1280,720}, {640,480} };
static const int kOfferCount = 3;
static const LONGLONG kFrameDur = 333333; // 30fps in 100ns units

// ---- NV12 conversion: SHM RGB24 (R first) top-down -> NV12 top-down ----
// Y plane full res, UV interleaved half res. BT.601 integer approximation.
static void rgb24ToNV12(const uint8_t* src, int sw, int sh,
        uint8_t* dst, int dw, int dh) {
    // Resample RGB into a full-res temp, then pack NV12 (2x2 UV average).
    static thread_local std::vector<uint8_t> tmp;
    size_t need = (size_t)dw * dh * 3;
    if (tmp.size() < need) tmp.resize(need);
    uint8_t* rgb = tmp.data();
    // Aspect-preserving fit: the bus is 16:9, but this source also offers a
    // 4:3 pin (640x480). Stretching into it squashed faces; letterbox with
    // video black (Y=16, U=V=128) instead. Equal aspects fill the frame, so
    // the 16:9 pin converts exactly as before.
    int fw = dw, fh = dh, fx0 = 0, fy0 = 0;
    if (sw > 0 && sh > 0) {
        double s = std::min(dw / (double)sw, dh / (double)sh);
        fw = std::max(1, (int)(sw * s + 0.5));
        fh = std::max(1, (int)(sh * s + 0.5));
        if (fw > dw) fw = dw;
        if (fh > dh) fh = dh;
        fx0 = ((dw - fw) / 2) & ~1; fy0 = ((dh - fh) / 2) & ~1;
        if (fx0 + fw > dw) fw = dw - fx0;
        if (fy0 + fh > dh) fh = dh - fy0;
    }
    const bool same = (fw == dw && fh == dh && sw == dw && sh == dh);
    if (!same && (fw != dw || fh != dh)) std::fill(rgb, rgb + need, (uint8_t)16);
    // 1080p in / 1080p out: convert the source pixels directly (no resample).
    const uint8_t* px3 = same ? src : rgb;
    for (int y = 0; y < fh; ++y) {
        float sy = (y + .5f) * sh / fh - .5f;
        int y0 = std::clamp((int)sy, 0, sh - 1), y1 = std::min(y0 + 1, sh - 1);
        float fy = std::clamp(sy - y0, 0.f, 1.f);
        for (int x = 0; x < fw; ++x) {
            float sx = (x + .5f) * sw / fw - .5f;
            int x0 = std::clamp((int)sx, 0, sw - 1), x1 = std::min(x0 + 1, sw - 1);
            float fx = std::clamp(sx - x0, 0.f, 1.f);
            const uint8_t* a = src + ((size_t)y0 * sw + x0) * 3;
            const uint8_t* b = src + ((size_t)y0 * sw + x1) * 3;
            const uint8_t* c = src + ((size_t)y1 * sw + x0) * 3;
            const uint8_t* d = src + ((size_t)y1 * sw + x1) * 3;
            uint8_t* o = rgb + ((size_t)(fy0 + y) * dw + (fx0 + x)) * 3;
            for (int k = 0; k < 3; ++k) {
                float v = (a[k]*(1-fx)+b[k]*fx)*(1-fy) + (c[k]*(1-fx)+d[k]*fx)*fy;
                o[k] = (uint8_t)std::clamp(v, 0.f, 255.f);
            }
        }
    }
    uint8_t* yPlane = dst;
    uint8_t* uvPlane = dst + (size_t)dw * dh;
    for (int y = 0; y < dh; ++y) {
        for (int x = 0; x < dw; ++x) {
            const uint8_t* p = px3 + ((size_t)y * dw + x) * 3;
            int R = p[0], G = p[1], B = p[2];
            int Y = (77 * R + 150 * G + 29 * B) >> 8;
            yPlane[(size_t)y * dw + x] = (uint8_t)std::clamp(Y, 0, 255);
            if ((x & 1) == 0 && (y & 1) == 0) {
                // 2x2 average for the shared chroma sample.
                int SR = 0, SG = 0, SB = 0;
                for (int dy = 0; dy < 2; ++dy)
                    for (int dx = 0; dx < 2; ++dx) {
                        const uint8_t* q = px3 + ((size_t)(y+dy) * dw + (x+dx)) * 3;
                        SR += q[0]; SG += q[1]; SB += q[2];
                    }
                SR >>= 2; SG >>= 2; SB >>= 2;
                int U = (((-43 * SR - 84 * SG + 127 * SB) >> 8) + 128);
                int V = ((((127 * SR - 106 * SG - 21 * SB)) >> 8) + 128);
                size_t o = ((size_t)(y / 2) * dw) + x;
                uvPlane[o] = (uint8_t)std::clamp(U, 0, 255);
                uvPlane[o + 1] = (uint8_t)std::clamp(V, 0, 255);
            }
        }
    }
}

static HRESULT makeVideoType(int w, int h, IMFMediaType** out) {
    if (!out) return E_POINTER;
    IMFMediaType* t = nullptr;
    HRESULT hr = MFCreateMediaType(&t);
    if (SUCCEEDED(hr)) hr = t->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    if (SUCCEEDED(hr)) hr = t->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
    if (SUCCEEDED(hr)) hr = MFSetAttributeSize(t, MF_MT_FRAME_SIZE, w, h);
    if (SUCCEEDED(hr)) hr = MFSetAttributeRatio(t, MF_MT_FRAME_RATE, 30, 1);
    // Camera-profile matching (e.g. the "FRT<=30" filter our Legacy profile
    // publishes) is evaluated against the frame-rate RANGE attributes, not
    // just MF_MT_FRAME_RATE. Without them the profile matches nothing and the
    // Frame Server rejects Start with E_INVALIDARG before calling our Start.
    if (SUCCEEDED(hr)) hr = MFSetAttributeRatio(t, MF_MT_FRAME_RATE_RANGE_MIN, 30, 1);
    if (SUCCEEDED(hr)) hr = MFSetAttributeRatio(t, MF_MT_FRAME_RATE_RANGE_MAX, 30, 1);
    if (SUCCEEDED(hr)) hr = MFSetAttributeRatio(t, MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
    if (SUCCEEDED(hr)) hr = t->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    if (SUCCEEDED(hr)) hr = t->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT, TRUE);
    if (FAILED(hr)) { if (t) t->Release(); return hr; }
    *out = t;
    return S_OK;
}

class VcamMFSource;

// NOTE: IMFMediaStream reaches this class only through IMyMediaStream2
// (inheriting both directly would make the base ambiguous).
class VcamMFStream : public IMyMediaStream2, public IMFMediaTypeHandler,
    public IMyKsControl, private VcamAttrWatch {
public:
    LONG m_ref = 1;
    unsigned m_id = 0;              // creation order: tells instances apart
    const char* m_tag = "stream";
    VcamMFSource* m_src; // strong ref (cycle broken at Shutdown)
    IMFMediaEventQueue* m_queue = nullptr;
    IMFStreamDescriptor* m_sd = nullptr;
    // One entry per offer: this was a fixed [2] while kOfferCount grew to 3,
    // which wrote past the array and hid the third type from the handler.
    IMFMediaType* m_types[kOfferCount] = {};
    int m_cur = 0; // current type index
    bool m_selected = true;
    bool m_shutdown = false;
    int m_stateSt = 0; // MF_STREAM_STATE mirror (0=stopped,1=paused,2=running)
    // Outstanding RequestSample tokens, oldest first. The frame server can
    // serve several apps from the same source instance and every client
    // requests its own samples: a single slot let one app starve the others.
    std::deque<IUnknown*> m_tokens;
    static const size_t kMaxTokens = 8;
    void clearTokens() {
        for (IUnknown* t : m_tokens) if (t) t->Release();
        m_tokens.clear();
    }

    VcamMFStream(VcamMFSource* s);
    ~VcamMFStream();
    STDMETHODIMP QueryInterface(REFIID id, void** p);
    STDMETHODIMP_(ULONG) AddRef() { return InterlockedIncrement(&m_ref); }
    STDMETHODIMP_(ULONG) Release() {
        LONG n = InterlockedDecrement(&m_ref);
        if (!n) delete this;
        return n;
    }
    // IMFMediaEventGenerator
    STDMETHODIMP BeginGetEvent(IMFAsyncCallback* cb, IUnknown* st) {
        HRESULT hr = m_queue ? m_queue->BeginGetEvent(cb, st) : MF_E_SHUTDOWN;
        vlog("%s#%u BeginGetEvent -> %08lx", m_tag, m_id, hr);
        return hr;
    }
    STDMETHODIMP EndGetEvent(IMFAsyncResult* r, IMFMediaEvent** e) {
        HRESULT hr = m_queue ? m_queue->EndGetEvent(r, e) : MF_E_SHUTDOWN;
        MediaEventType t = (MediaEventType)0;
        if (SUCCEEDED(hr)) {
            if (e && *e) (*e)->GetType(&t);
            else hr = E_POINTER;
        }
        vlog("%s#%u EndGetEvent -> %08lx ev=%s", m_tag, m_id, hr, evName(t));
        return hr;
    }
    STDMETHODIMP GetEvent(DWORD f, IMFMediaEvent** e) {
        HRESULT hr = m_queue ? m_queue->GetEvent(f, e) : MF_E_SHUTDOWN;
        MediaEventType t = (MediaEventType)0;
        if (SUCCEEDED(hr)) {
            if (e && *e) (*e)->GetType(&t);
            else hr = E_POINTER;
        }
        vlog("%s#%u GetEvent(flags=%lx) -> %08lx ev=%s", m_tag, m_id,
            (unsigned long)f, hr, evName(t));
        return hr;
    }
    STDMETHODIMP QueueEvent(MediaEventType t, REFGUID g, HRESULT hr, const PROPVARIANT* v) {
        // True slot 7 on the queue object (see vcammf_if.h for the saga).
        HRESULT q = m_queue ? m_queue->QueueEventParamVar(t, g, hr, v) : MF_E_SHUTDOWN;
        // Samples arrive 30x/s per client: log the first one and then a
        // heartbeat, so the handshake record stays readable (and small).
        static LONG s_samples = 0;
        if (t != MEMediaSample || (InterlockedIncrement(&s_samples) % 60) == 1)
            vlog("%s#%u queue %s status=%08lx -> %08lx", m_tag, m_id, evName(t),
                (unsigned long)hr, q);
        return q;
    }
    // IMFMediaStream
    STDMETHODIMP GetMediaSource(IMFMediaSource** s);
    STDMETHODIMP GetStreamDescriptor(IMFStreamDescriptor** sd);
    STDMETHODIMP RequestSample(IUnknown* token);
    // IMFMediaTypeHandler
    STDMETHODIMP IsMediaTypeSupported(IMFMediaType* t, IMFMediaType** close);
    STDMETHODIMP GetMediaTypeCount(DWORD* n);
    STDMETHODIMP GetMediaTypeByIndex(DWORD i, IMFMediaType** t);
    STDMETHODIMP SetCurrentMediaType(IMFMediaType* t);
    STDMETHODIMP GetCurrentMediaType(IMFMediaType** t);
    STDMETHODIMP GetMajorType(GUID* g);
    // IMFMediaStream2: Frame Server tracks per-stream state here.
    // Declared only; defined after VcamMFSource is complete, because the
    // body has to call into the source (see the definition at the bottom).
    STDMETHODIMP SetStreamState(MF_STREAM_STATE v);
    STDMETHODIMP GetStreamState(MF_STREAM_STATE* v) {
        if (!v) return E_POINTER; *v = (MF_STREAM_STATE)m_stateSt; return S_OK;
    }
    // Attribute store accessor for GetStreamAttributes (keeps the private
    // watch base an implementation detail).
    IMFAttributes* attrStore() {
        return static_cast<IMFAttributes*>(static_cast<VcamAttrWatch*>(this));
    }
    // IKsControl: no kernel-streaming properties on a synthetic stream.
    // Answers STATUS_NOT_SUPPORTED (0xC00000BB), unchanged from before the
    // handshake investigation: the one-at-a-time A/B showed this error code was
    // never what blocked Start (see CHANGES.md), so it is left alone instead of
    // being replaced with a different failure code.
    STDMETHODIMP KsProperty(void* prop, ULONG propLen, void* data, ULONG dataLen,
            ULONG* r) {
        logKs("KsProperty", m_tag, m_id, prop, propLen, dataLen, r);
        return (HRESULT)0xC00000BBL;
    }
    STDMETHODIMP KsMethod(void* m, ULONG mLen, void* data, ULONG dataLen,
            ULONG* r) {
        logKs("KsMethod", m_tag, m_id, m, mLen, dataLen, r);
        return (HRESULT)0xC00000BBL;
    }
    STDMETHODIMP KsEvent(void* e, ULONG eLen, void* data, ULONG dataLen,
            ULONG* r) {
        logKs("KsEvent", m_tag, m_id, e, eLen, dataLen, r);
        return (HRESULT)0xC00000BBL;
    }
    void shutdown();
};

// ---- sensor profiles (hand-rolled; MinGW lacks IMFSensorProfile*) ----
// A single Legacy (<=30fps) profile for stream 0, mirroring VCamSample's
// Legacy entry. The engine reads this collection from the source store
// (MF_DEVICEMFT_SENSORPROFILE_COLLECTION) during Start.
class VcamSensorProfile : public IMySensorProfile {
    LONG m_ref = 1;
    SensorProfileId m_id;
    struct Filter { DWORD stream; std::wstring text; };
    std::vector<Filter> m_filters;
    std::vector<std::wstring> m_blocked;
public:
    VcamSensorProfile(const GUID& type, UINT32 index) {
        m_id.Type = type; m_id.Index = index; m_id.Unused = 0;
    }
    STDMETHODIMP QueryInterface(REFIID id, void** p) override {
        if (!p) return E_POINTER;
        if (id == IID_IUnknown || id == IID_IMySensorProfile) {
            *p = static_cast<IMySensorProfile*>(this);
            AddRef();
            return S_OK;
        }
        *p = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&m_ref); }
    STDMETHODIMP_(ULONG) Release() override {
        LONG n = InterlockedDecrement(&m_ref);
        if (!n) delete this;
        return n;
    }
    STDMETHODIMP GetProfileId(SensorProfileId* id) override {
        if (!id) return E_POINTER;
        *id = m_id;
        return S_OK;
    }
    STDMETHODIMP AddProfileFilter(DWORD streamId, LPCWSTR filter) override {
        Filter f; f.stream = streamId; if (filter) f.text = filter;
        m_filters.push_back(f);
        return S_OK;
    }
    STDMETHODIMP IsMediaTypeSupported(DWORD sid, IMFMediaType* t, BOOL* ok) override {
        if (!ok) return E_POINTER;
        *ok = FALSE;
        if (!t) return S_OK;
        GUID major = GUID_NULL, sub = GUID_NULL;
        if (FAILED(t->GetGUID(MF_MT_MAJOR_TYPE, &major))) return S_OK;
        if (!IsEqualGUID(major, MFMediaType_Video)) return S_OK;
        if (FAILED(t->GetGUID(MF_MT_SUBTYPE, &sub))) return S_OK;
        if (!IsEqualGUID(sub, MFVideoFormat_NV12) &&
                !IsEqualGUID(sub, MFVideoFormat_YUY2)) return S_OK;
        UINT32 w = 0, h = 0;
        if (FAILED(MFGetAttributeSize(t, MF_MT_FRAME_SIZE, &w, &h))) return S_OK;
        if (w < 160 || h < 120 || w > 1920 || h > 1080) return S_OK;
        *ok = TRUE;
        return S_OK;
    }
    STDMETHODIMP AddBlockedControl(LPCWSTR c) override {
        if (c) m_blocked.push_back(c);
        return S_OK;
    }
};

class VcamSensorProfileCollection : public IMySensorProfileCollection {
    LONG m_ref = 1;
    std::vector<IMySensorProfile*> m_items;
public:
    ~VcamSensorProfileCollection() {
        for (auto* p : m_items) if (p) p->Release();
    }
    STDMETHODIMP QueryInterface(REFIID id, void** p) override {
        if (!p) return E_POINTER;
        if (id == IID_IUnknown || id == IID_IMySensorProfileCollection ||
                id == IID_IMySensorProfilesInternal) {
            *p = static_cast<IMySensorProfileCollection*>(this);
            AddRef();
            return S_OK;
        }
        *p = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&m_ref); }
    STDMETHODIMP_(ULONG) Release() override {
        LONG n = InterlockedDecrement(&m_ref);
        if (!n) delete this;
        return n;
    }
    STDMETHODIMP GetProfileCount(UINT32* n) override {
        if (!n) return E_POINTER;
        *n = (UINT32)m_items.size();
        return S_OK;
    }
    STDMETHODIMP GetProfile(UINT32 i, IMySensorProfile** p) override {
        if (!p) return E_POINTER;
        *p = nullptr;
        if (i >= m_items.size()) return E_INVALIDARG;
        *p = m_items[i];
        (*p)->AddRef();
        return S_OK;
    }
    STDMETHODIMP AddProfile(IMySensorProfile* p) override {
        if (!p) return E_POINTER;
        p->AddRef();
        m_items.push_back(p);
        return S_OK;
    }
    STDMETHODIMP FindProfile(const SensorProfileId* id, IMySensorProfile** p) override {
        if (!p) return E_POINTER;
        *p = nullptr;
        if (!id) return E_POINTER;
        for (auto* it : m_items) {
            SensorProfileId cur{};
            if (SUCCEEDED(it->GetProfileId(&cur)) &&
                    IsEqualGUID(cur.Type, id->Type) && cur.Index == id->Index) {
                *p = it;
                (*p)->AddRef();
                return S_OK;
            }
        }
        return MF_E_NOT_FOUND;
    }
    STDMETHODIMP RemoveProfileByIndex(UINT32 i) override {
        if (i >= m_items.size()) return E_INVALIDARG;
        m_items[i]->Release();
        m_items.erase(m_items.begin() + i);
        return S_OK;
    }
    STDMETHODIMP RemoveProfile(const SensorProfileId* id) override {
        if (!id) return E_POINTER;
        for (size_t i = 0; i < m_items.size(); ++i) {
            SensorProfileId cur{};
            if (SUCCEEDED(m_items[i]->GetProfileId(&cur)) &&
                    IsEqualGUID(cur.Type, id->Type) && cur.Index == id->Index) {
                m_items[i]->Release();
                m_items.erase(m_items.begin() + i);
                return S_OK;
            }
        }
        return MF_E_NOT_FOUND;
    }
};

class VcamMFSource : public IMyMediaSource2, public IMyRealTimeClientEx,
    public IMFGetService, public IMyKsControl,
    public IMySampleAllocatorControl, private VcamAttrWatch {
public:
    LONG m_ref = 1;
    unsigned m_id = 0;              // creation order: tells instances apart
    const char* m_tag = "src";
    IMFMediaEventQueue* m_queue = nullptr;
    IMFPresentationDescriptor* m_pd = nullptr;
    VcamMFStream* m_stream = nullptr;
    IUnknown* m_allocator = nullptr; // pipeline-provided (stored, CPU path allocates its own)
    DWORD m_workQueueId = 0;         // set by IMFRealTimeClientEx::SetWorkQueueEx
    HANDLE m_thread = nullptr, m_stopEv = nullptr;
    CRITICAL_SECTION m_cs;
    enum State { Stopped, Started, Paused } m_state = Stopped;
    LONGLONG m_rt = 0;
    int m_n = 0; // frame counter (drift trim)
    bool m_shutdown = false;
    bool m_startedOnce = false;
    std::vector<uint8_t> m_shm;
    int m_shmW = 0, m_shmH = 0;

    VcamMFSource();
    ~VcamMFSource();
    STDMETHODIMP QueryInterface(REFIID id, void** p) {
        if (!p) return E_POINTER;
        vlog("source QI %08lx-%04x-%04x", (unsigned long)id.Data1,
            (unsigned)id.Data2, (unsigned)id.Data3);
        if (id == IID_IUnknown || id == IID_IMFMediaEventGenerator ||
                id == IID_IMFMediaSource) {
            *p = static_cast<IMFMediaSource*>(static_cast<IMFMediaSourceEx*>(this));
            AddRef();
            return S_OK;
        }
        // Frame Server requires these for Start(); direct MF clients
        // (mf_verify, Chrome source reader) work with the base contract.
        if (id == IID_IMFMediaSourceEx) {
            *p = static_cast<IMFMediaSourceEx*>(this);
            AddRef();
            return S_OK;
        }
        // Verified against the SDK headers (not guesses): the Frame Server
        // asks for exactly these two and rejects the camera in Start with
        // E_INVALIDARG when it gets E_NOINTERFACE.
        if (id == IID_IMyMediaSource2) {
            *p = static_cast<IMyMediaSource2*>(this);
            AddRef();
            return S_OK;
        }
        if (id == IID_IMyRealTimeClientEx) {
            *p = static_cast<IMyRealTimeClientEx*>(this);
            AddRef();
            return S_OK;
        }
        if (id == IID_IMFGetService) {
            *p = static_cast<IMFGetService*>(this);
            AddRef();
            return S_OK;
        }
        if (id == IID_IMyKsControl) {
            *p = static_cast<IMyKsControl*>(this);
            AddRef();
            return S_OK;
        }
        if (id == IID_IMySampleAllocatorControl) {
            *p = static_cast<IMySampleAllocatorControl*>(this);
            AddRef();
            return S_OK;
        }
        if (id == IID_IMFAttributes) {
            *p = static_cast<IMFAttributes*>(static_cast<VcamAttrWatch*>(this));
            AddRef();
            return S_OK;
        }
        { // What the engine asks for that we lack: trace log only.
            wchar_t* s = nullptr;
            if (SUCCEEDED(StringFromIID(id, &s))) {
                vlog("source QI MISS %ls", s);
                CoTaskMemFree(s);
            }
        }
        *p = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() { return InterlockedIncrement(&m_ref); }
    STDMETHODIMP_(ULONG) Release() {
        LONG n = InterlockedDecrement(&m_ref);
        if (!n) delete this;
        return n;
    }
    // IMFMediaEventGenerator
    STDMETHODIMP BeginGetEvent(IMFAsyncCallback* cb, IUnknown* st) {
        HRESULT hr = m_queue ? m_queue->BeginGetEvent(cb, st) : MF_E_SHUTDOWN;
        vlog("%s#%u BeginGetEvent -> %08lx", m_tag, m_id, hr);
        return hr;
    }
    STDMETHODIMP EndGetEvent(IMFAsyncResult* r, IMFMediaEvent** e) {
        HRESULT hr = m_queue ? m_queue->EndGetEvent(r, e) : MF_E_SHUTDOWN;
        MediaEventType t = (MediaEventType)0;
        if (SUCCEEDED(hr)) {
            if (e && *e) (*e)->GetType(&t);
            else hr = E_POINTER;
        }
        vlog("%s#%u EndGetEvent -> %08lx ev=%s", m_tag, m_id, hr, evName(t));
        return hr;
    }
    STDMETHODIMP GetEvent(DWORD f, IMFMediaEvent** e) {
        HRESULT hr = m_queue ? m_queue->GetEvent(f, e) : MF_E_SHUTDOWN;
        MediaEventType t = (MediaEventType)0;
        if (SUCCEEDED(hr)) {
            if (e && *e) (*e)->GetType(&t);
            else hr = E_POINTER;
        }
        vlog("%s#%u GetEvent(flags=%lx) -> %08lx ev=%s", m_tag, m_id,
            (unsigned long)f, hr, evName(t));
        return hr;
    }
    STDMETHODIMP QueueEvent(MediaEventType t, REFGUID g, HRESULT hr, const PROPVARIANT* v) {
        // True slot 7 on the queue object (see vcammf_if.h for the saga).
        HRESULT q = m_queue ? m_queue->QueueEventParamVar(t, g, hr, v) : MF_E_SHUTDOWN;
        // Samples arrive 30x/s per client: log the first one and then a
        // heartbeat, so the handshake record stays readable (and small).
        static LONG s_samples = 0;
        if (t != MEMediaSample || (InterlockedIncrement(&s_samples) % 60) == 1)
            vlog("%s#%u queue %s status=%08lx -> %08lx", m_tag, m_id, evName(t),
                (unsigned long)hr, q);
        return q;
    }
    // IMFMediaSource
    STDMETHODIMP GetCharacteristics(DWORD* c) {
        if (!c) return E_POINTER;
        if (m_shutdown) return MF_E_SHUTDOWN;
        *c = MFMEDIASOURCE_IS_LIVE;
        return S_OK;
    }
    STDMETHODIMP CreatePresentationDescriptor(IMFPresentationDescriptor** pd);
    STDMETHODIMP Start(IMFPresentationDescriptor* pd, const GUID* tf, const PROPVARIANT* pos);
    STDMETHODIMP Stop();
    STDMETHODIMP Pause();
    STDMETHODIMP Shutdown();
    // IMFMediaSourceEx: attribute stores (empty = defaults) + CPU-only D3D.
    // The engine reads its required keys here: our own watched store.
    STDMETHODIMP GetSourceAttributes(IMFAttributes** a) {
        if (!a) return E_POINTER;
        *a = static_cast<IMFAttributes*>(static_cast<VcamAttrWatch*>(this));
        AddRef();
        return S_OK;
    }
    STDMETHODIMP GetStreamAttributes(DWORD id, IMFAttributes** a) {
        if (!a) return E_POINTER;
        if (id != 0 || !m_stream) {
            vlog("GetStreamAttributes id=%lu -> E_INVALIDARG", (unsigned long)id);
            return E_INVALIDARG;
        }
        vlog("GetStreamAttributes id=0 -> S_OK");
        *a = m_stream->attrStore();
        m_stream->AddRef();
        return S_OK;
    }
    // The one attribute store the pipeline sees. GetSourceAttributes returns
    // it and IMFActivate forwards to it, so keys the pipeline sets on the
    // activate (symbolic link, sensor group) are visible here at Start time,
    // which is what the Frame Server contract requires.
    IMFAttributes* store() {
        return static_cast<IMFAttributes*>(static_cast<VcamAttrWatch*>(this));
    }
    // Publish the sensor profile collection into the source store.
    void initProfiles();
    STDMETHODIMP SetD3DManager(IUnknown*) { return S_OK; } // CPU path only
    // IMFMediaSource2::SetMediaType: the Frame Server tells the source which
    // media type it settled on for a stream. We only serve one stream and
    // validate the type against the offered list, then accept it.
    STDMETHODIMP SetMediaType(DWORD streamId, IMFMediaType* type) {
        vlog("IMFMediaSource2::SetMediaType stream=%lu type=%p",
            (unsigned long)streamId, (void*)type);
        if (!type) return E_POINTER;
        if (streamId != 0 || !m_stream) return E_INVALIDARG;
        // Only accept a type we actually offered; MF_E_INVALIDMEDIATYPE is
        // the documented rejection and keeps the engine honest.
        HRESULT hr = m_stream->IsMediaTypeSupported(type, nullptr);
        vlog("IMFMediaSource2::SetMediaType validate hr=%08lx", hr);
        if (FAILED(hr)) return hr;
        // Apply it to the stream as well: the engine reads GetCurrentMediaType
        // back after this call and compares it with the type it selected, so
        // merely validating left the two disagreeing.
        hr = m_stream->SetCurrentMediaType(type);
        vlog("IMFMediaSource2::SetMediaType apply hr=%08lx", hr);
        return hr;
    }
    // IMFRealTimeClientEx: Frame Server work-queue plumbing. We push frames
    // from our own thread, so accept the request and remember the queue id
    // instead of joining the service's thread pool.
    STDMETHODIMP RegisterThreadsEx(DWORD* taskIndex, LPCWSTR cls, LONG prio) {
        vlog("IMFRealTimeClientEx::RegisterThreadsEx cls=%ls prio=%ld",
            cls ? cls : L"(null)", (long)prio);
        if (taskIndex) *taskIndex = 0;
        return S_OK;
    }
    STDMETHODIMP UnregisterThreads() {
        vlog("IMFRealTimeClientEx::UnregisterThreads");
        return S_OK;
    }
    STDMETHODIMP SetWorkQueueEx(DWORD queueId, LONG prio) {
        vlog("IMFRealTimeClientEx::SetWorkQueueEx id=%lu prio=%ld",
            (unsigned long)queueId, (long)prio);
        m_workQueueId = queueId;
        return S_OK;
    }
    // Idempotent pump arming. The Frame Server can start a virtual camera
    // through IMFMediaStream2::SetStreamState(RUNNING) instead of
    // IMFMediaSource::Start - observed as 97 RequestSample calls with our
    // Start never entered. Both paths must create the pushing thread, or
    // tokens queue forever and no frame ever reaches the app.
    HRESULT ensurePump() {
        EnterCriticalSection(&m_cs);
        HRESULT hr = S_OK;
        if (!m_shutdown && !m_thread) {
            ResetEvent(m_stopEv);
            m_thread = CreateThread(nullptr, 0, threadProc, this, 0, nullptr);
            if (!m_thread) hr = E_FAIL;
        }
        if (SUCCEEDED(hr) && !m_shutdown) m_state = Started;
        LeaveCriticalSection(&m_cs);
        vlog("ensurePump hr=%08lx thread=%p state=%d", hr, (void*)m_thread,
            (int)m_state);
        return hr;
    }
    // IMFGetService: no optional services (documented "not supported" code,
    // distinct from QI's E_NOINTERFACE).
    STDMETHODIMP GetService(REFGUID, REFIID, LPVOID* o) {
        if (o) *o = nullptr;
        return MF_E_UNSUPPORTED_SERVICE;
    }
    // IKsControl: no kernel-streaming properties on a synthetic source.
    // 0xC00000BB = STATUS_NOT_SUPPORTED, unchanged from before the handshake
    // investigation: the one-at-a-time A/B showed this error code was never
    // what blocked Start (see CHANGES.md), so it is left alone instead of being
    // replaced with a different failure code.
    STDMETHODIMP KsProperty(void* prop, ULONG propLen, void* data, ULONG dataLen,
            ULONG* r) {
        logKs("KsProperty", m_tag, m_id, prop, propLen, dataLen, r);
        return (HRESULT)0xC00000BBL;
    }
    STDMETHODIMP KsMethod(void* m, ULONG mLen, void* data, ULONG dataLen,
            ULONG* r) {
        logKs("KsMethod", m_tag, m_id, m, mLen, dataLen, r);
        return (HRESULT)0xC00000BBL;
    }
    STDMETHODIMP KsEvent(void* e, ULONG eLen, void* data, ULONG dataLen,
            ULONG* r) {
        logKs("KsEvent", m_tag, m_id, e, eLen, dataLen, r);
        return (HRESULT)0xC00000BBL;
    }
    // IMFSampleAllocatorControl: CPU path allocates its own samples
    // (UsesCustomAllocator=1); a pipeline-provided allocator is stored.
    STDMETHODIMP SetDefaultAllocator(DWORD, IUnknown* a) {
        vlog("SetDefaultAllocator %p", (void*)a);
        if (m_allocator) { m_allocator->Release(); m_allocator = nullptr; }
        if (a) { a->AddRef(); m_allocator = a; }
        return S_OK;
    }
    STDMETHODIMP GetAllocatorUsage(DWORD, DWORD* inId, int* use) {
        if (inId) *inId = 0;
        // Every sample is allocated here with MFCreateSample; buffers never
        // come from the pipeline's allocator. Advertising
        // UsesCustomAllocator told the Frame Server to expect a custom
        // allocator that does not exist, and its frame pipeline then refused
        // to start the source - E_INVALIDARG at the app-facing Start, before
        // our own Start was ever reached. DoesNotAllocate is the truthful
        // answer and the one Microsoft's VCamSample uses on the CPU path.
        if (use) *use = 2; // MFSampleAllocatorUsage_DoesNotAllocate
        vlog("GetAllocatorUsage -> DoesNotAllocate");
        return S_OK;
    }
    static DWORD WINAPI threadProc(LPVOID p) { ((VcamMFSource*)p)->pushLoop(); return 0; }
    void pushLoop();
    bool deliverSample(const uint8_t* rgb, int sw, int sh, bool live);
};

VcamMFStream::VcamMFStream(VcamMFSource* s) : m_src(s), VcamAttrWatch("stream") {
    m_id = (unsigned)InterlockedIncrement(&g_stmSeq);
    if (m_src) m_src->AddRef();
    vlog("stream#%u created (src=%p)", m_id, (void*)s);
    // Device-stream identity the Frame Server requires (mirrors
    // VCamSample::MediaStream::Initialize): capture category, stream id 0,
    // Frame Server shared, color frame-source type.
    SetGUID(kAttrStreamCategory, kPinVideoCapture);
    SetUINT32(kAttrStreamId, 0);
    // MF_DEVICESTREAM_FRAMESERVER_SHARED, per the Frame Server custom media
    // source docs: 1 = "shareable" — apps may open the stream in shared mode
    // even while another app is using it; 0 = the frame server blocks shared
    // apps; unset = only the first unmarked stream is shared. Keep it 1: the
    // camera is meant to feed OBS and a call app at the same time.
    SetUINT32(kAttrFrameserverShared, 1);
    SetUINT32(kAttrFramesourceTypes, 1); // MFFrameSourceTypes_Color
    // MFCreateEventQueue takes the SDK-declared pointer type; the ABI is
    // identical — the returned object always has the true vtable layout.
    MFCreateEventQueue(&m_queue);
    for (int i = 0; i < kOfferCount; ++i)
        makeVideoType(kOffers[i].w, kOffers[i].h, &m_types[i]);
    IMFMediaType* arr[kOfferCount] = {};
    DWORD made = 0;
    for (int i = 0; i < kOfferCount; ++i)
        if (m_types[i]) arr[made++] = m_types[i];
    if (made > 0)
        MFCreateStreamDescriptor(0, made, arr, &m_sd);
    // The Frame Server validates the device-stream contract from the STREAM
    // DESCRIPTOR's own attribute store (IMFStreamDescriptor is an
    // IMFAttributes). Keeping these keys only on the stream object left the
    // descriptor with no stream identity, and the engine rejected the camera
    // in Start with E_INVALIDARG (0x80070057) before our Start was called.
    if (m_sd) {
        m_sd->SetGUID(kAttrStreamCategory, kPinVideoCapture);
        m_sd->SetUINT32(kAttrStreamId, 0);
        m_sd->SetUINT32(kAttrFrameserverShared, 1);
        m_sd->SetUINT32(kAttrFramesourceTypes, 1); // MFFrameSourceTypes_Color
        m_sd->SetString(MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME, kFilterName);
    }
}
VcamMFStream::~VcamMFStream() {
    clearTokens();
    for (int i = 0; i < kOfferCount; ++i) if (m_types[i]) m_types[i]->Release();
    if (m_sd) m_sd->Release();
    if (m_queue) m_queue->Release();
}
STDMETHODIMP VcamMFStream::QueryInterface(REFIID id, void** p) {
    if (!p) return E_POINTER;
    vlog("stream QI %08lx-%04x", (unsigned long)id.Data1, (unsigned)id.Data2);
    if (id == IID_IUnknown || id == IID_IMFMediaEventGenerator ||
            id == IID_IMFMediaStream) {
        *p = (IMFMediaStream*)this; AddRef(); return S_OK;
    }
    if (id == IID_IMFMediaTypeHandler) {
        *p = (IMFMediaTypeHandler*)this; AddRef(); return S_OK;
    }
    if (id == IID_IMyMediaStream2) {
        *p = static_cast<IMyMediaStream2*>(this); AddRef(); return S_OK;
    }
    if (id == IID_IMyKsControl) {
        *p = static_cast<IMyKsControl*>(this); AddRef(); return S_OK;
    }
    if (id == IID_IMFAttributes) {
        *p = static_cast<IMFAttributes*>(static_cast<VcamAttrWatch*>(this));
        AddRef();
        return S_OK;
    }
    { // What the engine asks the stream for that we lack: trace log only.
        wchar_t* s = nullptr;
        if (SUCCEEDED(StringFromIID(id, &s))) {
            vlog("stream QI MISS %ls", s);
            CoTaskMemFree(s);
        }
    }
    *p = nullptr;
    return E_NOINTERFACE;
}
STDMETHODIMP VcamMFStream::GetMediaSource(IMFMediaSource** s) {
    if (!s) return E_POINTER;
    if (m_shutdown || !m_src) return MF_E_SHUTDOWN;
    *s = m_src; m_src->AddRef();
    return S_OK;
}
STDMETHODIMP VcamMFStream::GetStreamDescriptor(IMFStreamDescriptor** sd) {
    if (!sd) return E_POINTER;
    if (m_shutdown || !m_sd) return MF_E_SHUTDOWN;
    *sd = m_sd; m_sd->AddRef();
    return S_OK;
}
STDMETHODIMP VcamMFStream::RequestSample(IUnknown* token) {
    if (m_shutdown) { return MF_E_SHUTDOWN; }
    // Live source, pull model: one queued token per outstanding request, so
    // several apps reading the same stream each get their own sample instead
    // of overwriting each other's pending request.
    EnterCriticalSection(&m_src->m_cs);
    if (m_tokens.size() < kMaxTokens) {
        if (token) token->AddRef();
        m_tokens.push_back(token);
    }
    vlog("RequestSample tokens=%zu srcState=%d selected=%d", m_tokens.size(),
        (int)m_src->m_state, (int)(m_selected ? 1 : 0));
    LeaveCriticalSection(&m_src->m_cs);
    return S_OK;
}
STDMETHODIMP VcamMFStream::IsMediaTypeSupported(IMFMediaType* t, IMFMediaType** close) {
    if (close) *close = nullptr;
    if (!t) return E_POINTER;
    GUID sub = GUID_NULL;
    UINT32 w = 0, h = 0;
    HRESULT hrQ = t->GetGUID(MF_MT_SUBTYPE, &sub);
    HRESULT hrS = MFGetAttributeSize(t, MF_MT_FRAME_SIZE, &w, &h);
    if (FAILED(hrQ)) return MF_E_INVALIDMEDIATYPE;
    if (!IsEqualGUID(sub, MFVideoFormat_NV12)) return MF_E_INVALIDMEDIATYPE;
    if (FAILED(hrS)) return MF_E_INVALIDMEDIATYPE;
    for (int i = 0; i < kOfferCount; ++i)
        if ((int)w == kOffers[i].w && (int)h == kOffers[i].h) return S_OK;
    return MF_E_INVALIDMEDIATYPE;
}
STDMETHODIMP VcamMFStream::GetMediaTypeCount(DWORD* n) {
    if (!n) return E_POINTER;
    *n = kOfferCount;
    return S_OK;
}
STDMETHODIMP VcamMFStream::GetMediaTypeByIndex(DWORD i, IMFMediaType** t) {
    if (!t) return E_POINTER;
    if (i >= (DWORD)kOfferCount || !m_types[i]) return MF_E_NO_MORE_TYPES;
    *t = m_types[i];
    (*t)->AddRef();
    return S_OK;
}
STDMETHODIMP VcamMFStream::SetCurrentMediaType(IMFMediaType* t) {
    if (!t) return E_POINTER;
    UINT32 w = 0, h = 0;
    MFGetAttributeSize(t, MF_MT_FRAME_SIZE, &w, &h);
    GUID sub = GUID_NULL;
    t->GetGUID(MF_MT_SUBTYPE, &sub);
    HRESULT support = IsMediaTypeSupported(t, nullptr);
    if (SUCCEEDED(support)) {
        for (int i = 0; i < kOfferCount; ++i) {
            if ((int)w == kOffers[i].w && (int)h == kOffers[i].h) {
                m_cur = i;
                vlog("SetCurrentMediaType %ux%u sub=%08lx -> S_OK (offer %d)",
                    w, h, (unsigned long)sub.Data1, i);
                return S_OK;
            }
        }
    }
    vlog("SetCurrentMediaType %ux%u sub=%08lx support=%08lx -> INVALIDMEDIATYPE",
        w, h, (unsigned long)sub.Data1, support);
    return MF_E_INVALIDMEDIATYPE;
}
STDMETHODIMP VcamMFStream::GetCurrentMediaType(IMFMediaType** t) {
    if (!t) return E_POINTER;
    if (!m_types[m_cur]) return MF_E_NOT_INITIALIZED;
    *t = m_types[m_cur];
    (*t)->AddRef();
    return S_OK;
}
STDMETHODIMP VcamMFStream::GetMajorType(GUID* g) {
    if (!g) return E_POINTER;
    *g = MFMediaType_Video;
    return S_OK;
}
void VcamMFStream::shutdown() {
    m_shutdown = true;
    clearTokens();
    if (m_queue) m_queue->Shutdown();
    if (m_src) { m_src->Release(); m_src = nullptr; } // break the cycle
}    VcamMFSource::VcamMFSource() : VcamAttrWatch("src") {
    m_id = (unsigned)InterlockedIncrement(&g_srcSeq);
    InitializeCriticalSection(&m_cs);
    m_stopEv = CreateEvent(nullptr, TRUE, FALSE, nullptr);
    MFCreateEventQueue(&m_queue);
    m_stream = new (std::nothrow) VcamMFStream(this);
    if (m_stream && m_stream->m_sd) {
        MFCreatePresentationDescriptor(1, &m_stream->m_sd, &m_pd);
        if (m_pd) m_pd->SelectStream(0);
    }
    // Profiles live in this store from the start: the activator shares it, so
    // there is no later copy that could drop them.
    initProfiles();
    vlog("src#%u created (stream=%s pd=%p)", m_id,
        m_stream && m_stream->m_sd ? "ok" : "missing", (void*)m_pd);
}
// Sensor profiles, mirroring VCamSample::Initialize (single Legacy profile
// for stream 0; our pipeline is strictly <=30fps CPU). Prefers the SYSTEM
// collection/profile (mfsensorgroup.dll): they implement the Frame Server's
// internal interfaces, which hand-rolled objects cannot.
void VcamMFSource::initProfiles() {
    IMFAttributes* dst =
        static_cast<IMFAttributes*>(static_cast<VcamAttrWatch*>(this));
    bool sysOk = false;
    {
        typedef HRESULT (STDAPICALLTYPE *PfnMkCol)(IMySensorProfileCollection**);
        typedef HRESULT (STDAPICALLTYPE *PfnMkProf)(REFGUID, UINT32, LPCWSTR,
            IMySensorProfile**);
        // NOTE: these live in mfsensorgroup.dll (the virtual-camera module),
        // not mf.dll — probed across all MF binaries.
        HMODULE mf = GetModuleHandleW(L"mfsensorgroup.dll");
        if (!mf) mf = LoadLibraryW(L"mfsensorgroup.dll");
        PfnMkCol mkCol = mf ? (PfnMkCol)GetProcAddress(mf,
            "MFCreateSensorProfileCollection") : nullptr;
        PfnMkProf mkProf = mf ? (PfnMkProf)GetProcAddress(mf,
            "MFCreateSensorProfile") : nullptr;
        IMySensorProfileCollection* col = nullptr;
        IMySensorProfile* prof = nullptr;
        IMySensorProfile* profHi = nullptr;
        HRESULT hrC = E_FAIL, hrP = E_FAIL, hrHi = E_FAIL;
        if (mkCol && mkProf) {
            hrC = mkCol(&col);
            if (SUCCEEDED(hrC) && col) hrP = mkProf(kProfileLegacy, 0, nullptr, &prof);
        }
        // Publish ONLY the Legacy (<=30fps) profile. Every media type we offer
        // is 30fps, and a HighFrameRate profile (FRT>=60) that no media type
        // can satisfy is rejected by the Frame Server in Start with
        // E_INVALIDARG (0x80070057) before our own Start is ever reached.
        if (SUCCEEDED(hrC) && col && SUCCEEDED(hrP) && prof) {
            prof->AddProfileFilter(0, L"((RES==;FRT<=30,1;SUT==))");
            col->AddProfile(prof);
            HRESULT hrSet = dst->SetUnknown(kAttrSensorProfiles, col);
            vlog("profiles: SetUnknown(sys collection) -> %08lx", hrSet);
            if (SUCCEEDED(hrSet)) sysOk = true;
        }
        vlog("profiles: hrC=%08lx hrP=%08lx hrHi=%08lx", hrC, hrP, hrHi);
        if (profHi) profHi->Release();
        if (prof) prof->Release();
        if (col) col->Release();
        vlog("profiles: mf=%p mkCol=%p mkProf=%p sysOk=%d", (void*)mf,
            (void*)mkCol, (void*)mkProf, sysOk ? 1 : 0);
        if (sysOk) {
            // Self-check: can the stored system collection serve the
            // engine's internal IID in-process?
            IUnknown* iu = nullptr;
            HRESULT hrU = dst->GetUnknown(kAttrSensorProfiles,
                IID_IMySensorProfilesInternal, (LPVOID*)&iu);
            vlog("profiles: internal-IID self-check hr=%08lx obj=%p", hrU, (void*)iu);
            if (iu) iu->Release();
        }
    }
    if (!sysOk) {
        VcamSensorProfileCollection* col =
            new (std::nothrow) VcamSensorProfileCollection();
        VcamSensorProfile* prof =
            new (std::nothrow) VcamSensorProfile(kProfileLegacy, 0);
        // Same rule as above: only the profile our 30fps types satisfy.
        VcamSensorProfile* profHi = nullptr;
        if (col && prof) {
            prof->AddProfileFilter(0, L"((RES==;FRT<=30,1;SUT==))");
            col->AddProfile(prof);
            HRESULT hrFb = dst->SetUnknown(kAttrSensorProfiles, col);
            vlog("profiles: SetUnknown(hand-rolled fallback) -> %08lx", hrFb);
        }
        if (profHi) profHi->Release();
        if (prof) prof->Release();
        if (col) col->Release();
    }
}
VcamMFSource::~VcamMFSource() {
    Shutdown();
    if (m_allocator) { m_allocator->Release(); m_allocator = nullptr; }
    if (m_stream) { m_stream->Release(); m_stream = nullptr; }
    if (m_pd) { m_pd->Release(); m_pd = nullptr; }
    if (m_queue) { m_queue->Release(); m_queue = nullptr; }
    if (m_stopEv) CloseHandle(m_stopEv);
    DeleteCriticalSection(&m_cs);
}
STDMETHODIMP VcamMFSource::CreatePresentationDescriptor(IMFPresentationDescriptor** pd) {
    if (!pd) return E_POINTER;
    if (m_shutdown || !m_pd) return MF_E_SHUTDOWN;
    HRESULT hr = m_pd->Clone(pd);
    vlog("CreatePresentationDescriptor -> %08lx", hr);
    return hr;
}
STDMETHODIMP VcamMFSource::Start(IMFPresentationDescriptor* pd, const GUID* tf, const PROPVARIANT*) {
    DWORD nStreams = 0;
    if (pd) pd->GetStreamDescriptorCount(&nStreams);
    vlog("src#%u Start called pd=%p tf=%p streams=%lu", m_id, (void*)pd,
        (void*)tf, (unsigned long)nStreams);
    if (m_shutdown) return MF_E_SHUTDOWN;
    if (tf && !IsEqualGUID(*tf, GUID_NULL)) return MF_E_UNSUPPORTED_TIME_FORMAT;
    EnterCriticalSection(&m_cs);
    // Honor the requested selection when provided (single stream).
    if (pd) {
        BOOL sel = FALSE;
        IMFStreamDescriptor* tmp = nullptr;
        if (SUCCEEDED(pd->GetStreamDescriptorByIndex(0, &sel, &tmp)) && m_stream)
            m_stream->m_selected = sel != FALSE;
        if (tmp) tmp->Release();
    } else if (m_stream) m_stream->m_selected = true;
    // Sample times are QPC-based (MFGetSystemTime), per the Frame Server
    // custom-media-source contract. Starting at 0 put every sample before the
    // MESourceStarted timestamp, and a pipeline is free to discard all of
    // them (no frame ever arrives even though the source is running).
    m_rt = MFGetSystemTime();
    m_n = 0;
    if (!m_thread) {
        ResetEvent(m_stopEv);
        m_thread = CreateThread(nullptr, 0, threadProc, this, 0, nullptr);
    }
    bool first = !m_startedOnce;
    m_startedOnce = true;
    m_state = Started;
    if (m_stream) m_stream->m_stateSt = 2; // MF_STREAM_STATE_RUNNING
    LeaveCriticalSection(&m_cs);
    if (!m_thread) return E_FAIL;
    // Standard start sequence: new/updated stream, source start, stream start.
    // Source start/stop events carry the MF clock time (like VCamSample).
    PROPVARIANT var;
    PropVariantInit(&var);
    HRESULT hr = S_OK;
    if (m_stream && m_stream->m_selected) {
        // MENewStream/MEUpdatedStream carry the stream (pipelines use the
        // event value to discover it).
        var.vt = VT_UNKNOWN;
        var.punkVal = (IUnknown*)(IMFMediaStream*)m_stream;
        m_stream->AddRef();
        hr = QueueEvent(first ? MENewStream : MEUpdatedStream, GUID_NULL, S_OK, &var);
        PropVariantClear(&var);
        PropVariantInit(&var);
        var.vt = VT_I8;
        var.hVal.QuadPart = MFGetSystemTime();
        if (SUCCEEDED(hr)) hr = QueueEvent(MESourceStarted, GUID_NULL, S_OK, &var);
        if (SUCCEEDED(hr)) hr = m_stream->QueueEvent(MEStreamStarted, GUID_NULL, S_OK, &var);
        PropVariantClear(&var);
    }
    vlog("Start -> hr=%08lx selected=%d", hr,
        (int)(m_stream && m_stream->m_selected));
    return hr;
}
STDMETHODIMP VcamMFSource::Stop() {
    vlog("src#%u Stop() state=%d", m_id, (int)m_state);
    EnterCriticalSection(&m_cs);
    if (m_thread) {
        SetEvent(m_stopEv);
        LeaveCriticalSection(&m_cs);
        WaitForSingleObject(m_thread, 3000);
        EnterCriticalSection(&m_cs);
        CloseHandle(m_thread);
        m_thread = nullptr;
        ResetEvent(m_stopEv);
    }
    m_state = Stopped;
    if (m_stream) m_stream->m_stateSt = 0; // MF_STREAM_STATE_STOPPED
    LeaveCriticalSection(&m_cs);
    PROPVARIANT var;
    PropVariantInit(&var);
    var.vt = VT_I8;
    var.hVal.QuadPart = MFGetSystemTime();
    HRESULT hr = S_OK;
    if (!m_shutdown) {
        if (m_stream) hr = m_stream->QueueEvent(MEStreamStopped, GUID_NULL, S_OK, &var);
        if (SUCCEEDED(hr)) hr = QueueEvent(MESourceStopped, GUID_NULL, S_OK, &var);
    }
    PropVariantClear(&var);
    return hr;
}
STDMETHODIMP VcamMFSource::Pause() {
    vlog("src#%u Pause()", m_id);
    if (m_shutdown) return MF_E_SHUTDOWN;
    // Live source: drop data while paused (no accumulation), keep the
    // thread parked so resume is instant.
    EnterCriticalSection(&m_cs);
    m_state = Paused;
    if (m_stream) m_stream->m_stateSt = 1; // MF_STREAM_STATE_PAUSED
    LeaveCriticalSection(&m_cs);
    PROPVARIANT var;
    PropVariantInit(&var);
    HRESULT hr = QueueEvent(MESourcePaused, GUID_NULL, S_OK, &var);
    if (SUCCEEDED(hr) && m_stream) hr = m_stream->QueueEvent(MEStreamPaused, GUID_NULL, S_OK, &var);
    return hr;
}
STDMETHODIMP VcamMFSource::Shutdown() {
    vlog("src#%u Shutdown()", m_id);
    EnterCriticalSection(&m_cs);
    if (m_shutdown) { LeaveCriticalSection(&m_cs); return S_OK; }
    m_shutdown = true;
    if (m_thread) {
        SetEvent(m_stopEv);
        LeaveCriticalSection(&m_cs);
        WaitForSingleObject(m_thread, 3000);
        EnterCriticalSection(&m_cs);
        CloseHandle(m_thread);
        m_thread = nullptr;
    }
    LeaveCriticalSection(&m_cs);
    if (m_stream) m_stream->shutdown();
    if (m_queue) m_queue->Shutdown();
    return S_OK;
}
bool VcamMFSource::deliverSample(const uint8_t* rgb, int sw, int sh, bool live) {
    if (!m_stream || !m_stream->m_selected) return false;
    static LONG s_dn = 0;
    LONG dn = InterlockedIncrement(&s_dn);
    int dw = kOffers[m_stream->m_cur].w, dh = kOffers[m_stream->m_cur].h;
    if (dn < 4 || (dn % 60) == 0)
        vlog("stream#%u deliver #%ld %dx%d live=%d tokens=%zu", m_stream->m_id,
            dn, dw, dh, (int)live, m_stream->m_tokens.size());
    size_t n = (size_t)dw * dh * 3 / 2;
    IMFSample* s = nullptr;
    IMFMediaBuffer* b = nullptr;
    if (FAILED(MFCreateSample(&s))) return false;
    if (FAILED(MFCreateMemoryBuffer((DWORD)n, &b))) { s->Release(); return false; }
    BYTE* ptr = nullptr;
    DWORD maxLen = 0, curLen = 0;
    if (SUCCEEDED(b->Lock(&ptr, &maxLen, &curLen)) && ptr && maxLen >= n) {
        if (live) rgb24ToNV12(rgb, sw, sh, ptr, dw, dh);
        else {
            memset(ptr, 16, (size_t)dw * dh); // video-black Y
            memset(ptr + (size_t)dw * dh, 128, (size_t)dw * dh / 2); // UV gray
        }
        b->SetCurrentLength((DWORD)n);
        b->Unlock();
        b->AddRef(); // sample holds one ref; release ours below
        s->AddBuffer(b);
    }
    b->Release();
    // Timestamps from zero, trimmed against drift (333333/333334 pattern).
    LONGLONG t = m_rt;
    m_rt += kFrameDur;
    if ((++m_n % 3) == 0) m_rt += 1;
    s->SetSampleTime(t);
    s->SetSampleDuration(kFrameDur);
    EnterCriticalSection(&m_cs);
    IUnknown* tok = nullptr;
    bool pend = !m_stream->m_tokens.empty();
    if (pend) {
        tok = m_stream->m_tokens.front();
        m_stream->m_tokens.pop_front();
    }
    LeaveCriticalSection(&m_cs);
    if (pend) {
        if (tok) {
            s->SetUnknown(MFSampleExtension_Token, tok);
            tok->Release();
        }
        // Ownership TRANSFER to the event: QueueEvent AddRefs the VT_UNKNOWN
        // value and PropVariantClear releases our copy into it. After Clear,
        // the sample belongs to the queued event — do NOT touch s again.
        // (The old code AddRef'd + released an extra time here, freeing the
        // sample out from under the queue: consumers read freed memory.)
        PROPVARIANT var;
        PropVariantInit(&var);
        var.vt = VT_UNKNOWN;
        var.punkVal = s;
        m_stream->QueueEvent(MEMediaSample, GUID_NULL, S_OK, &var);
        PropVariantClear(&var);
        return true;
    }
    s->Release(); // dropped frame: nobody wanted it
    return false;
}
// ---- frame bus access (see vcam_shm.h) ----
// This code runs inside Frame Server: session 0, LocalService. The app runs in
// the user's session, so a session-local section is invisible here and every
// frame would be the idle black one. Only the global namespace is shared, and
// only a privileged process may create there - which is exactly what this is.
static HANDLE vcamBusOpen(const wchar_t* globalName, const wchar_t* localName) {
    HANDLE h = OpenFileMapping(FILE_MAP_READ | FILE_MAP_WRITE, FALSE, globalName);
    if (!h) h = CreateFileMappingW(INVALID_HANDLE_VALUE, vcam_shm::secAttrs(),
        PAGE_READWRITE, 0, (DWORD)vcam_shm::kMapSize, globalName);
    if (!h) h = OpenFileMapping(FILE_MAP_READ | FILE_MAP_WRITE, FALSE, localName);
    if (!h) h = CreateFileMappingW(INVALID_HANDLE_VALUE, vcam_shm::secAttrs(),
        PAGE_READWRITE, 0, (DWORD)vcam_shm::kMapSize, localName);
    return h;
}
static HANDLE vcamBusMutex(const wchar_t* globalName, const wchar_t* localName) {
    HANDLE h = OpenMutex(SYNCHRONIZE, FALSE, globalName);
    if (!h) h = CreateMutexW(vcam_shm::secAttrs(), FALSE, globalName);
    if (!h) h = OpenMutex(SYNCHRONIZE, FALSE, localName);
    if (!h) h = CreateMutexW(vcam_shm::secAttrs(), FALSE, localName);
    return h;
}
void VcamMFSource::pushLoop() {
    timeBeginPeriod(1);
    HANDLE map = vcamBusOpen(vcam_shm::kMapNameGlobal, vcam_shm::kMapName);
    HANDLE mtx = vcamBusMutex(vcam_shm::kMutexNameGlobal, vcam_shm::kMutexName);
    void* view = map ? MapViewOfFile(map, FILE_MAP_READ, 0, 0, vcam_shm::kMapSize) : nullptr;
    vlog("pushLoop: map=%p mtx=%p view=%p", (void*)map, (void*)mtx, view);
    DWORD next = GetTickCount();
    for (;;) {
        if (WaitForSingleObject(m_stopEv, 0) == WAIT_OBJECT_0) break;
        DWORD now = GetTickCount();
        if ((int)(now - next) < 0) { Sleep(1); continue; }
        next = now + 33;
        EnterCriticalSection(&m_cs);
        bool running = (m_state == Started);
        LeaveCriticalSection(&m_cs);
        if (!running) {
            // The Frame Server proxy can accept Start and RequestSample without
            // ever calling our source's Start. Without this line that state is
            // invisible: the log shows a live pushLoop that drops every frame.
            static DWORD s_idle = 0;
            if ((now - s_idle) > 2000) {
                s_idle = now;
                vlog("pushLoop idle: state=%d tokens=%zu selected=%d", (int)m_state,
                    m_stream ? m_stream->m_tokens.size() : 0,
                    (int)(m_stream && m_stream->m_selected ? 1 : 0));
            }
            Sleep(10);
            continue; // paused: drop data
        }
        if (!view) { // app may start after us: retry the mapping
            if (!map) map = vcamBusOpen(vcam_shm::kMapNameGlobal, vcam_shm::kMapName);
            if (map) view = MapViewOfFile(map, FILE_MAP_READ, 0, 0, vcam_shm::kMapSize);
        }
        bool have = false;
        if (view) {
            if (!mtx) mtx = vcamBusMutex(vcam_shm::kMutexNameGlobal, vcam_shm::kMutexName);
            bool locked = mtx ? (WaitForSingleObject(mtx, 25) == WAIT_OBJECT_0) : true;
            if (locked) {
                auto* hdr = (vcam_shm::Header*)view;
                if (hdr->magic == vcam_shm::kMagic && hdr->version == vcam_shm::kVersion &&
                        hdr->w >= 160 && hdr->h >= 120 && hdr->w <= 1920 && hdr->h <= 1080 &&
                        (now - hdr->tick) < 1500) {
                    size_t n = (size_t)hdr->w * hdr->h * 3;
                    if (m_shm.size() < n) m_shm.resize(n);
                    memcpy(m_shm.data(), (uint8_t*)view + sizeof(vcam_shm::Header), n);
                    m_shmW = hdr->w; m_shmH = hdr->h; have = true;
                }
                if (mtx) ReleaseMutex(mtx);
            }
        }
        // One sample per outstanding request: with two or more apps on the
        // same stream each gets a frame this tick instead of one app starving
        // the others. Capped so a stalled client cannot spin the loop.
        bool served = false;
        for (int i = 0; i < 4; ++i) {
            if (!deliverSample(have ? m_shm.data() : nullptr, m_shmW, m_shmH, have))
                break;
            served = true;
        }
        // Deliveries only happen while the stream is RUNNING for a client, so
        // this lease means "somebody is watching" (see vcam_shm.h).
        if (served) vcam_shm::readerPing();
    }
    if (view) UnmapViewOfFile(view);
    if (map) CloseHandle(map);
    if (mtx) CloseHandle(mtx);
    timeEndPeriod(1);
}
// Stream-state entry point. The Frame Server drives virtual cameras through
// IMFMediaStream2::SetStreamState rather than IMFMediaSource::Start, so this
// is where the frame pump actually gets armed; delivery is gated on m_state
// inside pushLoop, which makes PAUSED/STOPPED stop output without tearing
// the thread down.
STDMETHODIMP VcamMFStream::SetStreamState(MF_STREAM_STATE v) {
    m_stateSt = (int)v;
    vlog("stream#%u SetStreamState %s", m_id, ssName(v));
    if (m_src) {
        if (v == MF_STREAM_STATE_RUNNING) {
            m_src->ensurePump();
        } else {
            m_src->m_state = (v == MF_STREAM_STATE_PAUSED)
                ? VcamMFSource::Paused : VcamMFSource::Stopped;
        }
    }
    return S_OK;
}

// ---- virtual-camera activator ----
// The MF virtual-camera engine does NOT bind a raw IMFMediaSource. It
// CoCreates the registered sourceId CLSID, requires IMFActivate on it, and
// drives activation through ActivateObject (this mirrors the working
// VCamSample layout: COM class = activator, source created inside).
class VcamMFActivator : public IMFActivate {
    LONG m_ref = 1;
    IMFAttributes* m_attrs = nullptr; // owned store; IMFAttributes forwards here
    VcamMFSource* m_source = nullptr; // created in ctor; DetachObject releases
public:
    VcamMFActivator() {
        m_source = new (std::nothrow) VcamMFSource();
        if (m_source) {
            // Same store as GetSourceAttributes returns, per the Frame Server
            // contract for an IMFActivate-based source.
            m_attrs = m_source->store();
            m_attrs->AddRef();
        } else {
            MFCreateAttributes(&m_attrs, 8);
        }
        if (m_attrs) {
            // No associated camera sources and no transform MFT: this source
            // emits the app's video itself. Advertising a transform CLSID makes
            // the engine CoCreate that class as an IMFTransform, which a frame
            // source is not - the observed symptom was the app-facing Start
            // failing with E_INVALIDARG (0x80070057) before our Start ran.
            // The engine probes MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME on the
            // activator during IMFVirtualCamera::Start; real sources carry
            // it, so seed it (seedAttrs copies it onto the source too).
            m_attrs->SetString(MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME, kFilterName);
        }
        vlog("activator created (src=%p store=%p)", (void*)m_source, (void*)m_attrs);
    }
    ~VcamMFActivator() {
        if (m_source) { m_source->Release(); m_source = nullptr; }
        if (m_attrs) { m_attrs->Release(); m_attrs = nullptr; }
    }
    bool valid() const { return m_attrs && m_source && m_source->m_stream; }
    STDMETHODIMP QueryInterface(REFIID id, void** p) override {
        if (!p) return E_POINTER;
        if (id == IID_IUnknown || id == IID_IMFAttributes || id == IID_IMFActivate) {
            *p = static_cast<IMFActivate*>(this);
            AddRef();
            return S_OK;
        }
        vlog("activator QI miss %08lx-%04x-%04x", (unsigned long)id.Data1,
            (unsigned)id.Data2, (unsigned)id.Data3);
        *p = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&m_ref); }
    STDMETHODIMP_(ULONG) Release() override {
        LONG n = InterlockedDecrement(&m_ref);
        if (!n) delete this;
        return n;
    }
    // IMFAttributes: full forward to the owned store (override = the
    // compiler verifies each signature against MinGW's IMFAttributes).
    STDMETHODIMP GetItem(REFGUID k, PROPVARIANT* v) override { HRESULT hr = m_attrs ? m_attrs->GetItem(k, v) : MF_E_SHUTDOWN; return hr; }
    STDMETHODIMP GetItemType(REFGUID k, MF_ATTRIBUTE_TYPE* t) override { HRESULT hr = m_attrs ? m_attrs->GetItemType(k, t) : MF_E_SHUTDOWN; return hr; }
    STDMETHODIMP CompareItem(REFGUID k, REFPROPVARIANT v, BOOL* eq) override { return m_attrs ? m_attrs->CompareItem(k, v, eq) : MF_E_SHUTDOWN; }
    STDMETHODIMP Compare(IMFAttributes* o, MF_ATTRIBUTES_MATCH_TYPE mt, BOOL* eq) override { return m_attrs ? m_attrs->Compare(o, mt, eq) : MF_E_SHUTDOWN; }
    STDMETHODIMP GetUINT32(REFGUID k, UINT32* v) override { HRESULT hr = m_attrs ? m_attrs->GetUINT32(k, v) : MF_E_SHUTDOWN; return hr; }
    STDMETHODIMP GetUINT64(REFGUID k, UINT64* v) override { HRESULT hr = m_attrs ? m_attrs->GetUINT64(k, v) : MF_E_SHUTDOWN; return hr; }
    STDMETHODIMP GetDouble(REFGUID k, double* v) override { HRESULT hr = m_attrs ? m_attrs->GetDouble(k, v) : MF_E_SHUTDOWN; return hr; }
    STDMETHODIMP GetGUID(REFGUID k, GUID* v) override { HRESULT hr = m_attrs ? m_attrs->GetGUID(k, v) : MF_E_SHUTDOWN; return hr; }
    STDMETHODIMP GetStringLength(REFGUID k, UINT32* n) override { HRESULT hr = m_attrs ? m_attrs->GetStringLength(k, n) : MF_E_SHUTDOWN; return hr; }
    STDMETHODIMP GetString(REFGUID k, LPWSTR v, UINT32 n, UINT32* l) override { HRESULT hr = m_attrs ? m_attrs->GetString(k, v, n, l) : MF_E_SHUTDOWN; return hr; }
    STDMETHODIMP GetAllocatedString(REFGUID k, LPWSTR* v, UINT32* l) override { HRESULT hr = m_attrs ? m_attrs->GetAllocatedString(k, v, l) : MF_E_SHUTDOWN; return hr; }
    STDMETHODIMP GetBlobSize(REFGUID k, UINT32* n) override { HRESULT hr = m_attrs ? m_attrs->GetBlobSize(k, n) : MF_E_SHUTDOWN; return hr; }
    STDMETHODIMP GetBlob(REFGUID k, UINT8* b, UINT32 n, UINT32* l) override { HRESULT hr = m_attrs ? m_attrs->GetBlob(k, b, n, l) : MF_E_SHUTDOWN; return hr; }
    STDMETHODIMP GetAllocatedBlob(REFGUID k, UINT8** b, UINT32* l) override { HRESULT hr = m_attrs ? m_attrs->GetAllocatedBlob(k, b, l) : MF_E_SHUTDOWN; return hr; }
    STDMETHODIMP GetUnknown(REFGUID k, REFIID id, LPVOID* o) override { HRESULT hr = m_attrs ? m_attrs->GetUnknown(k, id, o) : MF_E_SHUTDOWN; return hr; }
    STDMETHODIMP SetItem(REFGUID k, REFPROPVARIANT v) override { return m_attrs ? m_attrs->SetItem(k, v) : MF_E_SHUTDOWN; }
    STDMETHODIMP DeleteItem(REFGUID k) override { return m_attrs ? m_attrs->DeleteItem(k) : MF_E_SHUTDOWN; }
    STDMETHODIMP DeleteAllItems() override { return m_attrs ? m_attrs->DeleteAllItems() : MF_E_SHUTDOWN; }
    STDMETHODIMP SetUINT32(REFGUID k, UINT32 v) override { return m_attrs ? m_attrs->SetUINT32(k, v) : MF_E_SHUTDOWN; }
    STDMETHODIMP SetUINT64(REFGUID k, UINT64 v) override { return m_attrs ? m_attrs->SetUINT64(k, v) : MF_E_SHUTDOWN; }
    STDMETHODIMP SetDouble(REFGUID k, double v) override { return m_attrs ? m_attrs->SetDouble(k, v) : MF_E_SHUTDOWN; }
    STDMETHODIMP SetGUID(REFGUID k, REFGUID v) override { return m_attrs ? m_attrs->SetGUID(k, v) : MF_E_SHUTDOWN; }
    STDMETHODIMP SetString(REFGUID k, LPCWSTR v) override { return m_attrs ? m_attrs->SetString(k, v) : MF_E_SHUTDOWN; }
    STDMETHODIMP SetBlob(REFGUID k, const UINT8* b, UINT32 n) override { return m_attrs ? m_attrs->SetBlob(k, b, n) : MF_E_SHUTDOWN; }
    STDMETHODIMP SetUnknown(REFGUID k, IUnknown* o) override { return m_attrs ? m_attrs->SetUnknown(k, o) : MF_E_SHUTDOWN; }
    STDMETHODIMP LockStore() override { return m_attrs ? m_attrs->LockStore() : MF_E_SHUTDOWN; }
    STDMETHODIMP UnlockStore() override { return m_attrs ? m_attrs->UnlockStore() : MF_E_SHUTDOWN; }
    STDMETHODIMP GetCount(UINT32* n) override { return m_attrs ? m_attrs->GetCount(n) : MF_E_SHUTDOWN; }
    STDMETHODIMP GetItemByIndex(UINT32 i, GUID* k, PROPVARIANT* v) override { return m_attrs ? m_attrs->GetItemByIndex(i, k, v) : MF_E_SHUTDOWN; }
    STDMETHODIMP CopyAllItems(IMFAttributes* d) override { return m_attrs ? m_attrs->CopyAllItems(d) : MF_E_SHUTDOWN; }
    // IMFActivate
    STDMETHODIMP ActivateObject(REFIID id, void** p) override {
        wchar_t* s = nullptr;
        StringFromIID(id, &s);
        HRESULT hr = E_POINTER;
        if (p) {
            *p = nullptr;
            hr = !m_source ? MF_E_SHUTDOWN : m_source->QueryInterface(id, p);
        }
        vlog("ActivateObject(%ls) hr=%08lx", s ? s : L"?", hr);
        if (s) CoTaskMemFree(s);
        return hr;
    }
    STDMETHODIMP ShutdownObject() override { return S_OK; }
    STDMETHODIMP DetachObject() override {
        if (m_source) { m_source->Release(); m_source = nullptr; }
        return S_OK;
    }
};

// ---- class factory ----
class VcamMFFactory : public IClassFactory {
    LONG m_ref = 1;
    CLSID m_clsid;
public:
    VcamMFFactory(REFCLSID c) : m_clsid(c) {}
    STDMETHODIMP QueryInterface(REFIID id, void** p) {
        if (!p) return E_POINTER;
        if (id == IID_IUnknown || id == IID_IClassFactory) { *p = this; AddRef(); return S_OK; }
        *p = nullptr; return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() { return InterlockedIncrement(&m_ref); }
    STDMETHODIMP_(ULONG) Release() { LONG n = InterlockedDecrement(&m_ref); if (!n) delete this; return n; }
    STDMETHODIMP CreateInstance(IUnknown* outer, REFIID id, void** p) {
        if (outer) return CLASS_E_NOAGGREGATION;
        if (m_clsid == CLSID_ZanpharMFActivator) {
            VcamMFActivator* f = new (std::nothrow) VcamMFActivator();
            if (!f || !f->valid()) { delete f; return E_OUTOFMEMORY; }
            InterlockedIncrement(&g_objs);
            HRESULT hr = f->QueryInterface(id, p);
            f->Release();
            return hr;
        }
        VcamMFSource* f = new (std::nothrow) VcamMFSource();
        if (!f || !f->m_stream) { delete f; return E_OUTOFMEMORY; }
        InterlockedIncrement(&g_objs);
        HRESULT hr = f->QueryInterface(id, p);
        f->Release();
        return hr;
    }
    STDMETHODIMP LockServer(BOOL lock) {
        if (lock) InterlockedIncrement(&g_locks); else InterlockedDecrement(&g_locks);
        return S_OK;
    }
};

STDAPI DllGetClassObject(REFCLSID id, REFIID iid, void** p) {
    if (id != CLSID_ZanpharMFSource && id != CLSID_ZanpharMFActivator)
        return CLASS_E_CLASSNOTAVAILABLE;
    VcamMFFactory* f = new (std::nothrow) VcamMFFactory(id);
    if (!f) return E_OUTOFMEMORY;
    HRESULT hr = f->QueryInterface(iid, p);
    f->Release();
    return hr;
}
STDAPI DllCanUnloadNow() { return (g_objs == 0 && g_locks == 0) ? S_OK : S_FALSE; }

// ---- registration (HKCU: no admin) + virtual-camera ensure/remove ----
static wchar_t* guidStr(const GUID& g) {
    wchar_t* s = (wchar_t*)CoTaskMemAlloc(64 * 2);
    if (s) swprintf(s, 64, L"{%08lX-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X}",
        g.Data1, g.Data2, g.Data3, g.Data4[0], g.Data4[1], g.Data4[2], g.Data4[3],
        g.Data4[4], g.Data4[5], g.Data4[6], g.Data4[7]);
    return s;
}
static void setKeyAt(HKEY root, const std::wstring& path, const wchar_t* value) {
    HKEY h{};
    if (RegCreateKeyEx(root, path.c_str(), 0, nullptr, 0,
            KEY_WRITE, nullptr, &h, nullptr) == ERROR_SUCCESS) {
        RegSetValueEx(h, nullptr, 0, REG_SZ, (const BYTE*)value,
            (DWORD)(wcslen(value) + 1) * 2);
        RegCloseKey(h);
    }
}
static void setKey(const std::wstring& path, const wchar_t* value) {
    // HKCU first (per-user, no admin), then HKLM (Frame Server is a system
    // service and cannot see HKCU classes; fails silently without admin).
    setKeyAt(HKEY_CURRENT_USER, path, value);
    setKeyAt(HKEY_LOCAL_MACHINE, path, value);
}
static void registerOneClsid(const GUID& clsid, const wchar_t* mod) {
    wchar_t* fg = guidStr(clsid);
    if (!fg) return;
    std::wstring base = L"Software\\Classes\\CLSID\\";
    base += fg;
    setKey(base, kFilterName);
    setKey(base + L"\\InprocServer32", mod);
    for (HKEY root : { HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE }) {
        HKEY h{};
        std::wstring p = base + L"\\InprocServer32";
        if (RegOpenKeyEx(root, p.c_str(), 0, KEY_WRITE, &h) == ERROR_SUCCESS) {
            const wchar_t* tm = L"Both";
            RegSetValueEx(h, L"ThreadingModel", 0, REG_SZ, (const BYTE*)tm,
                (DWORD)(wcslen(tm) + 1) * 2);
            RegCloseKey(h);
        }
    }
    CoTaskMemFree(fg);
}
// ---- machine-readable COM server copy ----
// Frame Server (Local Service) and Frame Server Monitor (Local System) load
// this DLL inside their OWN processes. A portable/build copy under
// C:\Users\<name>\... is not readable by those accounts (the profile grants
// only that user, SYSTEM and Administrators), so the class activates for
// in-process clients (mf_enum, the app) and silently never appears in apps
// that go through the Frame Server: the Windows Camera app, WhatsApp,
// Messenger, Teams. The fix is to serve the class from a copy under
// %ProgramData% with an explicit read/execute ACE for Users, LOCAL SERVICE
// and SYSTEM, and to register the CLSIDs against that copy.
static bool isElevatedProcess() {
    HANDLE tok = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok)) return false;
    TOKEN_ELEVATION te{};
    DWORD sz = sizeof te;
    bool e = GetTokenInformation(tok, TokenElevation, &te, sizeof te, &sz) &&
        te.TokenIsElevated != 0;
    CloseHandle(tok);
    return e;
}
static std::wstring machineDir() {
    wchar_t pd[MAX_PATH]{};
    DWORD n = GetEnvironmentVariableW(L"ProgramData", pd, MAX_PATH);
    if (!n || n >= MAX_PATH) return std::wstring();
    std::wstring d = pd;
    while (!d.empty() && d.back() == L'\\') d.pop_back();
    if (d.empty()) return std::wstring();
    return d + L"\\Zanphar\\GTXBroadcaster";
}
static bool ensureDir(const std::wstring& dir) {
    for (size_t i = 3; i <= dir.size(); ++i) {
        if (i == dir.size() || dir[i] == L'\\') {
            std::wstring part = dir.substr(0, i);
            if (part.size() > 2) CreateDirectoryW(part.c_str(), nullptr);
        }
    }
    DWORD a = GetFileAttributesW(dir.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) != 0;
}
// Grant read+execute by SID: "Users" is localised, and by name a French or
// German Windows would get the wrong group (or none at all).
static bool grantFrameServerRead(const std::wstring& path) {
    PSID users = nullptr, svc = nullptr;
    if (!ConvertStringSidToSidW(L"S-1-5-32-545", &users)) return false;
    if (!ConvertStringSidToSidW(L"S-1-5-19", &svc)) { LocalFree(users); return false; }
    EXPLICIT_ACCESSW ea[2]{};
    for (int i = 0; i < 2; ++i) {
        ea[i].grfAccessPermissions = GENERIC_READ | GENERIC_EXECUTE;
        ea[i].grfAccessMode = SET_ACCESS;
        ea[i].grfInheritance = SUB_CONTAINERS_AND_OBJECTS_INHERIT;
        ea[i].Trustee.TrusteeForm = TRUSTEE_IS_SID;
        ea[i].Trustee.TrusteeType = TRUSTEE_IS_WELL_KNOWN_GROUP;
        ea[i].Trustee.ptstrName = (LPWSTR)(i ? svc : users);
    }
    PSECURITY_DESCRIPTOR sd = nullptr;
    PACL oldAcl = nullptr, acl = nullptr;
    bool ok = false;
    // Merge into the existing DACL (never replace it: SYSTEM, Administrators
    // and the installing user must keep their access).
    if (GetNamedSecurityInfoW((LPWSTR)path.c_str(), SE_FILE_OBJECT,
            DACL_SECURITY_INFORMATION, nullptr, nullptr, &oldAcl, nullptr, &sd) == ERROR_SUCCESS) {
        if (SetEntriesInAclW(2, ea, oldAcl, &acl) == ERROR_SUCCESS && acl) {
            ok = SetNamedSecurityInfoW((LPWSTR)path.c_str(), SE_FILE_OBJECT,
                DACL_SECURITY_INFORMATION, nullptr, nullptr, acl, nullptr) == ERROR_SUCCESS;
            LocalFree(acl);
        }
    }
    if (sd) LocalFree(sd);
    LocalFree(users);
    LocalFree(svc);
    return ok;
}
// Versioned file name from the build identity (size + write time). A new build
// gets a NEW file, so publishing never fights the Frame Server holding the
// previous copy open - the failure mode that silently left every app running
// stale camera code while the registry pointed at the old file.
static std::wstring buildStem(const std::wstring& mod) {
    WIN32_FILE_ATTRIBUTE_DATA a{};
    if (!GetFileAttributesExW(mod.c_str(), GetFileExInfoStandard, &a))
        return L"ZanpharVcamMF";
    unsigned long long t = ((unsigned long long)a.ftLastWriteTime.dwHighDateTime << 32) |
        a.ftLastWriteTime.dwLowDateTime;
    wchar_t buf[64]{};
    swprintf(buf, 64, L"ZanpharVcamMF.%08x.%08x", (unsigned)a.nFileSizeLow, (unsigned)t);
    return buf;
}
static bool publishMachineCopy(std::wstring* out) {
    wchar_t mod[MAX_PATH]{};
    if (!GetModuleFileNameW(g_hInst, mod, MAX_PATH)) return false;
    std::wstring dir = machineDir();
    if (dir.empty()) return false;
    std::wstring target = dir + L"\\" + buildStem(mod) + L".dll";
    if (_wcsicmp(mod, target.c_str()) == 0) { if (out) *out = target; return true; }
    if (!isElevatedProcess()) {
        // Copying there needs admin, but a copy from an earlier admin run is
        // still the right target: pointing the class back at a user-profile
        // folder is exactly what kept the camera out of the services.
        if (GetFileAttributesW(target.c_str()) != INVALID_FILE_ATTRIBUTES) {
            if (out) *out = target;
            return true;
        }
        return false;
    }
    if (!ensureDir(dir)) return false;
    // Refresh the copy so a rebuilt DLL is re-registered; when the service
    // currently holds it, keep the readable copy that is already there.
    bool copied = CopyFileW(mod, target.c_str(), FALSE) != FALSE;
    if (!copied) copied = GetFileAttributesW(target.c_str()) != INVALID_FILE_ATTRIBUTES;
    if (!copied) return false;
    if (!grantFrameServerRead(dir))
        vlog("ACL grant for %ls failed err=%lu", dir.c_str(), GetLastError());
    // Retire older builds (best effort): one still loaded by the Frame Server
    // cannot be deleted yet and is removed on a later publish.
    WIN32_FIND_DATAW fd{};
    HANDLE hf = FindFirstFileW((dir + L"\\ZanpharVcamMF*.dll").c_str(), &fd);
    if (hf != INVALID_HANDLE_VALUE) {
        do {
            std::wstring full = dir + L"\\" + fd.cFileName;
            if (_wcsicmp(full.c_str(), target.c_str()) != 0) DeleteFileW(full.c_str());
        } while (FindNextFileW(hf, &fd));
        FindClose(hf);
    }
    if (out) *out = target;
    return true;
}
STDAPI DllRegisterServer() {
    wchar_t mod[MAX_PATH]{};
    GetModuleFileName(g_hInst, mod, MAX_PATH);
    // Prefer the machine-readable copy: that path is what the services load.
    std::wstring path = mod, machine;
    if (publishMachineCopy(&machine)) path = machine;
    vlog("register from %ls", path.c_str());
    // Raw source (direct IMFMediaSource consumers) + activator (the engine).
    registerOneClsid(CLSID_ZanpharMFSource, path.c_str());
    registerOneClsid(CLSID_ZanpharMFActivator, path.c_str());
    return S_OK;
}
STDAPI DllUnregisterServer() {
    for (const GUID* g : { &CLSID_ZanpharMFSource, &CLSID_ZanpharMFActivator }) {
        wchar_t* fg = guidStr(*g);
        if (!fg) continue;
        std::wstring base = L"Software\\Classes\\CLSID\\";
        base += fg;
        for (HKEY root : { HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE }) {
            RegDeleteTree(root, (base + L"\\InprocServer32").c_str());
            RegDeleteTree(root, base.c_str());
        }
        CoTaskMemFree(fg);
    }
    std::wstring md = machineDir();
    if (!md.empty()) {
        WIN32_FIND_DATAW fd{};
        HANDLE hf = FindFirstFileW((md + L"\\ZanpharVcamMF*.dll").c_str(), &fd);
        if (hf != INVALID_HANDLE_VALUE) {
            do { DeleteFileW((md + L"\\" + fd.cFileName).c_str()); }
            while (FindNextFileW(hf, &fd));
            FindClose(hf);
        }
    }
    return S_OK;
}
// The published device interface: proof that the camera is enumerable.
static bool vcamPublishedLink(IUnknown* unk, std::wstring* out) {
    IMFAttributes* a = nullptr;
    if (!unk || FAILED(unk->QueryInterface(IID_IMFAttributes, (void**)&a)) || !a) return false;
    LPWSTR s = nullptr;
    UINT32 n = 0;
    HRESULT hr = a->GetAllocatedString(kAttrVidcapLink, &s, &n);
    a->Release();
    if (FAILED(hr) || !s) return false;
    if (out) *out = s;
    CoTaskMemFree(s);
    return true;
}

// SDK-level proof that the camera is live: enumerate the device sources and
// look for our name (Windows appends "(Windows Virtual Camera)" to it).
static HRESULT cameraEnumerated(bool* listed) {
    if (listed) *listed = false;
    IMFAttributes* attr = nullptr;
    HRESULT hr = MFCreateAttributes(&attr, 1);
    if (FAILED(hr)) return hr;
    attr->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE,
        MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
    IMFActivate** devs = nullptr;
    UINT32 n = 0;
    hr = MFEnumDeviceSources(attr, &devs, &n);
    if (SUCCEEDED(hr) && devs) {
        for (UINT32 i = 0; i < n; ++i) {
            LPWSTR name = nullptr;
            UINT32 len = 0;
            if (SUCCEEDED(devs[i]->GetAllocatedString(
                    MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME, &name, &len)) && name) {
                if (wcsstr(name, L"Zanphar") && listed) *listed = true;
                CoTaskMemFree(name);
            }
            devs[i]->Release();
        }
        CoTaskMemFree(devs);
    }
    attr->Release();
    return hr;
}

// Which DLL file the activator's COM class is registered against. The camera
// keeps serving the build Frame Server first loaded, so this is the only way
// to tell whether a freshly published build is the one apps run.
static bool registeredModuleIs(const std::wstring& want) {
    wchar_t* fg = guidStr(CLSID_ZanpharMFActivator);
    if (!fg) return false;
    std::wstring key = L"Software\\Classes\\CLSID\\";
    key += fg;
    key += L"\\InprocServer32";
    CoTaskMemFree(fg);
    wchar_t got[MAX_PATH]{};
    DWORD cb = sizeof(got);
    DWORD type = 0;
    HKEY h{};
    bool same = false;
    if (RegOpenKeyEx(HKEY_LOCAL_MACHINE, key.c_str(), 0, KEY_READ, &h) == ERROR_SUCCESS) {
        if (RegQueryValueEx(h, nullptr, nullptr, &type, (BYTE*)got, &cb) == ERROR_SUCCESS &&
                type == REG_SZ && got[0])
            same = _wcsicmp(got, want.c_str()) == 0;
        RegCloseKey(h);
    }
    return same;
}

// IMFVirtualCamera lives in mfsensorgroup.dll (Win11+). Loaded dynamically
// so this DLL — and any caller — still loads on Windows 10, where Ensure
// reports E_NOTIMPL instead of crashing the process at startup.
typedef HRESULT (STDAPICALLTYPE *PfnCreateVC)(int, int, int, LPCWSTR, LPCWSTR,
    const GUID*, ULONG, IUnknown**);
static void dropCamera(IUnknown* unk) {
    if (!unk) return;
    void** vt = *(void***)unk;
    if (vt) {
        typedef HRESULT (STDAPICALLTYPE *PRemove)(IUnknown*);
        typedef HRESULT (STDAPICALLTYPE *PShut)(IUnknown*);
        if (vt[38]) ((PRemove)vt[38])(unk);
        if (vt[43]) ((PShut)vt[43])(unk);
    }
    unk->Release();
}
// Remove the camera as it was created under another (lifetime, access) pair,
// so switching variants never leaves a duplicate in Settings > Cameras.
static void removeVariant(PfnCreateVC create, const wchar_t* sid, int lifetime,
        int access) {
    if (!create) return;
    IUnknown* unk = nullptr;
    if (SUCCEEDED(create(0, lifetime, access, kFilterName, sid, nullptr, 0, &unk)) && unk)
        dropCamera(unk);
}
static HRESULT withVC(bool remove, HRESULT* outOp) {
    HMODULE m = LoadLibraryW(L"mfsensorgroup.dll");
    if (!m) return E_NOTIMPL; // pre-Win11: no virtual-camera API
    PfnCreateVC p = (PfnCreateVC)GetProcAddress(m, "MFCreateVirtualCamera");
    if (!p) { FreeLibrary(m); return E_NOTIMPL; }
    // The engine binds the ACTIVATOR (IMFActivate), which vends the source.
    wchar_t* fg = guidStr(CLSID_ZanpharMFActivator);
    if (!fg) { FreeLibrary(m); return E_OUTOFMEMORY; }
    vlog("sourceId=%ls", fg);
    CLSID chk{};
    HRESULT hrChk = CLSIDFromString(fg, &chk);
    vlog("self-parse hr=%08lx match=%d", hrChk,
        (int)(hrChk == S_OK && IsEqualGUID(chk, CLSID_ZanpharMFActivator)));
    // Frame Server is a system service: it resolves the sourceId CLSID via
    // HKLM only. A per-user (HKCU) registration is invisible to it and
    // surfaces as Start hr=80070003 (PATH_NOT_FOUND). Ensure our COM entry
    // exists, then diagnose which hive is actually visible.
    DllRegisterServer();
    {
        wchar_t hkpath[128];
        swprintf(hkpath, 128, L"Software\\Classes\\CLSID\\%ls\\InprocServer32", fg);
        HKEY h = nullptr;
        LONG hkcu = RegOpenKeyEx(HKEY_CURRENT_USER, hkpath, 0, KEY_READ, &h);
        if (hkcu == ERROR_SUCCESS) RegCloseKey(h);
        LONG hklm = RegOpenKeyEx(HKEY_LOCAL_MACHINE, hkpath, 0, KEY_READ, &h);
        if (hklm == ERROR_SUCCESS) RegCloseKey(h);
        vlog("comreg HKCU=%ld HKLM=%ld (HKLM!=0 needs admin regsvr32 once)",
            hkcu, hklm);
    }
    IUnknown* unk = nullptr;
    // type=SoftwareCameraSource(0), lifetime=Session(0)/System(1),
    // access=CurrentUser(0)/AllUsers(1).
    // System lifetime: the camera outlives this call (the app re-ensures on
    // every launch). AllUsers when elevated: Frame Server and the packaged
    // camera apps resolve the camera machine-wide, and AllUsers is the only
    // variant the API documents as activatable for every account.
    const wchar_t* life = _wgetenv(L"ZANPHAR_VCAM_LIFETIME");
    int lifetime = (life && *life == L'0') ? 0 : 1;
    bool elevated = isElevatedProcess();
    int access = elevated ? 1 : 0; // AllUsers requires admin by contract
    if (const wchar_t* a = _wgetenv(L"ZANPHAR_VCAM_ACCESS")) access = _wtoi(a) ? 1 : 0;
    vlog("trying lifetime=%d access=%d elevated=%d",
        lifetime, access, (int)elevated);
    if (remove) {
        // Drop every variant we may have created (both lifetimes, both access
        // scopes) so "Remove driver" leaves no ghost entries behind.
        for (int lt = 0; lt <= 1; ++lt)
            for (int ac = 0; ac <= 1; ++ac) removeVariant(p, fg, lt, ac);
        vlog("removed all variants");
        CoTaskMemFree(fg);
        FreeLibrary(m);
        if (outOp) *outOp = S_OK;
        return S_OK;
    }
    // Creating the camera is an elevated operation. A non-elevated process can
    // only publish a CurrentUser camera, and a CurrentUser camera beside the
    // machine-wide one is exactly the duplicate that used to show up twice in
    // every picker - and it could not take the machine-wide one back down. So
    // a non-elevated run never creates one: it retires the per-user copy an
    // earlier build may have made (it is allowed to delete its own) and then
    // reports only what it can actually see.
    if (!elevated) {
        for (int lt = 0; lt <= 1; ++lt) removeVariant(p, fg, lt, 0);
        bool listed = false;
        HRESULT hrEnum = cameraEnumerated(&listed);
        vlog("not elevated: per-user variants retired, listed=%d enum=%08lx",
            (int)listed, hrEnum);
        CoTaskMemFree(fg);
        FreeLibrary(m);
        HRESULT op = (SUCCEEDED(hrEnum) && listed)
            ? S_OK : HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
        if (outOp) *outOp = op;
        return op;
    }
    // Already published? A System-lifetime camera survives restarts, and an
    // AllUsers one from an admin run is visible here too. Creating another
    // variant would list the camera twice in every picker. ZANPHAR_VCAM_REFRESH
    // forces a rebuild of it (the app's Repair sets it).
    bool published = false;
    bool refresh = _wgetenv(L"ZANPHAR_VCAM_REFRESH") != nullptr;
    // A rebuilt DLL must be what Frame Server actually loads: refresh the
    // machine copy first and rebuild the camera when that copy changed, or a
    // stale ProgramData DLL keeps serving old code to every app.
    if (!refresh) {
        wchar_t mod[MAX_PATH]{};
        if (GetModuleFileNameW(g_hInst, mod, MAX_PATH)) {
            std::wstring md = machineDir();
            std::wstring target = md.empty() ? std::wstring()
                : md + L"\\" + buildStem(mod) + L".dll";
            std::wstring copied;
            publishMachineCopy(&copied);
            // Compare what the class is REGISTERED against with this build's
            // file. "Did the file exist already" cannot answer it: the caller
            // registers the class first (publishing the file), so that test
            // always said yes and left Frame Server loading the old build.
            if (!target.empty() && !registeredModuleIs(target)) {
                refresh = true; // camera still points at the previous build
                vlog("registered DLL is not this build - rebuilding camera");
            }
        }
    }
    // A per-user camera left by an earlier non-elevated run duplicates the
    // machine-wide one even when the machine-wide one is listed, so retire it
    // before deciding there is nothing to do - this is the only process that
    // can delete it.
    for (int lt = 0; lt <= 1; ++lt) removeVariant(p, fg, lt, 0);
    if (!refresh && SUCCEEDED(cameraEnumerated(&published)) && published) {
        vlog("already published - leaving it alone");
        CoTaskMemFree(fg);
        FreeLibrary(m);
        if (outOp) *outOp = S_OK;
        return S_OK;
    }
    // One camera per parameter set: drop the variant we used to create before
    // starting a new one, so a lifetime/access change never leaves a duplicate
    // entry behind in Settings > Cameras and the app pickers.
    if (lifetime != 0) removeVariant(p, fg, 0, access);
    if (lifetime != 1) removeVariant(p, fg, 1, access);
    if (access != 0) removeVariant(p, fg, lifetime, 0);
    if (access != 1 && elevated) removeVariant(p, fg, lifetime, 1);
    // NOTE: categories intentionally nullptr/0 — byte-identical to the working
    // VCamSample registration call. (A 1-category experiment did not change
    // the Start result, so it was reverted to eliminate variables.)
    HRESULT hr = p(0, lifetime, access, kFilterName, fg, nullptr, 0, &unk);
    vlog("MFCreateVirtualCamera hr=%08lx unk=%p", hr, unk);
    CoTaskMemFree(fg);
    HRESULT op = E_FAIL;
    if (SUCCEEDED(hr) && unk) {
        // Call IMFVirtualCamera methods through the vtable without needing
        // the SDK header: IUnknown occupies slots 0-2, IMFAttributes slots
        // 3-32 (30 methods), then in SDK declaration order: 33
        // AddDeviceSourceInfo, 34 AddProperty, 35 AddRegistryEntry,
        // 36 Start, 37 Stop, 38 Remove, 39 GetMediaSource,
        // 40 SendCameraProperty, 41 CreateSyncEvent, 42 CreateSyncSemaphore,
        // 43 Shutdown.
        // Diagnose the true base: IMFAttributes-based (slots 33-43) or
        // IUnknown-direct (slots 3-8)? The answer decides every slot below.
        {
            void* attrs = nullptr;
            HRESULT hrA = unk->QueryInterface(IID_IMFAttributes, &attrs);
            vlog("QI IMFAttributes hr=%08lx", hrA);
            if (SUCCEEDED(hrA) && attrs) ((IUnknown*)attrs)->Release();
        }
        void** vt = *(void***)unk;
        typedef HRESULT (STDAPICALLTYPE *PStart)(IUnknown*, IMFAsyncCallback*);
        PStart fnStart = (PStart)(vt[36]);
        op = fnStart(unk, nullptr);
        vlog("Start hr=%08lx", op);
        // Start can succeed while Frame Server never loaded the class (an
        // unreadable COM path fails exactly this way), so prove the camera is
        // actually enumerable before reporting success.
        std::wstring link;
        bool haveLink = SUCCEEDED(op) && vcamPublishedLink(unk, &link);
        bool listed = false;
        HRESULT hrEnum = SUCCEEDED(op) ? cameraEnumerated(&listed) : E_FAIL;
        vlog("camera link: %ls (listed=%d enum=%08lx)",
            haveLink ? link.c_str() : L"(none)", (int)listed, hrEnum);
        if (SUCCEEDED(op) && SUCCEEDED(hrEnum) && !listed)
            op = HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
        unk->Release();
    } else op = hr;
    FreeLibrary(m);
    if (outOp) *outOp = op;
    return SUCCEEDED(hr) ? op : hr;
}
// Ensure the "Zanphar Broadcaster Camera" MF virtual camera exists and is
// started (idempotent: reuses the existing registration). Called by the app
// at startup and by the installer.
STDAPI EnsureZanpharMFCamera() { return withVC(false, nullptr); }
// Permanently unregister it (installer uninstall).
STDAPI RemoveZanpharMFCamera() { return withVC(true, nullptr); }

BOOL APIENTRY DllMain(HINSTANCE h, DWORD r, LPVOID) {
    if (r == DLL_PROCESS_ATTACH) {
        g_hInst = h;
        DisableThreadLibraryCalls(h);
        wchar_t exe[MAX_PATH]{};
        GetModuleFileNameW(nullptr, exe, MAX_PATH);
        vlog("== attach pid=%lu image=%ls ==",
            (unsigned long)GetCurrentProcessId(), exe);
        // Frame Server loads this, so a fault kills svchost and every camera
        // with it - the dump has to be written from inside that process.
        zcr::install(L"ZanpharVcamMF.dll");
    }
    return TRUE;
}
