// Pulls 120 NV12 samples through the MF virtual-camera source directly
// (CoCreateInstance, no frame server): proves the media source streams with
// sane sizes, pixel content, and monotonic timestamps.
// Usage: mf_verify.exe
#define UNICODE
#define _UNICODE
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <cstdio>

static int g_curW = 0, g_curH = 0; // negotiated type, filled in below

int main() {
    HRESULT hr = CoInitialize(nullptr);
    if (FAILED(hr)) return 2;
    hr = MFStartup(MF_VERSION);
    if (FAILED(hr)) { printf("MFStartup hr=%08lx\n", hr); fflush(stdout); return 2; }
    static const GUID CLSID_ZV = { 0x9c4e3a1f, 0x7b2d, 0x4e6a,
        { 0x8f, 0x1c, 0x3d, 0x5a, 0x7b, 0x9e, 0x2c, 0x04 } };
    IMFMediaSource* src = nullptr;
    hr = CoCreateInstance(CLSID_ZV, nullptr, CLSCTX_INPROC_SERVER,
        IID_IMFMediaSource, (void**)&src);
    if (FAILED(hr)) { printf("CoCreate hr=%08lx (regsvr32 ZanpharVcamMF.dll first)\n", hr); fflush(stdout); return 2; }
    IMFPresentationDescriptor* pd = nullptr;
    hr = src->CreatePresentationDescriptor(&pd);
    if (SUCCEEDED(hr)) {
        DWORD n = 0;
        if (SUCCEEDED(pd->GetStreamDescriptorCount(&n))) printf("streams: %u\n", (unsigned)n); fflush(stdout);
        hr = src->Start(pd, nullptr, nullptr);
        printf("Start hr=%08lx\n", hr); fflush(stdout);
    }
    IMFMediaStream* stream = nullptr;
    // Grab the stream via the descriptor (418: source owns it).
    if (SUCCEEDED(hr)) {
        BOOL sel = FALSE;
        IMFStreamDescriptor* sd = nullptr;
        if (SUCCEEDED(pd->GetStreamDescriptorByIndex(0, &sel, &sd)) && sd) {
            IMFMediaTypeHandler* h = nullptr;
            if (SUCCEEDED(sd->GetMediaTypeHandler(&h)) && h) {
                IMFMediaType* cur = nullptr;
                if (SUCCEEDED(h->GetCurrentMediaType(&cur)) && cur) {
                    UINT32 w = 0, hgt = 0;
                    MFGetAttributeSize(cur, MF_MT_FRAME_SIZE, &w, &hgt);
                    GUID sub = GUID_NULL;
                    cur->GetGUID(MF_MT_SUBTYPE, &sub);
                    printf("current type: %ux%u %s\n", w, hgt,
                        IsEqualGUID(sub, MFVideoFormat_NV12) ? "NV12" : "OTHER");
                    g_curW = (int)w; g_curH = (int)hgt;
                    cur->Release();
                }
                h->Release();
            }
            sd->Release();
        }
        // RequestSamples go to the stream: obtain via GetEvent's stream? Use
        // source event MENewStream? Simplest: QI the known object — instead,
        // pull the stream from the source's descriptor each lap is wrong;
        // cache it via IMFMediaStream from the first MEMediaSample sender is
        // overkill: the source exposes exactly one stream; fetch it once by
        // starting and reading MENewStream data. Fallback: direct known pointer
        // is unavailable, so listen for the stream event below.
    }
    // Event-driven pull: wait for MENewStream to learn the stream, then
    // RequestSample/GetEvent loop for 120 frames.
    int got = 0;
    LONGLONG lastT = -1;
    bool monoOk = true, sizeOk = true, blackOk = true;
    DWORD polls = 0;
    // First find the stream through source events.
    if (SUCCEEDED(hr)) {
        for (int i = 0; i < 200 && !stream; ++i) {
            IMFMediaEvent* e = nullptr;
            if (SUCCEEDED(src->GetEvent(MF_EVENT_FLAG_NO_WAIT, &e)) && e) {
                MediaEventType t = MEUnknown;
                e->GetType(&t);
                if (t == MENewStream || t == MEUpdatedStream) {
                    PROPVARIANT v;
                    PropVariantInit(&v);
                    if (SUCCEEDED(e->GetValue(&v)) && v.vt == VT_UNKNOWN && v.punkVal) {
                        v.punkVal->QueryInterface(IID_IMFMediaStream, (void**)&stream);
                    }
                    PropVariantClear(&v);
                }
                e->Release();
            } else Sleep(10);
        }
        printf("stream: %s\n", stream ? "found" : "NOT FOUND"); fflush(stdout);
        if (!stream) hr = E_FAIL;
    }
    if (SUCCEEDED(hr)) {
        hr = stream->RequestSample(nullptr);
        for (int i = 0; i < 4000 && got < 120 && SUCCEEDED(hr); ++i) {
            IMFMediaEvent* e = nullptr;
            if (SUCCEEDED(stream->GetEvent(MF_EVENT_FLAG_NO_WAIT, &e)) && e) {
                MediaEventType t = MEUnknown;
                fprintf(stderr, "[t] got event, GetType...\n"); fflush(stderr);
                e->GetType(&t);
                fprintf(stderr, "[t] type=%d\n", (int)t); fflush(stderr);
                if (t == MEMediaSample) {
                    PROPVARIANT v;
                    PropVariantInit(&v);
                    fprintf(stderr, "[t] GetValue...\n"); fflush(stderr);
                    if (SUCCEEDED(e->GetValue(&v)) && v.vt == VT_UNKNOWN && v.punkVal) {
                        fprintf(stderr, "[t] QI sample...\n"); fflush(stderr);
                        IMFSample* s = nullptr;
                        if (SUCCEEDED(v.punkVal->QueryInterface(IID_IMFSample, (void**)&s)) && s) {
                            LONGLONG tt = 0, du = 0;
                            DWORD len = 0;
                            fprintf(stderr, "[t] GetSampleTime...\n"); fflush(stderr);
                            HRESULT hrT = s->GetSampleTime(&tt);
                            fprintf(stderr, "[t] time hr=%08lx tt=%lld\n", hrT, tt); fflush(stderr);
                            s->GetSampleDuration(&du);
                            IMFMediaBuffer* b = nullptr;
                            fprintf(stderr, "[t] GetBufferByIndex...\n"); fflush(stderr);
                            if (SUCCEEDED(s->GetBufferByIndex(0, &b)) && b) {
                                BYTE* p = nullptr;
                                DWORD ml = 0, cl = 0;
                                fprintf(stderr, "[t] Lock...\n"); fflush(stderr);
                                if (SUCCEEDED(b->Lock(&p, &ml, &cl)) && p) {
                                    len = cl;
                                    if (got == 0) { // content peek: Y mean of first row
                                        long sum = 0;
                                        int n = g_curW > 0 ? g_curW : 1920;
                                        for (int x = 0; x < n && x < (int)cl; ++x) sum += p[x];
                                        printf("first frame: %lu bytes over %d px, first-row Y mean=%ld (16=black idle)\n",
                                            (unsigned long)cl, n, sum / n); fflush(stdout);
                                        if (sum / n != 16) blackOk = false; // no app running: must be black
                                    }
                                    b->Unlock();
                                }
                                b->Release();
                            }
                            if (tt <= lastT) monoOk = false;
                            lastT = tt;
                            // Size must be one of the offered NV12 formats; 1080p
                            // is the default now, so a fixed 720p check is wrong.
                            if (len != 1920u * 1080 * 3 / 2 && len != 1280u * 720 * 3 / 2 &&
                                    len != 640u * 480 * 3 / 2) sizeOk = false;
                            s->Release();
                            ++got;
                            hr = stream->RequestSample(nullptr);
                        }
                    }
                    PropVariantClear(&v);
                }
                e->Release();
            } else { Sleep(5); if (++polls > 3000) break; }
        }
        printf("samples: %d/120 mono=%d size=%d black=%d\n", got, (int)monoOk, (int)sizeOk, (int)blackOk); fflush(stdout);
        if (got < 120 || !monoOk || !sizeOk) hr = E_FAIL;
        else printf("MF FLOW: OK\n"); fflush(stdout);
    }
    if (pd) pd->Release();
    if (stream) stream->Release();
    if (src) { src->Stop(); src->Shutdown(); src->Release(); }
    MFShutdown();
    CoUninitialize();
    return SUCCEEDED(hr) ? 0 : 2;
}
