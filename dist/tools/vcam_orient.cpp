// Orientation probe: proves which scanline order the filter delivers.
// Publishes a synthetic frame to the SHM bus (top half WHITE, bottom half
// BLACK), grabs one frame through the real filter graph, and reports whether
// the delivered buffer starts with the top or the bottom of the image.
// Usage: vcam_orient.exe [yuy2|rgb24]  (default yuy2)
// The app must NOT be running (it owns the same SHM bus).
#define UNICODE
#define _UNICODE
#include <windows.h>
#include <dshow.h>
#include <qedit.h>
#include <cstdio>
#include <new>
#include "../src/vcam_shm.h"

static const GUID CLSID_NullRenderer = { 0xc1f400a4, 0x3f08, 0x11d3,
    { 0x9f, 0x0b, 0x00, 0x60, 0x08, 0x03, 0x9e, 0x37 } };
static const GUID kSubYUY2 = { 0x32595559, 0x0000, 0x0010,
    { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 } };

static HANDLE g_stop = nullptr;
static vcam_shm::Header* g_hdr = nullptr;

static DWORD WINAPI tickProc(LPVOID) {
    // Keep the frame fresh: the filter treats frames older than 1.5s as stale.
    uint32_t seq = 0;
    while (WaitForSingleObject(g_stop, 200) != WAIT_OBJECT_0) {
        g_hdr->seq = ++seq;
        g_hdr->tick = GetTickCount();
    }
    return 0;
}

