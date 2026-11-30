// ZanpharVcam: DirectShow video-capture source filter ("Zanphar Broadcaster
// Camera"). Serves the app's processed output frame (shared memory bus in
// vcam_shm.h) to any webcam consumer: OBS / Streamlabs (Video Capture
// Device), Messenger / Discord / Zoom / browsers (camera picker).
//
// Hand-rolled COM (no strmbase/ATL: MinGW has no base classes). One output
// pin, YUY2 + RGB24 bottom-up DIB, 1280x720 / 640x480 / 640x360 @30fps via
// IAMStreamConfig (YUY2 first: WebRTC/Chromium-based clients such as
// Messenger in the browser only accept YUY2/UYVY/MJPEG/NV12 and skip
// RGB24-only sources entirely). Uses the downstream allocator (standard
// source flow). Registration is per-user (HKCU\Software\Classes) so no
// admin is needed.
//
// When the app isn't running (or its frame is stale) the filter delivers
// black at 30fps so consumers never hang on a dead source.
#define UNICODE
#define _UNICODE
#include <windows.h>
#include <dshow.h>
#include <ks.h>
#include <ksmedia.h>
#include <vector>
#include <string>
#include <algorithm>
#include "vcam_shm.h"
#include "crash_report.h" // faults in here kill the HOST process (browser/OBS)
// ---- opt-in trace: appends COM entries to vcam-ds.log while
// C:\ProgramData\ZanpharGTXBroadcast\trace.on exists (absent = no file I/O).
#include <cstdarg>
static void trace(const char* fmt, ...) {
    static const bool on = GetFileAttributesW(
        L"C:\\ProgramData\\ZanpharGTXBroadcast\\trace.on") != INVALID_FILE_ATTRIBUTES;
    if (!on) return;
    HANDLE f = CreateFileW(L"C:\\ProgramData\\ZanpharGTXBroadcast\\vcam-ds.log",
        FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
        OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    char buf[640];
    int n = snprintf(buf, sizeof buf, "[%lu] ", (unsigned long)GetCurrentThreadId());
    if (n < 0) n = 0;
    va_list ap; va_start(ap, fmt);
    int m = vsnprintf(buf + n, sizeof buf - n - 2, fmt, ap);
    va_end(ap);
    if (m > 0) n += m;
    if ((size_t)n < sizeof buf - 2) { buf[n++] = '\n'; WriteFile(f, buf, (DWORD)n, nullptr, nullptr); }
    CloseHandle(f);
}

// {E7B6D4A2-8C3F-4E5D-9A1B-2F7C4D8E6A01}
static const GUID CLSID_ZanpharVcam = { 0xe7b6d4a2, 0x8c3f, 0x4e5d,
    { 0x9a, 0x1b, 0x2f, 0x7c, 0x4d, 0x8e, 0x6a, 0x01 } };
static const wchar_t* kFilterName = vcam_shm::kCameraName;

static LONG g_locks = 0, g_objs = 0;
static HINSTANCE g_hInst = nullptr;

// YUY2 GUID value (32595559-0000-0010-8000-00AA00389B71); kept local so we
// never depend on which MinGW header declares MEDIASUBTYPE_YUY2.
static const GUID kSubYUY2 = { 0x32595559, 0x0000, 0x0010,
    { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 } };
static const GUID kSubRGB24 = { 0xe436eb7d, 0x524f, 0x11ce,
    { 0x9f, 0x53, 0x00, 0x20, 0xaf, 0x0b, 0xa7, 0x70 } }; // MEDIASUBTYPE_RGB24
constexpr DWORD kFccYUY2 =
    (DWORD)'Y' | ((DWORD)'U' << 8) | ((DWORD)'Y' << 16) | ((DWORD)'2' << 24);

struct Offer { int w, h; const GUID* sub; int bpp; };
// YUY2 first: picky clients (Chromium/WebRTC, e.g. Messenger) take the
// first format they accept, and they do not accept RGB24. 1080p leads each
// list: the bus now carries up to 1920x1080, and a client that just takes the
// default should get the full frame instead of a 720p downscale. Clients that
// want a smaller size ask for it through IAMStreamConfig::SetFormat.
static const Offer kOffers[] = {
    { 1920, 1080, &kSubYUY2, 16 }, { 1280, 720, &kSubYUY2, 16 },
    { 640, 480, &kSubYUY2, 16 }, { 640, 360, &kSubYUY2, 16 },
    { 1920, 1080, &kSubRGB24, 24 }, { 1280, 720, &kSubRGB24, 24 },
    { 640, 480, &kSubRGB24, 24 }, { 640, 360, &kSubRGB24, 24 },
};
static const int kOfferCount = 8;
static const REFERENCE_TIME kFrameDur = 333333; // 30fps in 100ns units

static int strideFor(int w, int bpp) { return ((w * bpp / 8 + 3) & ~3); }
static bool isYUY2(const GUID& g) { return IsEqualGUID(g, kSubYUY2) != FALSE; }

// ---- media type helpers (no CMediaType without strmbase) ----
static AM_MEDIA_TYPE* allocVideoType(int w, int h, const GUID& sub) {
    bool yuy2 = isYUY2(sub);
    int bpp = yuy2 ? 16 : 24;
    AM_MEDIA_TYPE* mt = (AM_MEDIA_TYPE*)CoTaskMemAlloc(sizeof(AM_MEDIA_TYPE));
    if (!mt) return nullptr;
    ZeroMemory(mt, sizeof *mt);
    VIDEOINFOHEADER* vih = (VIDEOINFOHEADER*)CoTaskMemAlloc(sizeof(VIDEOINFOHEADER));
    if (!vih) { CoTaskMemFree(mt); return nullptr; }
    ZeroMemory(vih, sizeof *vih);
    int stride = strideFor(w, bpp);
    vih->rcSource.right = w; vih->rcSource.bottom = h;
    vih->rcTarget = vih->rcSource;
    vih->dwBitRate = (DWORD)stride * h * 8 * 30;
    vih->AvgTimePerFrame = kFrameDur;
    BITMAPINFOHEADER& b = vih->bmiHeader;
    b.biSize = sizeof b; b.biWidth = w; b.biHeight = h; // bottom-up DIB
    b.biPlanes = 1; b.biBitCount = (WORD)bpp;
    b.biCompression = yuy2 ? kFccYUY2 : BI_RGB;
    b.biSizeImage = (DWORD)stride * h;
    mt->majortype = MEDIATYPE_Video;
    mt->subtype = sub;
    mt->bFixedSizeSamples = TRUE;
    mt->bTemporalCompression = FALSE;
    mt->lSampleSize = (ULONG)stride * h;
    mt->formattype = FORMAT_VideoInfo;
    mt->pUnk = nullptr; mt->cbFormat = sizeof *vih; mt->pbFormat = (BYTE*)vih;
    return mt;
}
static void freeMediaType(AM_MEDIA_TYPE* mt) {
    if (!mt) return;
    if (mt->cbFormat && mt->pbFormat) CoTaskMemFree(mt->pbFormat);
    if (mt->pUnk) mt->pUnk->Release();
    CoTaskMemFree(mt);
}
static AM_MEDIA_TYPE* copyMediaType(const AM_MEDIA_TYPE* s) {
    if (!s) return nullptr;
    AM_MEDIA_TYPE* d = (AM_MEDIA_TYPE*)CoTaskMemAlloc(sizeof *d);
    if (!d) return nullptr;
    *d = *s;
    d->pUnk = nullptr;
    if (s->cbFormat && s->pbFormat) {
        d->pbFormat = (BYTE*)CoTaskMemAlloc(s->cbFormat);
        if (!d->pbFormat) { CoTaskMemFree(d); return nullptr; }
        memcpy(d->pbFormat, s->pbFormat, s->cbFormat);
    } else d->pbFormat = nullptr;
    if (s->pUnk) { d->pUnk = s->pUnk; d->pUnk->AddRef(); }
    return d;
}
static bool typeIsOffered(const AM_MEDIA_TYPE* mt, int* w, int* h, GUID* sub,
        bool* bottomUp = nullptr) {
    if (!mt) return false;
    if (mt->majortype != MEDIATYPE_Video) return false;
    bool yuy2 = IsEqualGUID(mt->subtype, kSubYUY2) != FALSE;
    bool rgb = IsEqualGUID(mt->subtype, kSubRGB24) != FALSE;
    if (!yuy2 && !rgb) return false;
    if (mt->formattype != FORMAT_VideoInfo || !mt->pbFormat ||
            mt->cbFormat < sizeof(VIDEOINFOHEADER)) return false;
    auto* vih = (VIDEOINFOHEADER*)mt->pbFormat;
    int vw = vih->bmiHeader.biWidth, vh = abs(vih->bmiHeader.biHeight);
    if (yuy2 && (vih->bmiHeader.biBitCount != 16 ||
            vih->bmiHeader.biCompression != kFccYUY2)) return false;
    if (rgb && (vih->bmiHeader.biBitCount != 24 ||
            vih->bmiHeader.biCompression != BI_RGB)) return false;
    // RGB honours the height sign: positive = bottom-up DIB, negative =
    // top-down. Chromium builds its RGB type with a negative height, so
    // refusing that made every Chromium-based browser fail with "Could not
    // start video source" at SetFormat, before any graph was built.
    // YUV ignores the sign (always top-down on the wire).
    if (bottomUp) *bottomUp = rgb ? (vih->bmiHeader.biHeight > 0) : true;
    if (vw < 320 || vh < 240 || vw > 1920 || vh > 1080) return false;
    if (w) *w = vw; if (h) *h = vh;
    if (sub) *sub = yuy2 ? kSubYUY2 : kSubRGB24;
    return true;
}

// Aspect-preserving fit rect: the bus carries 16:9 frames, but consumers may
// ask for a 4:3 pin (640x480). Stretching into it squashes faces; letterbox
// instead and black-fill the bars. Equal aspects map to the whole destination,
// so 16:9 pins are byte-identical to before.
struct FitRect { int x = 0, y = 0, w = 0, h = 0; };
static FitRect fitAspect(int sw, int sh, int dw, int dh) {
    FitRect f;
    if (sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0) { f.w = dw; f.h = dh; return f; }
    double s = std::min(dw / (double)sw, dh / (double)sh);
    f.w = std::max(1, (int)(sw * s + 0.5));
    f.h = std::max(1, (int)(sh * s + 0.5));
    if (f.w > dw) f.w = dw;
    if (f.h > dh) f.h = dh;
    f.x = (dw - f.w) / 2;
    f.y = (dh - f.h) / 2;
    f.x &= ~1; f.y &= ~1; // chroma-pair friendly (YUY2 / NV12)
    if (f.x + f.w > dw) f.w = dw - f.x;
    if (f.y + f.h > dh) f.h = dh - f.y;
    return f;
}

// ---- software stretch: SHM RGB24 top-down packed -> RGB24 bottom-up padded
// NOTE: the SHM bus carries internal RGB order (R first) but a BI_RGB DIB
// expects B,G,R byte order, so R and B must be swapped here. The old code
// copied channels straight through, showing red as blue (and vice versa)
// in OBS / Streamlabs / Messenger while the in-app preview looked right
// (it does its own RGB->BGR swap in paintPreview).
static void stretchTo(const uint8_t* src, int sw, int sh,
        uint8_t* dst, int dw, int dh, bool bottomUp = true) {
    int dstride = strideFor(dw, 24);
    FitRect fit = fitAspect(sw, sh, dw, dh);
    if (fit.w != dw || fit.h != dh) memset(dst, 0, (size_t)dstride * dh);
    if (fit.w == dw && fit.h == dh && sw == dw && sh == dh) {
        // Same-size fast path: flip + pad rows + R/B swap (no resampling).
        int sstride = sw * 3, pad = dstride - sstride;
        for (int y = 0; y < dh; ++y) {
            const uint8_t* srow = src + (size_t)y * sstride;
            uint8_t* drow = dst + (size_t)(bottomUp ? dh - 1 - y : y) * dstride;
            for (int x = 0; x < dw; ++x) {
                drow[x*3+0] = srow[x*3+2];
                drow[x*3+1] = srow[x*3+1];
                drow[x*3+2] = srow[x*3+0];
            }
            if (pad) memset(drow + sstride, 0, pad);
        }
        return;
    }
    for (int y = 0; y < fit.h; ++y) {
        float sy = (y + .5f) * sh / fit.h - .5f;
        int y0 = std::clamp((int)sy, 0, sh - 1), y1 = std::min(y0 + 1, sh - 1);
        float fy = std::clamp(sy - y0, 0.f, 1.f);
        // bottom-up DIB puts picture row 0 in the LAST stride row; a top-down
        // request wants it first.
        uint8_t* row = dst + (size_t)(bottomUp ? dh - 1 - (fit.y + y) : fit.y + y) * dstride;
        for (int x = 0; x < fit.w; ++x) {
            float sx = (x + .5f) * sw / fit.w - .5f;
            int x0 = std::clamp((int)sx, 0, sw - 1), x1 = std::min(x0 + 1, sw - 1);
            float fx = std::clamp(sx - x0, 0.f, 1.f);
            const uint8_t* a = src + ((size_t)y0 * sw + x0) * 3;
            const uint8_t* b = src + ((size_t)y0 * sw + x1) * 3;
            const uint8_t* c = src + ((size_t)y1 * sw + x0) * 3;
            const uint8_t* d = src + ((size_t)y1 * sw + x1) * 3;
            for (int k = 0; k < 3; ++k) {
                // dst[k] is B,G,R order: sample source channel (2-k).
                int sk = 2 - k;
                float v = (a[sk]*(1-fx)+b[sk]*fx)*(1-fy) + (c[sk]*(1-fx)+d[sk]*fx)*fy;
                row[(fit.x + x)*3+k] = (uint8_t)std::clamp(v, 0.f, 255.f);
            }
        }
    }
}

class VcamFilter;
class VcamPin;

// ---- pin enumerator / media-type enumerator (minimal) ----
class PinEnum : public IEnumPins {
    LONG m_ref = 1; IPin* m_pin; int m_idx = 0;
public:
    PinEnum(IPin* p) : m_pin(p) { if (m_pin) m_pin->AddRef(); }
    ~PinEnum() { if (m_pin) m_pin->Release(); }
    STDMETHODIMP QueryInterface(REFIID id, void** p) {
        if (!p) return E_POINTER;
        if (id == IID_IUnknown || id == IID_IEnumPins) { *p = this; AddRef(); return S_OK; }
        *p = nullptr; return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() { return InterlockedIncrement(&m_ref); }
    STDMETHODIMP_(ULONG) Release() { LONG n = InterlockedDecrement(&m_ref); if (!n) delete this; return n; }
    STDMETHODIMP Next(ULONG n, IPin** p, ULONG* f) {
        if (!p) return E_POINTER;
        ULONG got = 0;
        while (got < n && m_idx < 1) { p[got] = m_pin; m_pin->AddRef(); ++got; ++m_idx; }
        if (f) *f = got;
        return got == n ? S_OK : S_FALSE;
    }
    STDMETHODIMP Skip(ULONG n) { m_idx += n; return m_idx <= 1 ? S_OK : S_FALSE; }
    STDMETHODIMP Reset() { m_idx = 0; return S_OK; }
    STDMETHODIMP Clone(IEnumPins** p) {
        if (!p) return E_POINTER;
        PinEnum* e = new (std::nothrow) PinEnum(m_pin);
        if (!e) return E_OUTOFMEMORY;
        e->m_idx = m_idx; *p = e; return S_OK;
    }
};

class TypeEnum : public IEnumMediaTypes {
    LONG m_ref = 1; int m_idx = 0;
    // A format chosen through IAMStreamConfig::SetFormat is listed first so
    // graph negotiation (IGraphBuilder::Connect tries types in order) keeps
    // the consumer's pick instead of silently reverting to kOffers[0].
    AM_MEDIA_TYPE* m_first = nullptr;
    int total() const { return kOfferCount + (m_first ? 1 : 0); }
public:
    explicit TypeEnum(const AM_MEDIA_TYPE* first = nullptr) {
        if (first) m_first = copyMediaType(first);
    }
    ~TypeEnum() { if (m_first) freeMediaType(m_first); }
    STDMETHODIMP QueryInterface(REFIID id, void** p) {
        if (!p) return E_POINTER;
        if (id == IID_IUnknown || id == IID_IEnumMediaTypes) { *p = this; AddRef(); return S_OK; }
        *p = nullptr; return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() { return InterlockedIncrement(&m_ref); }
    STDMETHODIMP_(ULONG) Release() { LONG n = InterlockedDecrement(&m_ref); if (!n) delete this; return n; }
    STDMETHODIMP Next(ULONG n, AM_MEDIA_TYPE** p, ULONG* f) {
        trace("typeEnum.Next(n=%lu) at %d/%d", (unsigned long)n, m_idx, total());
        if (!p) return E_POINTER;
        ULONG got = 0;
        while (got < n && m_idx < total()) {
            if (m_first && m_idx == 0) p[got] = copyMediaType(m_first);
            else {
                const Offer& o = kOffers[m_idx - (m_first ? 1 : 0)];
                p[got] = allocVideoType(o.w, o.h, *o.sub);
            }
            if (!p[got]) { for (ULONG i = 0; i < got; ++i) freeMediaType(p[i]); return E_OUTOFMEMORY; }
            ++got; ++m_idx;
        }
        if (f) *f = got;
        return got == n ? S_OK : S_FALSE;
    }
    STDMETHODIMP Skip(ULONG n) { m_idx += n; return m_idx <= total() ? S_OK : S_FALSE; }
    STDMETHODIMP Reset() { m_idx = 0; return S_OK; }
    STDMETHODIMP Clone(IEnumMediaTypes** p) {
        if (!p) return E_POINTER;
        TypeEnum* e = new (std::nothrow) TypeEnum(m_first);
        if (!e) return E_OUTOFMEMORY;
        e->m_idx = m_idx; *p = e; return S_OK;
    }
};

// RGB (R first, as carried on the SHM bus) -> YUY2 (Y0 U Y1 V) with
// bilinear resample. BT.601 coefficients. NOTE: this writes TOP-DOWN scanline
// order (row 0 first) with a positive biHeight, which looks contradictory
// next to the RGB path but is correct: Microsoft's convention is that "DIBs
// in YUV formats are always top-down, and the sign of the biHeight member
// is ignored" (Top-Down vs. Bottom-Up DIBs), and decoders are told to offer
// YUV with positive biHeight. Serving bottom-up YUY2 bytes (as an earlier
// revision did) displays upside down in every convention-following client —
// OBS, browsers, Messenger. RGB stays true bottom-up + positive height.
static void rgb24ToYUY2(const uint8_t* src, int sw, int sh,
        uint8_t* dst, int dw, int dh) {
    int dstride = strideFor(dw, 16);
    auto sample = [&](int x0, int y0, int x1, int y1, float fx, float fy,
            float& R, float& G, float& B) {
        const uint8_t* a = src + ((size_t)y0 * sw + x0) * 3;
        const uint8_t* b = src + ((size_t)y0 * sw + x1) * 3;
        const uint8_t* c = src + ((size_t)y1 * sw + x0) * 3;
        const uint8_t* d = src + ((size_t)y1 * sw + x1) * 3;
        R = G = B = 0;
        const uint8_t* p[4] = { a, b, c, d };
        float wgt[4] = { (1-fx)*(1-fy), fx*(1-fy), (1-fx)*fy, fx*fy };
        for (int i = 0; i < 4; ++i) { R += p[i][0]*wgt[i]; G += p[i][1]*wgt[i]; B += p[i][2]*wgt[i]; }
    };
    auto toYUV = [](float R, float G, float B, uint8_t& Y, uint8_t& U, uint8_t& V) {
        Y = (uint8_t)std::clamp(0.299f*R + 0.587f*G + 0.114f*B, 0.f, 255.f);
        U = (uint8_t)std::clamp(-0.169f*R - 0.331f*G + 0.5f*B + 128.f, 0.f, 255.f);
        V = (uint8_t)std::clamp(0.5f*R - 0.419f*G - 0.081f*B + 128.f, 0.f, 255.f);
    };
    // Same aspect-preserving rect as the RGB path: a 4:3 pin gets video-black
    // letterbox bars (Y=16, U=V=128) instead of a squashed picture.
    FitRect fit = fitAspect(sw, sh, dw, dh);
    // 1080p in / 1080p out is the common case now: skip the bilinear fetch and
    // convert the source pixels directly, which is most of the cost at 2M px.
    const bool same = (fit.w == dw && fit.h == dh && sw == dw && sh == dh);
    int pairs = dw / 2;
    for (int y = 0; y < dh; ++y) {
        bool inRow = y >= fit.y && y < fit.y + fit.h;
        float sy = inRow ? (y - fit.y + .5f) * sh / fit.h - .5f : 0.f;
        int y0 = std::clamp((int)sy, 0, sh - 1), y1 = std::min(y0 + 1, sh - 1);
        float fy = std::clamp(sy - y0, 0.f, 1.f);
        uint8_t* row = dst + (size_t)y * dstride; // top-down (YUV convention)
        for (int p = 0; p < pairs; ++p) {
            uint8_t Y0, U0, V0, Y1, U1, V1;
            for (int k = 0; k < 2; ++k) {
                int x = p * 2 + k;
                if (!inRow || x < fit.x || x >= fit.x + fit.w) { // letterbox bar
                    if (k == 0) toYUV(16.f, 16.f, 16.f, Y0, U0, V0);
                    else toYUV(16.f, 16.f, 16.f, Y1, U1, V1);
                    continue;
                }
                float R, G, B;
                if (same) {
                    const uint8_t* q = src + ((size_t)y * sw + x) * 3;
                    R = q[0]; G = q[1]; B = q[2];
                } else {
                    float sx = (x - fit.x + .5f) * sw / fit.w - .5f;
                    int x0 = std::clamp((int)sx, 0, sw - 1), x1 = std::min(x0 + 1, sw - 1);
                    float fx = std::clamp(sx - x0, 0.f, 1.f);
                    sample(x0, y0, x1, y1, fx, fy, R, G, B);
                }
                if (k == 0) toYUV(R, G, B, Y0, U0, V0);
                else toYUV(R, G, B, Y1, U1, V1);
            }
            row[p*4+0] = Y0; row[p*4+1] = (uint8_t)((U0 + U1 + 1) >> 1);
            row[p*4+2] = Y1; row[p*4+3] = (uint8_t)((V0 + V1 + 1) >> 1);
        }
        if (dw & 1) { // odd width: duplicate last pair's luma (offers are even)
            int xl = dw - 1;
            if (inRow && xl >= fit.x && xl < fit.x + fit.w) {
                float sx = (xl - fit.x + .5f) * sw / fit.w - .5f;
                int x0 = std::clamp((int)sx, 0, sw - 1), x1 = std::min(x0 + 1, sw - 1);
                float fx = std::clamp(sx - x0, 0.f, 1.f);
                float R, G, B;
                sample(x0, y0, x1, y1, fx, fy, R, G, B);
                uint8_t Y, U, V;
                toYUV(R, G, B, Y, U, V);
                row[pairs*4+0] = Y; row[pairs*4+1] = U;
            } else {
                uint8_t Y, U, V;
                toYUV(16.f, 16.f, 16.f, Y, U, V);
                row[pairs*4+0] = Y; row[pairs*4+1] = U;
            }
        }
    }
}

class VcamPin : public IPin, public IAMStreamConfig, public IKsPropertySet {
public:
    VcamFilter* m_f;
    IPin* m_peer = nullptr;
    IMemInputPin* m_input = nullptr;
    IMemAllocator* m_alloc = nullptr;
    AM_MEDIA_TYPE* m_mt = nullptr;
    int m_w = 1280, m_h = 720;
    GUID m_sub = kSubYUY2; // default: the format picky clients accept
    // RGB only: true when the negotiated DIB is bottom-up (positive biHeight),
    // false for a top-down request. YUV is always delivered top-down.
    bool m_bottomUp = true;
    VcamPin(VcamFilter* f);
    ~VcamPin();
    // IUnknown delegates to the filter (standard aggregated-pin model).
    STDMETHODIMP QueryInterface(REFIID id, void** p);
    STDMETHODIMP_(ULONG) AddRef();
    STDMETHODIMP_(ULONG) Release();
    // IPin
    STDMETHODIMP Connect(IPin* peer, const AM_MEDIA_TYPE* mt);
    STDMETHODIMP ReceiveConnection(IPin*, const AM_MEDIA_TYPE*) { return E_UNEXPECTED; }
    STDMETHODIMP Disconnect();
    STDMETHODIMP ConnectedTo(IPin** p);
    STDMETHODIMP ConnectionMediaType(AM_MEDIA_TYPE* pmt);
    STDMETHODIMP QueryPinInfo(PIN_INFO* p);
    STDMETHODIMP QueryDirection(PIN_DIRECTION* d);
    STDMETHODIMP QueryId(LPWSTR* id);
    STDMETHODIMP QueryAccept(const AM_MEDIA_TYPE* mt);
    STDMETHODIMP EnumMediaTypes(IEnumMediaTypes** e);
    STDMETHODIMP QueryInternalConnections(IPin**, ULONG*) { return E_NOTIMPL; }
    STDMETHODIMP EndOfStream() { return S_OK; }
    STDMETHODIMP BeginFlush() { return S_OK; }
    STDMETHODIMP EndFlush() { return S_OK; }
    STDMETHODIMP NewSegment(REFERENCE_TIME, REFERENCE_TIME, double) { return S_OK; }
    // IAMStreamConfig
    STDMETHODIMP SetFormat(AM_MEDIA_TYPE* mt);
    STDMETHODIMP GetFormat(AM_MEDIA_TYPE** m);
    STDMETHODIMP GetNumberOfCapabilities(int* n, int* s);
    STDMETHODIMP GetStreamCaps(int i, AM_MEDIA_TYPE** m, BYTE* caps);
    // IKsPropertySet (lets Skype/Chrome/WebRTC recognize a capture pin)
    STDMETHODIMP Set(REFGUID, ULONG, void*, ULONG, void*, ULONG) { return E_NOTIMPL; }
    STDMETHODIMP Get(REFGUID set, ULONG id, void*, ULONG, void* out, ULONG n, ULONG* r);
    STDMETHODIMP QuerySupported(REFGUID set, ULONG id, ULONG* t);
};

class VcamFilter : public IBaseFilter, public IAMFilterMiscFlags {
public:
    LONG m_ref = 1;
    FILTER_STATE m_state = State_Stopped;
    IFilterGraph* m_graph = nullptr;
    wchar_t m_name[128] = L"Zanphar Broadcaster Camera";
    IReferenceClock* m_clock = nullptr;
    VcamPin* m_pin = nullptr;
    HANDLE m_thread = nullptr, m_stopEv = nullptr;
    CRITICAL_SECTION m_cs;
    REFERENCE_TIME m_rt = 0;
    bool m_discont = true;
    std::vector<uint8_t> m_shm; // local copy of latest SHM frame
    int m_shmW = 0, m_shmH = 0;

    VcamFilter();
    ~VcamFilter();
    STDMETHODIMP QueryInterface(REFIID id, void** p);
    STDMETHODIMP_(ULONG) AddRef() { return InterlockedIncrement(&m_ref); }
    STDMETHODIMP_(ULONG) Release() {
        LONG n = InterlockedDecrement(&m_ref);
        if (!n) delete this;
        return n;
    }
    // IPersist
    STDMETHODIMP GetClassID(CLSID* c) { if (!c) return E_POINTER; *c = CLSID_ZanpharVcam; return S_OK; }
    // IMediaFilter
    STDMETHODIMP Stop();
    STDMETHODIMP Pause();
    STDMETHODIMP Run(REFERENCE_TIME t);
    STDMETHODIMP GetState(DWORD, FILTER_STATE* s);
    STDMETHODIMP SetSyncSource(IReferenceClock* c);
    STDMETHODIMP GetSyncSource(IReferenceClock** c);
    // IBaseFilter
    STDMETHODIMP EnumPins(IEnumPins** e);
    STDMETHODIMP FindPin(LPCWSTR id, IPin** p);
    STDMETHODIMP QueryFilterInfo(FILTER_INFO* f);
    STDMETHODIMP JoinFilterGraph(IFilterGraph* g, LPCWSTR name);
    STDMETHODIMP QueryVendorInfo(LPWSTR* v);
    // IAMFilterMiscFlags
    STDMETHODIMP_(ULONG) GetMiscFlags() { return AM_FILTER_MISC_FLAGS_IS_SOURCE; }
    static DWORD WINAPI threadProc(LPVOID p);
    void pushLoop();
};

VcamPin::VcamPin(VcamFilter* f) : m_f(f) {}
VcamPin::~VcamPin() { Disconnect(); freeMediaType(m_mt); }

STDMETHODIMP VcamPin::QueryInterface(REFIID id, void** p) {
    if (!p) return E_POINTER;
    if (id == IID_IUnknown || id == IID_IPin) *p = (IPin*)this;
    else if (id == IID_IAMStreamConfig) *p = (IAMStreamConfig*)this;
    else if (id == IID_IKsPropertySet) *p = (IKsPropertySet*)this;
    else { trace("pin.QI miss d1=%08lx", (unsigned long)id.Data1); *p = nullptr; return E_NOINTERFACE; }
    ((IUnknown*)*p)->AddRef();
    return S_OK;
}
STDMETHODIMP_(ULONG) VcamPin::AddRef() { return m_f->AddRef(); }
STDMETHODIMP_(ULONG) VcamPin::Release() { return m_f->Release(); }

STDMETHODIMP VcamPin::Connect(IPin* peer, const AM_MEDIA_TYPE* mt) {
    trace("pin.Connect(mt=%p)", (const void*)mt);
    if (!peer) return E_POINTER;
    if (m_peer) return VFW_E_ALREADY_CONNECTED;
    int w = 0, h = 0;
    GUID sub = kSubYUY2;
    AM_MEDIA_TYPE* use = nullptr;
    if (mt) {
        if (!typeIsOffered(mt, &w, &h, &sub, &m_bottomUp)) {
            trace("  type refused (w=%d h=%d)", w, h);
            return VFW_E_TYPE_NOT_ACCEPTED;
        }
        use = copyMediaType(mt);
    } else if (m_mt && typeIsOffered(m_mt, &w, &h, &sub, &m_bottomUp)) {
        // Honor IAMStreamConfig::SetFormat: graph builders (OBS, browsers,
        // the camera frame server) call SetFormat and then Connect(NULL).
        // Ignoring the stored type served 1280x720 no matter what had been
        // picked, and a consumer that sized its buffers from GetFormat got a
        // stream it never negotiated.
        use = copyMediaType(m_mt);
    } else {
        use = allocVideoType(kOffers[0].w, kOffers[0].h, *kOffers[0].sub);
        w = kOffers[0].w; h = kOffers[0].h; sub = *kOffers[0].sub;
        m_bottomUp = true; // allocVideoType writes a bottom-up header
    }
    if (!use) return E_OUTOFMEMORY;
    HRESULT hr = peer->ReceiveConnection((IPin*)this, use);
    trace("  ReceiveConnection hr=%08lx", (unsigned long)hr);
    if (FAILED(hr)) { freeMediaType(use); return hr; }
    IMemInputPin* input = nullptr;
    hr = peer->QueryInterface(IID_IMemInputPin, (void**)&input);
    trace("  peer QI(IMemInputPin) hr=%08lx", (unsigned long)hr);
    if (FAILED(hr) || !input) { peer->Disconnect(); freeMediaType(use); return VFW_E_NO_TRANSPORT; }
    IMemAllocator* alloc = nullptr;
    hr = input->GetAllocator(&alloc);
    trace("  GetAllocator hr=%08lx alloc=%p", (unsigned long)hr, (void*)alloc);
    ALLOCATOR_PROPERTIES req{};
    int bpp = isYUY2(sub) ? 16 : 24;
    // A renderer that hands out no allocator (Chromium's SinkFilter returns
    // VFW_E_NO_ALLOCATOR; it only reads what it is given) used to abort this
    // connect, which the browser surfaced as NotReadableError before any
    // frame flowed. A live source owns its buffers, so supply one and tell
    // the renderer where to read from.
    bool ownAllocator = false;
    if (FAILED(hr) || !alloc) {
        hr = CoCreateInstance(CLSID_MemoryAllocator, nullptr, CLSCTX_INPROC_SERVER,
                IID_IMemAllocator, (void**)&alloc);
        trace("  own allocator hr=%08lx alloc=%p", (unsigned long)hr, (void*)alloc);
        if (FAILED(hr) || !alloc) { input->Release(); peer->Disconnect(); freeMediaType(use); return VFW_E_NO_ALLOCATOR; }
        ownAllocator = true;
        req.cBuffers = 3; req.cbBuffer = (long)strideFor(w, bpp) * h; req.cbAlign = 1; req.cbPrefix = 0;
    } else {
        hr = input->GetAllocatorRequirements(&req);
        if (FAILED(hr) || req.cbBuffer <= 0) { req.cBuffers = 3; req.cbBuffer = (long)strideFor(w, bpp) * h; req.cbAlign = 1; req.cbPrefix = 0; }
    }
    // Renderers ask for 1 buffer, but one held preroll/type-change sample
    // then starves the source (first paused delivery can fail while the
    // downstream is still stopping). A live source must always over-provide.
    req.cBuffers = std::max<long>(req.cBuffers, 3);
    req.cbBuffer = std::max<long>(req.cbBuffer, (long)strideFor(w, bpp) * h);
    ALLOCATOR_PROPERTIES act{};
    hr = alloc->SetProperties(&req, &act);
    trace("  SetProperties hr=%08lx", (unsigned long)hr);
    if (FAILED(hr)) { alloc->Release(); input->Release(); peer->Disconnect(); freeMediaType(use); return hr; }
    hr = alloc->Commit();
    trace("  Commit hr=%08lx", (unsigned long)hr);
    if (FAILED(hr)) { alloc->Decommit(); alloc->Release(); input->Release(); peer->Disconnect(); freeMediaType(use); return hr; }
    hr = input->NotifyAllocator(alloc, ownAllocator ? TRUE : FALSE);
    trace("  NotifyAllocator hr=%08lx own=%d", (unsigned long)hr, (int)ownAllocator);
    if (FAILED(hr)) { alloc->Decommit(); alloc->Release(); input->Release(); peer->Disconnect(); freeMediaType(use); return hr; }
    m_peer = peer; m_peer->AddRef();
    m_input = input; m_alloc = alloc;
    freeMediaType(m_mt); m_mt = use; m_w = w; m_h = h; m_sub = sub;
    m_f->m_discont = true; // first sample on the new connection carries its type
    trace("  connect OK %dx%d bpp=%d bottomUp=%d", w, h, bpp, (int)m_bottomUp);
    return S_OK;
}
STDMETHODIMP VcamPin::Disconnect() {
    if (m_alloc) { m_alloc->Decommit(); m_alloc->Release(); m_alloc = nullptr; }
    if (m_input) { m_input->Release(); m_input = nullptr; }
    if (m_peer) { m_peer->Release(); m_peer = nullptr; }
    return S_OK;
}
STDMETHODIMP VcamPin::ConnectedTo(IPin** p) {
    if (!p) return E_POINTER;
    if (!m_peer) { *p = nullptr; return VFW_E_NOT_CONNECTED; }
    *p = m_peer; m_peer->AddRef(); return S_OK;
}
STDMETHODIMP VcamPin::ConnectionMediaType(AM_MEDIA_TYPE* pmt) {
    trace("pin.ConnectionMediaType");
    if (!pmt) return E_POINTER;
    if (!m_peer || !m_mt) return VFW_E_NOT_CONNECTED;
    AM_MEDIA_TYPE* c = copyMediaType(m_mt);
    if (!c) return E_OUTOFMEMORY;
    *pmt = *c; CoTaskMemFree(c); // shallow struct copy; buffers shared
    return S_OK;
}
STDMETHODIMP VcamPin::QueryPinInfo(PIN_INFO* p) {
    trace("pin.QueryPinInfo");
    if (!p) return E_POINTER;
    p->pFilter = (IBaseFilter*)m_f; m_f->AddRef();
    p->dir = PINDIR_OUTPUT;
    wcscpy(p->achName, L"Capture");
    return S_OK;
}
STDMETHODIMP VcamPin::QueryDirection(PIN_DIRECTION* d) {
    trace("pin.QueryDirection");
    if (!d) return E_POINTER; *d = PINDIR_OUTPUT; return S_OK;
}
STDMETHODIMP VcamPin::QueryId(LPWSTR* id) {
    trace("pin.QueryId");
    if (!id) return E_POINTER;
    wchar_t* s = (wchar_t*)CoTaskMemAlloc(sizeof L"Capture");
    if (!s) return E_OUTOFMEMORY;
    wcscpy(s, L"Capture"); *id = s; return S_OK;
}
STDMETHODIMP VcamPin::QueryAccept(const AM_MEDIA_TYPE* mt) {
    bool ok = typeIsOffered(mt, nullptr, nullptr, nullptr);
    trace("pin.QueryAccept -> %d", (int)ok);
    return ok ? S_OK : S_FALSE;
}
STDMETHODIMP VcamPin::EnumMediaTypes(IEnumMediaTypes** e) {
    trace("pin.EnumMediaTypes(stored=%p)", (void*)m_mt);
    if (!e) return E_POINTER;
    TypeEnum* t = new (std::nothrow) TypeEnum(m_mt);
    if (!t) return E_OUTOFMEMORY;
    *e = t; return S_OK;
}
STDMETHODIMP VcamPin::SetFormat(AM_MEDIA_TYPE* mt) {
    trace("pin.SetFormat(mt=%p)", (const void*)mt);
    if (!mt) return E_POINTER;
    int w = 0, h = 0;
    GUID sub = kSubYUY2;
    if (!typeIsOffered(mt, &w, &h, &sub, &m_bottomUp)) {
        trace("  SetFormat refused (w=%d h=%d)", w, h);
        return VFW_E_TYPE_NOT_ACCEPTED;
    }
    if (m_peer) return VFW_E_ALREADY_CONNECTED; // no dynamic reconnection
    AM_MEDIA_TYPE* c = copyMediaType(mt);
    if (!c) return E_OUTOFMEMORY;
    freeMediaType(m_mt); m_mt = c; m_w = w; m_h = h; m_sub = sub;
    trace("  SetFormat OK %dx%d bottomUp=%d", w, h, (int)m_bottomUp);
    return S_OK;
}
STDMETHODIMP VcamPin::GetFormat(AM_MEDIA_TYPE** m) {
    if (!m) return E_POINTER;
    *m = m_mt ? copyMediaType(m_mt) : allocVideoType(m_w, m_h, m_sub);
    return *m ? S_OK : E_OUTOFMEMORY;
}
STDMETHODIMP VcamPin::GetNumberOfCapabilities(int* n, int* s) {
    trace("pin.GetNumberOfCapabilities");
    if (!n || !s) return E_POINTER;
    *n = kOfferCount; *s = sizeof(VIDEO_STREAM_CONFIG_CAPS); return S_OK;
}
STDMETHODIMP VcamPin::GetStreamCaps(int i, AM_MEDIA_TYPE** m, BYTE* caps) {
    trace("pin.GetStreamCaps(%d)", i);
    if (!m || !caps) return E_POINTER;
    if (i < 0 || i >= kOfferCount) return S_FALSE;
    *m = allocVideoType(kOffers[i].w, kOffers[i].h, *kOffers[i].sub);
    if (!*m) return E_OUTOFMEMORY;
    auto* c = (VIDEO_STREAM_CONFIG_CAPS*)caps;
    ZeroMemory(c, sizeof *c);
    c->guid = MEDIATYPE_Video; c->VideoStandard = AnalogVideo_None;
    c->InputSize.cx = 320; c->InputSize.cy = 240;
    c->MinOutputSize.cx = 320; c->MinOutputSize.cy = 240;
    c->MaxOutputSize.cx = 1920; c->MaxOutputSize.cy = 1080;
    c->MinFrameInterval = c->MaxFrameInterval = kFrameDur;
    c->MinBitsPerSecond = 320L*240*24*30; c->MaxBitsPerSecond = 1920L*1080*24*30;
    return S_OK;
}
STDMETHODIMP VcamPin::Get(REFGUID set, ULONG id, void*, ULONG, void* out, ULONG n, ULONG* r) {
    trace("pin.KSGet set=%08lx id=%lu", (unsigned long)set.Data1, (unsigned long)id);
    if (set == AMPROPSETID_Pin && id == AMPROPERTY_PIN_CATEGORY) {
        if (n < sizeof(GUID)) return E_UNEXPECTED;
        *(GUID*)out = PIN_CATEGORY_CAPTURE;
        if (r) *r = sizeof(GUID);
        return S_OK;
    }
    return E_PROP_SET_UNSUPPORTED;
}
STDMETHODIMP VcamPin::QuerySupported(REFGUID set, ULONG id, ULONG* t) {
    if (set == AMPROPSETID_Pin && id == AMPROPERTY_PIN_CATEGORY) {
        if (t) *t = KSPROPERTY_SUPPORT_GET;
        return S_OK;
    }
    return E_PROP_SET_UNSUPPORTED;
}

VcamFilter::VcamFilter() {
    InitializeCriticalSection(&m_cs);
    m_stopEv = CreateEvent(nullptr, TRUE, FALSE, nullptr);
    m_pin = new (std::nothrow) VcamPin(this);
}
VcamFilter::~VcamFilter() {
    Stop();
    if (m_pin) { delete m_pin; m_pin = nullptr; }
    if (m_clock) { m_clock->Release(); m_clock = nullptr; }
    if (m_stopEv) CloseHandle(m_stopEv);
    DeleteCriticalSection(&m_cs);
}
STDMETHODIMP VcamFilter::QueryInterface(REFIID id, void** p) {
    if (!p) return E_POINTER;
    if (id == IID_IUnknown || id == IID_IPersist || id == IID_IMediaFilter || id == IID_IBaseFilter)
        *p = (IBaseFilter*)this;
    else if (id == IID_IAMFilterMiscFlags) *p = (IAMFilterMiscFlags*)this;
    else { trace("filter.QI miss d1=%08lx", (unsigned long)id.Data1); *p = nullptr; return E_NOINTERFACE; }
    AddRef(); return S_OK;
}
STDMETHODIMP VcamFilter::Stop() {
    trace("filter.Stop");
    EnterCriticalSection(&m_cs);
    if (m_thread) {
        SetEvent(m_stopEv);
        // Unblock a thread parked in GetBuffer BEFORE joining: Decommit
        // wakes it with VFW_E_NOT_COMMITTED so teardown never eats the
        // 3s join timeout (or wedges when downstream already went away).
        IMemAllocator* a = (m_pin && m_pin->m_alloc) ? m_pin->m_alloc : nullptr;
        if (a) a->AddRef();
        LeaveCriticalSection(&m_cs);
        if (a) { a->Decommit(); a->Release(); }
        WaitForSingleObject(m_thread, 3000);
        EnterCriticalSection(&m_cs);
        CloseHandle(m_thread); m_thread = nullptr;
        ResetEvent(m_stopEv);
    }
    m_state = State_Stopped;
    if (m_pin && m_pin->m_alloc) m_pin->m_alloc->Decommit();
    LeaveCriticalSection(&m_cs);
    return S_OK;
}
STDMETHODIMP VcamFilter::Pause() {
    trace("filter.Pause");
    EnterCriticalSection(&m_cs);
    if (m_state == State_Stopped) {
        m_rt = 0; m_discont = true;
        if (m_pin && m_pin->m_alloc) m_pin->m_alloc->Commit();
        if (!m_thread) {
            ResetEvent(m_stopEv);
            m_thread = CreateThread(nullptr, 0, threadProc, this, 0, nullptr);
        }
    }
    m_state = State_Paused;
    LeaveCriticalSection(&m_cs);
    return m_thread ? S_OK : E_FAIL;
}
STDMETHODIMP VcamFilter::Run(REFERENCE_TIME) {
    trace("filter.Run");
    HRESULT hr = Pause();
    if (FAILED(hr)) return hr;
    m_state = State_Running;
    return S_OK;
}
#ifndef VFW_S_CANT_CUE
#define VFW_S_CANT_CUE ((HRESULT)0x00040251L)
#endif
STDMETHODIMP VcamFilter::GetState(DWORD ms, FILTER_STATE* s) {
    if (!s) return E_POINTER;
    *s = m_state;
    // Live source: we deliver nothing while paused (no preroll), so report
    // CANT_CUE - the documented cue that lets the graph complete pause->run
    // without waiting for data from us. ENDLESS S_FALSE Run loops otherwise.
    if (m_state == State_Paused) return VFW_S_CANT_CUE;
    return S_OK;
}
STDMETHODIMP VcamFilter::SetSyncSource(IReferenceClock* c) {
    if (m_clock) m_clock->Release();
    m_clock = c; if (m_clock) m_clock->AddRef();
    return S_OK;
}
STDMETHODIMP VcamFilter::GetSyncSource(IReferenceClock** c) {
    if (!c) return E_POINTER;
    *c = m_clock; if (m_clock) m_clock->AddRef();
    return S_OK;
}
STDMETHODIMP VcamFilter::EnumPins(IEnumPins** e) {
    trace("filter.EnumPins");
    if (!e) return E_POINTER;
    if (!m_pin) return E_FAIL;
    PinEnum* p = new (std::nothrow) PinEnum((IPin*)m_pin);
    if (!p) return E_OUTOFMEMORY;
    *e = p; return S_OK;
}
STDMETHODIMP VcamFilter::FindPin(LPCWSTR id, IPin** p) {
    if (!id || !p) return E_POINTER;
    if (!wcscmp(id, L"Capture") && m_pin) { *p = (IPin*)m_pin; m_pin->AddRef(); return S_OK; }
    *p = nullptr; return VFW_E_NOT_FOUND;
}
STDMETHODIMP VcamFilter::QueryFilterInfo(FILTER_INFO* f) {
    if (!f) return E_POINTER;
    f->pGraph = m_graph; if (m_graph) m_graph->AddRef();
    wcscpy(f->achName, m_name);
    return S_OK;
}
STDMETHODIMP VcamFilter::JoinFilterGraph(IFilterGraph* g, LPCWSTR name) {
    trace("filter.JoinFilterGraph(%p)", (void*)g);
    m_graph = g;
    if (name) wcsncpy(m_name, name, 127);
    m_name[127] = 0;
    return S_OK;
}
STDMETHODIMP VcamFilter::QueryVendorInfo(LPWSTR* v) {
    if (!v) return E_POINTER;
    const wchar_t* s = L"Zanphar";
    *v = (LPWSTR)CoTaskMemAlloc((wcslen(s) + 1) * 2);
    if (!*v) return E_OUTOFMEMORY;
    wcscpy(*v, s); return S_OK;
}
DWORD WINAPI VcamFilter::threadProc(LPVOID p) { ((VcamFilter*)p)->pushLoop(); return 0; }
// ---- frame bus access (see vcam_shm.h) ----
// Prefer the global-namespace bus (the one Frame Server and every session can
// see), and fall back to the session-local name when nothing privileged has
// created it yet. The publisher's security descriptor admits the interactive
// user, so opening a LocalService-created section is allowed.
static HANDLE vcamBusOpen(const wchar_t* globalName, const wchar_t* localName) {
    HANDLE h = OpenFileMapping(FILE_MAP_READ | FILE_MAP_WRITE, FALSE, globalName);
    if (!h) h = OpenFileMapping(FILE_MAP_READ | FILE_MAP_WRITE, FALSE, localName);
    return h;
}
static HANDLE vcamBusMutex(const wchar_t* globalName, const wchar_t* localName) {
    HANDLE h = OpenMutex(SYNCHRONIZE, FALSE, globalName);
    if (!h) h = OpenMutex(SYNCHRONIZE, FALSE, localName);
    return h;
}
void VcamFilter::pushLoop() {
    // 1ms timer granularity: default Sleep() granularity (~15.6ms) would
    // drag the 33ms cadence down to ~21fps in real consumers (OBS etc.).
    timeBeginPeriod(1);
    HANDLE map = vcamBusOpen(vcam_shm::kMapNameGlobal, vcam_shm::kMapName);
    HANDLE mtx = vcamBusMutex(vcam_shm::kMutexNameGlobal, vcam_shm::kMutexName);
    void* view = map ? MapViewOfFile(map, FILE_MAP_READ, 0, 0, vcam_shm::kMapSize) : nullptr;
    DWORD next = GetTickCount();
    for (;;) {
        if (WaitForSingleObject(m_stopEv, 0) == WAIT_OBJECT_0) break;
        DWORD now = GetTickCount();
        if ((int)(now - next) < 0) { Sleep(1); continue; }
        next = now + 33;
        // Snapshot the app frame (or fall back to black). The app may start
        // AFTER the consumer opened us (Messenger first, app second): retry
        // the mapping open instead of serving black until the consumer
        // restarts. (Same for the mutex, retried below.)
        bool have = false;
        if (!view) {
            if (!map) map = vcamBusOpen(vcam_shm::kMapNameGlobal, vcam_shm::kMapName);
            if (map) view = MapViewOfFile(map, FILE_MAP_READ, 0, 0, vcam_shm::kMapSize);
        }
        if (view) {
            // The mutex may not exist yet (publisher starts later, or a
            // foreign publisher never made one): retry the open, and read
            // unlocked rather than starve the consumer on black forever.
            if (!mtx) mtx = vcamBusMutex(vcam_shm::kMutexNameGlobal, vcam_shm::kMutexName);
            bool locked = mtx ?
                (WaitForSingleObject(mtx, 25) == WAIT_OBJECT_0) : true;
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
        EnterCriticalSection(&m_cs);
        // Live-source contract (MSDN "When to Deliver Data"): deliver in
        // Run only; GetState reports CANT_CUE while paused so the graph
        // completes the transition without preroll from us.
        bool running = (m_state == State_Running);
        IMemInputPin* input = running && m_pin ? m_pin->m_input : nullptr;
        IMemAllocator* alloc = running && m_pin ? m_pin->m_alloc : nullptr;
        int dw = m_pin ? m_pin->m_w : 1280, dh = m_pin ? m_pin->m_h : 720;
        bool yuy2 = m_pin ? isYUY2(m_pin->m_sub) : true;
        if (input) input->AddRef(); if (alloc) alloc->AddRef();
        LeaveCriticalSection(&m_cs);
        if (!running) { Sleep(10); continue; }
        // Torn-down mid-run (dynamic disconnect): idle instead of spinning
        // the loop at full CPU with no connection to serve.
        if (!input || !alloc) {
            if (input) input->Release(); if (alloc) alloc->Release();
            Sleep(33);
            continue;
        }
        IMediaSample* s = nullptr;
        HRESULT hr = alloc->GetBuffer(&s, nullptr, nullptr, 0);
        if (FAILED(hr)) {
            // NOT_COMMITTED while downstream stops/pauses, or a torn-down
            // connection: never Commit a downstream-owned allocator here
            // (mid-teardown Commit crashes). Back off and retry; pointers
            // are re-read every lap so reconnects just work.
            if (input) input->Release(); if (alloc) alloc->Release();
            Sleep(33);
            continue;
        }
        if (s) {
            BYTE* ptr = nullptr;
            if (SUCCEEDED(s->GetPointer(&ptr)) && ptr) {
                int bpp = yuy2 ? 16 : 24;
                static bool tracedFirst = false;
                if (!tracedFirst) { tracedFirst = true; trace("deliver first %dx%d bpp=%d", dw, dh, bpp); }
                size_t n = (size_t)strideFor(dw, bpp) * dh;
                if (have) {
                    if (yuy2) rgb24ToYUY2(m_shm.data(), m_shmW, m_shmH, ptr, dw, dh);
                    else stretchTo(m_shm.data(), m_shmW, m_shmH, ptr, dw, dh,
                        m_pin ? m_pin->m_bottomUp : true);
                } else if (yuy2) {
                    // video-black in YUY2: Y=16, U=V=128 (all-zero would be
                    // below-black and some renderers show it as green).
                    for (size_t k = 0; k + 4 <= n; k += 4) {
                        ptr[k] = 16; ptr[k+1] = 128; ptr[k+2] = 16; ptr[k+3] = 128;
                    }
                } else memset(ptr, 0, n);
                s->SetActualDataLength((long)n);
                REFERENCE_TIME rtStop = m_rt + kFrameDur;
                s->SetTime(&m_rt, &rtStop);
                s->SetSyncPoint(TRUE);
                bool first = m_discont;
                m_discont = false;
                s->SetDiscontinuity(first ? TRUE : FALSE);
                m_rt += kFrameDur;
                if (first) {
                    // First sample carries the connection type (helps picky
                    // sinks). Pass m_mt itself: it outlives any in-flight
                    // sample (freed only on replace/disconnect/teardown,
                    // never mid-stream), so no copy/free churn per Run.
                    AM_MEDIA_TYPE* cur = nullptr;
                    EnterCriticalSection(&m_cs);
                    if (m_pin) cur = m_pin->m_mt;
                    LeaveCriticalSection(&m_cs);
                    s->SetMediaType(cur);
                } else s->SetMediaType(nullptr);
                input->Receive(s);
                // A connected, running graph is a real consumer: lease it so
                // the app keeps its physical camera open for us (vcam_shm.h).
                vcam_shm::readerPing();
            }
            s->Release();
        }
        input->Release(); alloc->Release();
    }
    if (view) UnmapViewOfFile(view);
    if (map) CloseHandle(map);
    if (mtx) CloseHandle(mtx);
    timeEndPeriod(1);
}

// ---- class factory ----
class VcamFactory : public IClassFactory {
    LONG m_ref = 1;
public:
    STDMETHODIMP QueryInterface(REFIID id, void** p) {
        if (!p) return E_POINTER;
        if (id == IID_IUnknown || id == IID_IClassFactory) { *p = this; AddRef(); return S_OK; }
        *p = nullptr; return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() { return InterlockedIncrement(&m_ref); }
    STDMETHODIMP_(ULONG) Release() { LONG n = InterlockedDecrement(&m_ref); if (!n) delete this; return n; }
    STDMETHODIMP CreateInstance(IUnknown* outer, REFIID id, void** p) {
        trace("Factory::CreateInstance");
        if (outer) return CLASS_E_NOAGGREGATION;
        VcamFilter* f = new (std::nothrow) VcamFilter();
        if (!f || !f->m_pin) { delete f; return E_OUTOFMEMORY; }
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
    trace("DllGetClassObject");
    if (id != CLSID_ZanpharVcam) return CLASS_E_CLASSNOTAVAILABLE;
    VcamFactory* f = new (std::nothrow) VcamFactory();
    if (!f) return E_OUTOFMEMORY;
    HRESULT hr = f->QueryInterface(iid, p);
    f->Release();
    return hr;
}
STDAPI DllCanUnloadNow() { return (g_objs == 0 && g_locks == 0) ? S_OK : S_FALSE; }

// ---- per-user registration (HKCU: no admin needed) ----
static wchar_t* guidStr(const GUID& g) {
    wchar_t* s = (wchar_t*)CoTaskMemAlloc(64 * 2);
    if (s) swprintf(s, 64, L"{%08lX-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X}",
        g.Data1, g.Data2, g.Data3, g.Data4[0], g.Data4[1], g.Data4[2], g.Data4[3],
        g.Data4[4], g.Data4[5], g.Data4[6], g.Data4[7]);
    return s;
}
static bool setKeyRoot(HKEY root, const std::wstring& path, const wchar_t* value) {
    HKEY h{};
    if (RegCreateKeyEx(root, path.c_str(), 0, nullptr, 0,
            KEY_WRITE, nullptr, &h, nullptr) != ERROR_SUCCESS) return false;
    LONG r = RegSetValueEx(h, nullptr, 0, REG_SZ, (const BYTE*)value,
        (DWORD)(wcslen(value) + 1) * 2);
    RegCloseKey(h);
    return r == ERROR_SUCCESS;
}
// VideoInputDeviceCategory = 860BB310-5D01-11d0-BD3B-00A0C911CE86
static bool registerFilterUnder(HKEY root, const wchar_t* fg, const wchar_t* mod) {
    std::wstring base = L"Software\\Classes\\CLSID\\";
    base += fg;
    bool ok = setKeyRoot(root, base, kFilterName);
    ok = setKeyRoot(root, base + L"\\InprocServer32", mod) && ok;
    { // ThreadingModel=Both: Frame Server activates the filter from an MTA
        HKEY h{};
        std::wstring p = base + L"\\InprocServer32";
        if (RegOpenKeyEx(root, p.c_str(), 0, KEY_WRITE, &h) == ERROR_SUCCESS) {
            const wchar_t* tm = L"Both";
            RegSetValueEx(h, L"ThreadingModel", 0, REG_SZ, (const BYTE*)tm, 8);
            RegCloseKey(h);
        }
    }
    // Category instance: FriendlyName/CLSID are VALUES under the instance
    // key (not subkeys) - that is the layout the device enumerator reads.
    std::wstring inst = L"Software\\Classes\\CLSID\\"
        L"{860BB310-5D01-11d0-BD3B-00A0C911CE86}\\Instance\\";
    inst += fg;
    HKEY h{};
    if (RegCreateKeyEx(root, inst.c_str(), 0, nullptr, 0,
            KEY_WRITE, nullptr, &h, nullptr) != ERROR_SUCCESS) return false;
    RegSetValueEx(h, L"FriendlyName", 0, REG_SZ, (const BYTE*)kFilterName,
        (DWORD)(wcslen(kFilterName) + 1) * 2);
    RegSetValueEx(h, L"CLSID", 0, REG_SZ, (const BYTE*)fg,
        (DWORD)(wcslen(fg) + 1) * 2);
    RegCloseKey(h);
    return ok;
}
// The machine-wide copy is the one that decides whether Camera, WhatsApp and
// Messenger can use the camera at all: Frame Server runs as LocalService in
// session 0, so a per-user (HKCU) COM registration is invisible to it - the
// filter exists for Chrome/OBS but those apps never enumerate it. Register
// both: HKLM when elevated, HKCU always (desktop apps, no admin needed).
STDAPI DllRegisterServer() {
    wchar_t mod[MAX_PATH]{};
    GetModuleFileName(g_hInst, mod, MAX_PATH);
    wchar_t* fg = guidStr(CLSID_ZanpharVcam);
    if (!fg) return E_OUTOFMEMORY;
    bool machine = registerFilterUnder(HKEY_LOCAL_MACHINE, fg, mod);
    bool user = registerFilterUnder(HKEY_CURRENT_USER, fg, mod);
    CoTaskMemFree(fg);
    if (machine || user) return S_OK;
    return E_ACCESSDENIED;
}
static void unregisterUnder(HKEY root, const wchar_t* fg) {
    std::wstring base = L"Software\\Classes\\CLSID\\";
    base += fg;
    RegDeleteTree(root, (base + L"\\InprocServer32").c_str());
    RegDeleteTree(root, base.c_str());
    std::wstring inst = L"Software\\Classes\\CLSID\\"
        L"{860BB310-5D01-11d0-BD3B-00A0C911CE86}\\Instance\\";
    inst += fg;
    RegDeleteTree(root, inst.c_str()); // clears legacy subkeys too
}
STDAPI DllUnregisterServer() {
    wchar_t* fg = guidStr(CLSID_ZanpharVcam);
    if (!fg) return E_OUTOFMEMORY;
    unregisterUnder(HKEY_LOCAL_MACHINE, fg);
    unregisterUnder(HKEY_CURRENT_USER, fg);
    CoTaskMemFree(fg);
    return S_OK;
}

BOOL APIENTRY DllMain(HINSTANCE h, DWORD r, LPVOID) {
    if (r == DLL_PROCESS_ATTACH) {
        g_hInst = h;
        DisableThreadLibraryCalls(h);
        // A fault here takes down Chrome/OBS, not the app, so report it from
        // inside the host (skipped when the host IS the app).
        zcr::install(L"ZanpharVcam.dll");
    }
    return TRUE;
}
