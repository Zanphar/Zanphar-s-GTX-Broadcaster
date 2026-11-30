// mf_frame: pull NV12 frames from the Zanphar MF virtual camera at a chosen
// size and dump the last one, so letterboxing can be measured in real pixels
// instead of being reasoned about from the source.
// Usage: mf_frame.exe <width> <height> <out.nv12> [frames]
#define UNICODE
#define _UNICODE
// mfidl.h gates IMFMediaSourceEx on WINVER >= Win8; the hand-declared
// IMFMediaSource2 in vcammf_if.h derives from it.
#define WINVER 0x0A00
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mferror.h>
#include <cstdio>
#include <cstdlib>
#include <vector>
#include "../src/vcammf_if.h"

static const GUID CLSID_ZV = { 0x9c4e3a1f, 0x7b2d, 0x4e6a,
    { 0x8f, 0x1c, 0x3d, 0x5a, 0x7b, 0x9e, 0x2c, 0x04 } };

static void makeNV12(int w, int h, IMFMediaType** out) {
    IMFMediaType* t = nullptr;
    MFCreateMediaType(&t);
    t->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    t->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
    MFSetAttributeSize(t, MF_MT_FRAME_SIZE, (UINT32)w, (UINT32)h);
    MFSetAttributeRatio(t, MF_MT_FRAME_RATE, 30, 1);
    *out = t;
}