int main(int argc, char** argv) {
    bool yuy2 = argc < 2 || strcmp(argv[1], "rgb24") != 0;
    const int W = 640, H = 480;
    CoInitialize(nullptr);
    HANDLE map = CreateFileMapping(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE,
        0, (DWORD)vcam_shm::kMapSize, vcam_shm::kMapName);
    if (!map) { printf("FAIL: cannot create SHM\n"); return 2; }
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        // Bus squatted by a stale publisher (seen: a sibling Zanphar tool
        // holding a 10-min-old frame). Take it over: open for write and
        // publish fresh frames; a live app would overwrite us anyway.
        printf("bus busy - taking over stale publisher\n");
        CloseHandle(map);
        map = OpenFileMapping(FILE_MAP_READ | FILE_MAP_WRITE, FALSE,
            vcam_shm::kMapName);
        if (!map) { printf("FAIL: cannot open SHM\n"); return 2; }
    }
    void* view = MapViewOfFile(map, FILE_MAP_WRITE, 0, 0, vcam_shm::kMapSize);
    if (!view) { printf("FAIL: cannot map SHM\n"); CloseHandle(map); return 2; }
    // Hold the mutex open for the probe's lifetime: the filter opens it
    // once at stream start, and a mutex with no handles is destroyed.
    HANDLE mtx = OpenMutex(MUTEX_ALL_ACCESS, FALSE, vcam_shm::kMutexName);
    if (!mtx) mtx = CreateMutex(nullptr, FALSE, vcam_shm::kMutexName);
    g_hdr = (vcam_shm::Header*)view;
    g_hdr->magic = vcam_shm::kMagic;
    g_hdr->version = vcam_shm::kVersion;
    g_hdr->w = W; g_hdr->h = H; g_hdr->seq = 1;
    g_hdr->tick = GetTickCount();
    // Top half white, bottom half black (order-independent colors).
    uint8_t* px = (uint8_t*)view + sizeof(vcam_shm::Header);
    for (int y = 0; y < H; ++y)
        memset(px + (size_t)y * W * 3, y < H / 2 ? 255 : 0, (size_t)W * 3);
    g_stop = CreateEvent(nullptr, TRUE, FALSE, nullptr);
    HANDLE tick = CreateThread(nullptr, 0, tickProc, nullptr, 0, nullptr);

    HRESULT hr = S_OK;
    IGraphBuilder* graph = nullptr;
    IMediaControl* control = nullptr;
    IBaseFilter* src = nullptr, * grabF = nullptr, * nullF = nullptr;
    ISampleGrabber* grab = nullptr;
    static const GUID CLSID_ZV = { 0xe7b6d4a2, 0x8c3f, 0x4e5d,
        { 0x9a, 0x1b, 0x2f, 0x7c, 0x4d, 0x8e, 0x6a, 0x01 } };
    if (SUCCEEDED(hr)) hr = CoCreateInstance(CLSID_FilterGraph, nullptr, CLSCTX_INPROC,
        IID_IGraphBuilder, (void**)&graph);
    if (SUCCEEDED(hr)) hr = graph->QueryInterface(IID_IMediaControl, (void**)&control);
    if (SUCCEEDED(hr)) hr = CoCreateInstance(CLSID_ZV, nullptr, CLSCTX_INPROC_SERVER,
        IID_IBaseFilter, (void**)&src);
    if (SUCCEEDED(hr)) hr = graph->AddFilter(src, L"Zanphar");
    if (SUCCEEDED(hr)) hr = CoCreateInstance(CLSID_SampleGrabber, nullptr, CLSCTX_INPROC_SERVER,
        IID_IBaseFilter, (void**)&grabF);
    if (SUCCEEDED(hr)) hr = grabF->QueryInterface(IID_ISampleGrabber, (void**)&grab);
    if (SUCCEEDED(hr)) {
        AM_MEDIA_TYPE mt{}; mt.majortype = MEDIATYPE_Video;
        mt.subtype = yuy2 ? kSubYUY2 : MEDIASUBTYPE_RGB24;
        mt.formattype = FORMAT_VideoInfo;
        hr = grab->SetMediaType(&mt);
    }
    if (SUCCEEDED(hr)) hr = grab->SetBufferSamples(TRUE);
    if (SUCCEEDED(hr)) hr = graph->AddFilter(grabF, L"Grab");
    if (SUCCEEDED(hr)) hr = CoCreateInstance(CLSID_NullRenderer, nullptr, CLSCTX_INPROC_SERVER,
        IID_IBaseFilter, (void**)&nullF);
    if (SUCCEEDED(hr)) hr = graph->AddFilter(nullF, L"Null");
    auto pin = [](IBaseFilter* f, PIN_DIRECTION d, int idx) -> IPin* {
        IEnumPins* e = nullptr; IPin* p = nullptr; ULONG f2 = 0;
        if (FAILED(f->EnumPins(&e)) || !e) return nullptr;
        int i = 0;
        while (e->Next(1, &p, &f2) == S_OK && p) {
            PIN_DIRECTION pd{}; p->QueryDirection(&pd);
            if (pd == d && i++ == idx) { e->Release(); return p; }
            p->Release(); p = nullptr;
        }
        e->Release(); return nullptr;
    };
    IPin* out = nullptr, * inG = nullptr, * outG = nullptr, * inN = nullptr;
    int DW = W, DH = H; // negotiated size (Intelligent Connect may upscale)
    if (SUCCEEDED(hr)) {
        out = pin(src, PINDIR_OUTPUT, 0);
        inG = pin(grabF, PINDIR_INPUT, 0);
        outG = pin(grabF, PINDIR_OUTPUT, 0);
        inN = pin(nullF, PINDIR_INPUT, 0);
        if (out && inG && outG && inN &&
                SUCCEEDED(graph->Connect(out, inG)) &&
                SUCCEEDED(graph->Connect(outG, inN))) {
            printf("graph connected (%s)\n", yuy2 ? "YUY2" : "RGB24");
            AM_MEDIA_TYPE cmt{};
            if (SUCCEEDED(out->ConnectionMediaType(&cmt))) {
                if (cmt.formattype == FORMAT_VideoInfo && cmt.pbFormat &&
                        cmt.cbFormat >= sizeof(VIDEOINFOHEADER)) {
                    auto* v = (VIDEOINFOHEADER*)cmt.pbFormat;
                    DW = v->bmiHeader.biWidth; DH = abs(v->bmiHeader.biHeight);
                }
                if (cmt.cbFormat && cmt.pbFormat) CoTaskMemFree(cmt.pbFormat);
                if (cmt.pUnk) cmt.pUnk->Release();
            }
            printf("negotiated: %dx%d\n", DW, DH);
        } else { printf("connect failed\n"); hr = E_FAIL; }
    }
    long firstMean = -1, lastMean = -1;
    if (SUCCEEDED(hr)) {
        // Snapshot what is actually on the bus right now (detects a fight
        // with another publisher overwriting our pattern/header).
        auto* bh = (vcam_shm::Header*)view;
        uint8_t* bp = (uint8_t*)view + sizeof(vcam_shm::Header);
        int bw = bh->w, bhn = bh->h;
        long bTop = 0, bBot = 0;
        if (bh->magic == vcam_shm::kMagic && bw > 0 && bhn > 0 &&
                bw <= 1920 && bhn <= 1080) {
            for (int x = 0; x < bw * 3; x += 3) {
                bTop += bp[x] + bp[x+1] + bp[x+2];
                uint8_t* last = bp + (size_t)(bhn - 1) * bw * 3;
                bBot += last[x] + last[x+1] + last[x+2];
            }
            bTop /= (bw * 3); bBot /= (bw * 3);
        }
        DWORD age = (GetTickCount() - bh->tick) & 0xFFFFFFFF;
        printf("bus now: %dx%d seq=%u tickAge=%lums topMean=%ld botMean=%ld\n",
            bw, bhn, (unsigned)bh->seq, (unsigned long)age, bTop, bBot);
        hr = control->Run();
        Sleep(2000); // let frames flow, then snapshot the latest buffer
        long size = 0;
        if (SUCCEEDED(hr) && SUCCEEDED(grab->GetCurrentBuffer(&size, nullptr)) && size > 0) {
            uint8_t* buf = new (std::nothrow) uint8_t[size];
            if (buf && SUCCEEDED(grab->GetCurrentBuffer(&size, (long*)buf))) {
                if (yuy2) {
                    int stride = ((DW * 2 + 3) & ~3);
                    long s0 = 0, s1 = 0;
                    for (int x = 0; x < DW; ++x) { s0 += buf[x * 2]; s1 += buf[(DH - 1) * stride + x * 2]; }
                    firstMean = s0 / DW; lastMean = s1 / DW; // Y samples only
                } else {
                    int stride = ((DW * 3 + 3) & ~3);
                    long s0 = 0, s1 = 0;
                    for (int x = 0; x < DW * 3; ++x) { s0 += buf[x]; s1 += buf[(DH - 1) * stride + x]; }
                    firstMean = s0 / (DW * 3); lastMean = s1 / (DW * 3);
                }
                printf("first-row mean=%ld last-row mean=%ld\n", firstMean, lastMean);
            } else hr = E_FAIL;
            delete[] buf;
        } else hr = E_FAIL;
        control->Stop();
    }
    bool topDown = firstMean > 200 && lastMean < 50;
    bool bottomUp = firstMean < 50 && lastMean > 200;
    const char* order = topDown ? "TOP-DOWN" : bottomUp ? "BOTTOM-UP" : "MIXED/UNCLEAR";
    bool correct = yuy2 ? topDown : bottomUp; // YUV: top-down; RGB: bottom-up
    printf("delivered: %s (expected %s) -> %s\n", order,
        yuy2 ? "TOP-DOWN" : "BOTTOM-UP", correct ? "ORIENTATION OK" : "ORIENTATION WRONG");
    if (out) out->Release(); if (inG) inG->Release();
    if (outG) outG->Release(); if (inN) inN->Release();
    if (grab) grab->Release();
    if (nullF) nullF->Release();
    if (grabF) grabF->Release();
    if (src) src->Release();
    if (control) control->Release();
    if (graph) graph->Release();
    SetEvent(g_stop); WaitForSingleObject(tick, 1000);
    UnmapViewOfFile(view); CloseHandle(map);
    if (mtx) CloseHandle(mtx);
    CoUninitialize();
    return (SUCCEEDED(hr) && correct) ? 0 : 1;
}
