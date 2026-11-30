// Reproduces Chromium's DirectShow open sequence (NOT a manual pin connect):
// CoCreate filter by CLSID -> AddFilter -> ICaptureGraphBuilder2::RenderStream
// (PIN_CATEGORY_CAPTURE, MEDIATYPE_Video, source, NULL, sample-grabber sink)
// -> NullRenderer -> Run -> count delivered frames.
// If this fails where vcam_verify's manual Connect succeeds, we have
// reproduced the Messenger/Chrome failure locally and can iterate on it.
// Usage: vcam_chrome.exe [yuy2|rgb24]
#define UNICODE
#define _UNICODE
#include <windows.h>
#include <dshow.h>
#include <qedit.h>
#include <cstdio>

static const GUID CLSID_NullRenderer = { 0xc1f400a4, 0x3f08, 0x11d3,
    { 0x9f, 0x0b, 0x00, 0x60, 0x08, 0x03, 0x9e, 0x37 } };
static const GUID kSubYUY2 = { 0x32595559, 0x0000, 0x0010,
    { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 } };

static LONG g_frames = 0;
class GrabCB : public ISampleGrabberCB {
    LONG m_ref = 1;
public:
    STDMETHODIMP QueryInterface(REFIID id, void** p) {
        if (!p) return E_POINTER;
        if (id == IID_IUnknown || id == IID_ISampleGrabberCB) { *p = this; AddRef(); return S_OK; }
        *p = nullptr; return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() { return InterlockedIncrement(&m_ref); }
    STDMETHODIMP_(ULONG) Release() { LONG n = InterlockedDecrement(&m_ref); if (!n) delete this; return n; }
    STDMETHODIMP SampleCB(double, IMediaSample*) { return S_OK; }
    STDMETHODIMP BufferCB(double, BYTE*, long) { InterlockedIncrement(&g_frames); return S_OK; }
};

int main(int argc, char** argv) {
    bool yuy2 = argc < 2 || strcmp(argv[1], "rgb24") != 0;
    CoInitialize(nullptr);
    HRESULT hr = S_OK;
    IGraphBuilder* graph = nullptr;
    ICaptureGraphBuilder2* cap = nullptr;
    IMediaControl* control = nullptr;
    IBaseFilter* src = nullptr, * grabF = nullptr, * nullF = nullptr;
    ISampleGrabber* grab = nullptr;
    static const GUID CLSID_ZV = { 0xe7b6d4a2, 0x8c3f, 0x4e5d,
        { 0x9a, 0x1b, 0x2f, 0x7c, 0x4d, 0x8e, 0x6a, 0x01 } };
    if (SUCCEEDED(hr)) hr = CoCreateInstance(CLSID_FilterGraph, nullptr, CLSCTX_INPROC,
        IID_IGraphBuilder, (void**)&graph);
    if (SUCCEEDED(hr)) hr = CoCreateInstance(CLSID_CaptureGraphBuilder2, nullptr, CLSCTX_INPROC,
        IID_ICaptureGraphBuilder2, (void**)&cap);
    if (SUCCEEDED(hr)) hr = cap->SetFiltergraph(graph);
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
    if (SUCCEEDED(hr)) hr = grab->SetBufferSamples(FALSE);
    if (SUCCEEDED(hr)) {
        GrabCB* cb = new GrabCB();
        hr = grab->SetCallback(cb, 1);
        cb->Release();
    }
    if (SUCCEEDED(hr)) hr = graph->AddFilter(grabF, L"Grab");
    if (SUCCEEDED(hr)) hr = CoCreateInstance(CLSID_NullRenderer, nullptr, CLSCTX_INPROC_SERVER,
        IID_IBaseFilter, (void**)&nullF);
    if (SUCCEEDED(hr)) hr = graph->AddFilter(nullF, L"Null");
    // Chrome-style: RenderStream from capture pin through the grabber sink.
    if (SUCCEEDED(hr)) {
        hr = cap->RenderStream(&PIN_CATEGORY_CAPTURE, &MEDIATYPE_Video,
            (IUnknown*)src, NULL, (IBaseFilter*)grabF);
        printf("RenderStream src->grab hr=%08lx\n", hr);
    }
    if (SUCCEEDED(hr)) {
        hr = cap->RenderStream(NULL, NULL, (IUnknown*)grabF, NULL, (IBaseFilter*)nullF);
        printf("RenderStream grab->null hr=%08lx\n", hr);
    }
    if (SUCCEEDED(hr)) {
        for (int i = 0; i < 5; ++i) {
            hr = control->Run();
            printf("Run#%d hr=%08lx\n", i, hr);
            if (hr == S_OK) break;
            Sleep(250);
        }
    }
    if (SUCCEEDED(hr)) {
        printf("running 4s...\n"); Sleep(4000);
        control->Stop();
        printf("frames delivered: %ld (expect ~120 @30fps)\n", g_frames);
        if (g_frames < 60) { printf("FRAME FLOW: FAIL\n"); hr = E_FAIL; }
        else printf("FRAME FLOW: OK (RenderStream path works)\n");
    } else printf("graph failed hr=%08lx\n", hr);
    if (grab) grab->Release();
    if (nullF) nullF->Release();
    if (grabF) grabF->Release();
    if (src) src->Release();
    if (control) control->Release();
    if (cap) cap->Release();
    if (graph) graph->Release();
    CoUninitialize();
    return SUCCEEDED(hr) ? 0 : 2;
}