int main(int argc, char** argv) {
    const int wantW = argc > 1 ? atoi(argv[1]) : 640;
    const int wantH = argc > 2 ? atoi(argv[2]) : 480;
    const char* outPath = argc > 3 ? argv[3] : "mf_frame.nv12";
    const int wantFrames = argc > 4 ? atoi(argv[4]) : 10;
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    MFStartup(MF_VERSION);

    IMFMediaSource* src = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_ZV, nullptr, CLSCTX_INPROC_SERVER,
        IID_IMFMediaSource, (void**)&src);
    if (FAILED(hr)) { printf("CoCreate hr=%08lx\n", (unsigned long)hr); return 2; }

    IMFPresentationDescriptor* pd = nullptr;
    hr = src->CreatePresentationDescriptor(&pd);
    if (FAILED(hr)) { printf("CreatePresentationDescriptor hr=%08lx\n", (unsigned long)hr); return 2; }

    // What the source offers, read through the stream descriptor's handler.
    BOOL sel = FALSE;
    IMFStreamDescriptor* sd = nullptr;
    if (SUCCEEDED(pd->GetStreamDescriptorByIndex(0, &sel, &sd)) && sd) {
        IMFMediaTypeHandler* h = nullptr;
        HRESULT hh = sd->GetMediaTypeHandler(&h);
        printf("handler hr=%08lx\n", (unsigned long)hh);
        if (SUCCEEDED(hh) && h) {
            DWORD n = 0;
            h->GetMediaTypeCount(&n);
            printf("types=%lu\n", (unsigned long)n);
            for (DWORD i = 0; i < n; ++i) {
                IMFMediaType* t = nullptr;
                if (SUCCEEDED(h->GetMediaTypeByIndex(i, &t)) && t) {
                    UINT32 tw = 0, th = 0;
                    MFGetAttributeSize(t, MF_MT_FRAME_SIZE, &tw, &th);
                    GUID sub = GUID_NULL;
                    t->GetGUID(MF_MT_SUBTYPE, &sub);
                    printf("  type[%lu] %ux%u %s\n", (unsigned long)i, tw, th,
                        IsEqualGUID(sub, MFVideoFormat_NV12) ? "NV12" : "other");
                    t->Release();
                }
            }
            h->Release();
        }
        sd->Release();
    }

    // Ask for the size the way the Frame Server does: IMFMediaSource2::SetMediaType.
    IMyMediaSource2* src2 = nullptr;
    HRESULT hr2 = src->QueryInterface(IID_IMyMediaSource2, (void**)&src2);
    printf("IMFMediaSource2 hr=%08lx\n", (unsigned long)hr2);
    IMFMediaType* want = nullptr;
    makeNV12(wantW, wantH, &want);
    if (SUCCEEDED(hr2) && src2) {
        HRESULT s = src2->SetMediaType(0, want);
        printf("SetMediaType %dx%d hr=%08lx\n", wantW, wantH, (unsigned long)s);
        src2->Release();
    }
    if (want) want->Release();

    hr = src->Start(pd, nullptr, nullptr);
    printf("Start hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) return 2;

    IMFMediaStream* stream = nullptr;
    for (int i = 0; i < 300 && !stream; ++i) {
        IMFMediaEvent* e = nullptr;
        if (SUCCEEDED(src->GetEvent(MF_EVENT_FLAG_NO_WAIT, &e)) && e) {
            MediaEventType t = MEUnknown;
            e->GetType(&t);
            if (t == MENewStream || t == MEUpdatedStream) {
                PROPVARIANT v;
                PropVariantInit(&v);
                if (SUCCEEDED(e->GetValue(&v)) && v.vt == VT_UNKNOWN && v.punkVal)
                    v.punkVal->QueryInterface(IID_IMFMediaStream, (void**)&stream);
                PropVariantClear(&v);
            }
            e->Release();
        } else Sleep(10);
    }
    if (!stream) { printf("stream NOT FOUND\n"); return 2; }

    std::vector<BYTE> frame;
    int got = 0;
    hr = stream->RequestSample(nullptr);
    for (int i = 0; i < 4000 && got < wantFrames && SUCCEEDED(hr); ++i) {
        IMFMediaEvent* e = nullptr;
        if (SUCCEEDED(stream->GetEvent(MF_EVENT_FLAG_NO_WAIT, &e)) && e) {
            MediaEventType t = MEUnknown;
            e->GetType(&t);
            if (t == MEMediaSample) {
                PROPVARIANT v;
                PropVariantInit(&v);
                if (SUCCEEDED(e->GetValue(&v)) && v.vt == VT_UNKNOWN && v.punkVal) {
                    IMFSample* s = nullptr;
                    if (SUCCEEDED(v.punkVal->QueryInterface(IID_IMFSample, (void**)&s)) && s) {
                        IMFMediaBuffer* b = nullptr;
                        if (SUCCEEDED(s->GetBufferByIndex(0, &b)) && b) {
                            BYTE* p = nullptr;
                            DWORD ml = 0, cl = 0;
                            if (SUCCEEDED(b->Lock(&p, &ml, &cl)) && p && cl) {
                                frame.assign(p, p + cl);
                                b->Unlock();
                            }
                            b->Release();
                        }
                        s->Release();
                        ++got;
                        hr = stream->RequestSample(nullptr);
                    }
                }
                PropVariantClear(&v);
            }
            e->Release();
        } else Sleep(5);
    }
    if (frame.empty()) { printf("no samples\n"); return 2; }

    const size_t expect = (size_t)wantW * wantH * 3 / 2;
    printf("frames=%d bytes=%lu expected=%lu\n", got, (unsigned long)frame.size(),
        (unsigned long)expect);
    // Y mean per horizontal band, sixteen bands: black bars are visible here.
    for (int band = 0; band < 16; ++band) {
        int y0 = wantH * band / 16, y1 = wantH * (band + 1) / 16;
        long long sum = 0;
        for (int y = y0; y < y1; ++y)
            for (int x = 0; x < wantW; ++x) sum += frame[(size_t)y * wantW + x];
        printf("band %2d rows %3d-%3d  Y=%5.1f\n", band, y0, y1 - 1,
            y1 > y0 ? (double)sum / ((double)(y1 - y0) * wantW) : 0.0);
    }
    FILE* f = fopen(outPath, "wb");
    if (f) { fwrite(frame.data(), 1, frame.size(), f); fclose(f); printf("wrote %s\n", outPath); }
    return 0;
}
