// Verifies the Zanphar virtual camera end to end:
//  1. enumerates CLSID_VideoInputDeviceCategory, looks for our filter
//  2. builds source -> SampleGrabber -> NullRenderer, runs 4s, counts frames
// Usage: vcam_verify.exe
#define UNICODE
#define _UNICODE
#include <windows.h>
#include <dshow.h>
#include <qedit.h>
#include <cstdio>

static LONG g_frames = 0;
static double g_sum = 0;
static int g_w = 0, g_h = 0, g_yuy2 = 0; // geometry of the connected format
static LONG g_probe = 0;                 // first-frame edge scan done
// MinGW headers lack CLSID_NullRenderer: well-known DirectShow GUID.
static const GUID CLSID_NullRenderer = { 0xc1f400a4, 0x3f08, 0x11d3,
    { 0x9f, 0x0b, 0x00, 0x60, 0x08, 0x03, 0x9e, 0x37 } };

class GrabCB : public ISampleGrabberCB {
    LONG m_ref = 1;
public:
    STDMETHODIMP QueryInterface(REFIID id, void** p) {
        if (!p) return E_POINTER;
        if (id == IID_IUnknown || id == IID_ISampleGrabberCB) {
            *p = this; AddRef(); return S_OK;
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
    STDMETHODIMP BufferCB(double, BYTE* p, long len) {
        if (p && len > 0) {
            long s = 0; for (long i = 0; i < len; i += 101) s += p[i];
            double mean = (double)s / ((len + 100) / 101);
            InterlockedIncrement(&g_frames);
            // approximate running mean via lock-free add of scaled value
            LONG v = (LONG)(mean * 100);
            InterlockedExchangeAdd((LONG*)&g_sum, 0); // placeholder
            static LONG acc = 0, cnt = 0;
            InterlockedExchangeAdd(&acc, v);
            InterlockedIncrement(&cnt);
            if (cnt >= 30) {
                printf("mean brightness x100 avg=%ld over %ld frames\n", acc / cnt, (long)cnt);
                InterlockedExchange(&acc, 0); InterlockedExchange(&cnt, 0);
            }
            // Letterbox probe: print mean luma of both ends of the frame and
            // the middle. Equal ends (dark) with a bright middle = black bars.
            int bpp = g_yuy2 ? 2 : 3;
            if (g_w > 0 && g_h > 0 && len >= (long)g_w * g_h * bpp &&
                    InterlockedExchange(&g_probe, 1) == 0) {
                auto rowMean = [&](int y) {
                    long s = 0, n = 0;
                    for (int x = 0; x < g_w; x += 5) {
                        const BYTE* q = p + (size_t)y * g_w * bpp + (size_t)x * bpp;
                        s += g_yuy2 ? q[0] : q[1];
                        ++n;
                    }
                    return n ? s / n : 0;
                };
                // RGB24 is bottom-up here, YUY2 top-down: print both ends.
                printf("edge rows: a0=%ld a1=%ld a2=%ld | mid=%ld | z2=%ld z1=%ld z0=%ld\n",
                    rowMean(0), rowMean(1), rowMean(2), rowMean(g_h / 2),
                    rowMean(g_h - 3), rowMean(g_h - 2), rowMean(g_h - 1));
            }
        }
        return S_OK;
    }
};

static const GUID kSubYUY2 = { 0x32595559, 0x0000, 0x0010,
    { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 } };

int main(int argc, char** argv) {
    bool direct = false, yuy2 = false;
    int reqW = 0, reqH = 0;
    const wchar_t* dllPath = nullptr;
    for (int i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "direct")) direct = true; // src->null, no grabber
        if (!strcmp(argv[i], "yuy2")) yuy2 = true;     // negotiate YUY2 (browser path)
        // -size WxH pins the format before connecting (4:3 aspect test).
        if (!strcmp(argv[i], "-size") && i + 1 < argc) {
            int ww = 0, hh = 0;
            if (sscanf(argv[++i], "%dx%d", &ww, &hh) == 2) { reqW = ww; reqH = hh; }
        }
        // -dll <path>: instantiate a build directly instead of the registered
        // copy (lets a new filter be tested while a consumer holds the old one).
        if (!strcmp(argv[i], "-dll") && i + 1 < argc) {
            static wchar_t buf[MAX_PATH];
            MultiByteToWideChar(CP_ACP, 0, argv[++i], -1, buf, MAX_PATH);
            dllPath = buf;
        }
    }
    CoInitialize(nullptr);
    bool found = false;
    {
        ICreateDevEnum* de = nullptr;
        if (SUCCEEDED(CoCreateInstance(CLSID_SystemDeviceEnum, nullptr, CLSCTX_INPROC,
                IID_ICreateDevEnum, (void**)&de)) && de) {
            IEnumMoniker* em = nullptr;
            if (SUCCEEDED(de->CreateClassEnumerator(CLSID_VideoInputDeviceCategory, &em, 0)) && em) {
                IMoniker* mk = nullptr;
                while (em->Next(1, &mk, nullptr) == S_OK && mk) {
                    IPropertyBag* bag = nullptr;
                    if (SUCCEEDED(mk->BindToStorage(nullptr, nullptr, IID_IPropertyBag, (void**)&bag)) && bag) {
                        VARIANT v{}; VariantInit(&v);
                        if (SUCCEEDED(bag->Read(L"FriendlyName", &v, nullptr)) && v.vt == VT_BSTR)
                            printf("camera: %ls\n", v.bstrVal);
                        if (v.vt == VT_BSTR && !wcscmp(v.bstrVal, L"Zanphar Broadcaster Camera"))
                            found = true;
                        VariantClear(&v);
                        bag->Release();
                    }
                    mk->Release();
                }
                em->Release();
            }
            de->Release();
        }
    }
    printf("registered: %s\n", found ? "YES" : "NO");
    if (!found) { CoUninitialize(); return 1; }
    // Build source -> grabber -> null renderer and count frames.
    IGraphBuilder* graph = nullptr;
    IMediaControl* control = nullptr;
    IBaseFilter* src = nullptr, * grabF = nullptr, * nullF = nullptr;
    ISampleGrabber* grab = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_FilterGraph, nullptr, CLSCTX_INPROC,
        IID_IGraphBuilder, (void**)&graph);
    if (SUCCEEDED(hr)) hr = graph->QueryInterface(IID_IMediaControl, (void**)&control);
    // Instantiate our filter directly by CLSID (proves DllGetClassObject works).
    static const GUID CLSID_ZV = { 0xe7b6d4a2, 0x8c3f, 0x4e5d,
        { 0x9a, 0x1b, 0x2f, 0x7c, 0x4d, 0x8e, 0x6a, 0x01 } };
    if (dllPath) { // bypass the registry: instantiate this exact build
        HMODULE hm = LoadLibraryW(dllPath);
        if (!hm) { printf("LoadLibrary failed (%lu)\n", GetLastError()); hr = E_FAIL; }
        else {
            typedef HRESULT (WINAPI* PFN)(const GUID&, const GUID&, void**);
            PFN fn = (PFN)GetProcAddress(hm, "DllGetClassObject");
            IClassFactory* cf = nullptr;
            if (!fn || FAILED(fn(CLSID_ZV, IID_IClassFactory, (void**)&cf)) || !cf) {
                printf("DllGetClassObject failed\n"); hr = E_FAIL;
            } else {
                printf("using build: %ls\n", dllPath);
                hr = cf->CreateInstance(nullptr, IID_IBaseFilter, (void**)&src);
                cf->Release();
            }
        }
    } else if (SUCCEEDED(hr)) hr = CoCreateInstance(CLSID_ZV, nullptr, CLSCTX_INPROC_SERVER,
        IID_IBaseFilter, (void**)&src);
    if (SUCCEEDED(hr)) hr = graph->AddFilter(src, L"Zanphar");
    if (SUCCEEDED(hr)) { // dump IAMStreamConfig offers (expect 6: YUY2+RGB24 x3)
        IEnumPins* e = nullptr;
        if (SUCCEEDED(src->EnumPins(&e)) && e) {
            IPin* p = nullptr; ULONG f = 0;
            if (e->Next(1, &p, &f) == S_OK && p) {
                IAMStreamConfig* sc = nullptr;
                if (SUCCEEDED(p->QueryInterface(IID_IAMStreamConfig, (void**)&sc)) && sc) {
                    int n = 0, sz = 0;
                    if (SUCCEEDED(sc->GetNumberOfCapabilities(&n, &sz)))
                        printf("stream caps: count=%d size=%d\n", n, sz);
                    for (int i = 0; i < n; ++i) {
                        AM_MEDIA_TYPE* m = nullptr; VIDEO_STREAM_CONFIG_CAPS caps{};
                        if (SUCCEEDED(sc->GetStreamCaps(i, &m, (BYTE*)&caps)) && m) {
                            bool isY = IsEqualGUID(m->subtype, kSubYUY2) != FALSE;
                            int cw = 0, ch = 0;
                            if (m->pbFormat && m->cbFormat >= sizeof(VIDEOINFOHEADER)) {
                                auto* v = (VIDEOINFOHEADER*)m->pbFormat;
                                cw = v->bmiHeader.biWidth; ch = abs(v->bmiHeader.biHeight);
                            }
                            printf("  cap[%d]: %s %dx%d\n", i, isY ? "YUY2" : "RGB24", cw, ch);
                            if (m->cbFormat && m->pbFormat) CoTaskMemFree(m->pbFormat);
                            if (m->pUnk) m->pUnk->Release();
                            CoTaskMemFree(m);
                        }
                    }
                    sc->Release();
                }
                p->Release();
            }
            e->Release();
        }
    }
    if (SUCCEEDED(hr)) hr = CoCreateInstance(CLSID_SampleGrabber, nullptr, CLSCTX_INPROC_SERVER,
        IID_IBaseFilter, (void**)&grabF);
    if (SUCCEEDED(hr)) hr = grabF->QueryInterface(IID_ISampleGrabber, (void**)&grab);
    if (SUCCEEDED(hr)) {
        // SampleGrabber setup BEFORE connecting: SetBufferSamples tears down
        // the allocator (later calls decommit it and starve the source).
        AM_MEDIA_TYPE mt{}; mt.majortype = MEDIATYPE_Video;
        mt.subtype = yuy2 ? kSubYUY2 : MEDIASUBTYPE_RGB24;
        mt.formattype = FORMAT_VideoInfo;
        printf("requesting subtype: %s\n", yuy2 ? "YUY2" : "RGB24");
        hr = grab->SetMediaType(&mt);
    }
    if (SUCCEEDED(hr)) hr = grab->SetBufferSamples(FALSE);
    if (SUCCEEDED(hr)) {
        GrabCB* cb = new GrabCB();
        hr = grab->SetCallback(cb, 1);
        cb->Release();
    }
    if (!direct) { if (SUCCEEDED(hr)) hr = graph->AddFilter(grabF, L"Grab"); }
    else { grabF->Release(); grabF = nullptr; }
    if (SUCCEEDED(hr)) hr = CoCreateInstance(CLSID_NullRenderer, nullptr, CLSCTX_INPROC_SERVER,
        IID_IBaseFilter, (void**)&nullF);
    if (SUCCEEDED(hr)) hr = graph->AddFilter(nullF, L"Null");
    // Connect pin-to-pin manually (avoids Intelligent Connect surprises).
    if (SUCCEEDED(hr)) {
        IPin* out = nullptr, * inG = nullptr, * outG = nullptr, * inN = nullptr;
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
        out = pin(src, PINDIR_OUTPUT, 0);
        if (out && reqW && reqH) { // force one offered format before connecting
            IAMStreamConfig* sc = nullptr;
            if (SUCCEEDED(out->QueryInterface(IID_IAMStreamConfig, (void**)&sc)) && sc) {
                int n = 0, sz = 0;
                if (SUCCEEDED(sc->GetNumberOfCapabilities(&n, &sz))) {
                    for (int k = 0; k < n; ++k) {
                        AM_MEDIA_TYPE* m = nullptr;
                        VIDEO_STREAM_CONFIG_CAPS caps{};
                        if (FAILED(sc->GetStreamCaps(k, &m, (BYTE*)&caps)) || !m) continue;
                        int cw = 0, ch = 0;
                        if (m->pbFormat && m->cbFormat >= sizeof(VIDEOINFOHEADER)) {
                            auto* v = (VIDEOINFOHEADER*)m->pbFormat;
                            cw = v->bmiHeader.biWidth; ch = abs(v->bmiHeader.biHeight);
                        }
                        bool isY = IsEqualGUID(m->subtype, kSubYUY2) != FALSE;
                        if (cw == reqW && ch == reqH && isY == yuy2)
                            printf("SetFormat %dx%d %s hr=%08lx\n", cw, ch,
                                isY ? "YUY2" : "RGB24", (unsigned long)sc->SetFormat(m));
                        if (m->cbFormat && m->pbFormat) CoTaskMemFree(m->pbFormat);
                        if (m->pUnk) m->pUnk->Release();
                        CoTaskMemFree(m);
                    }
                }
                sc->Release();
            }
        }
        inN = pin(nullF, PINDIR_INPUT, 0);
        if (direct) {
            if (out && inN && SUCCEEDED(graph->Connect(out, inN))) printf("graph connected (direct)\n");
            else { printf("connect failed hr=%08lx\n", hr); hr = E_FAIL; }
        } else {
            inG = pin(grabF, PINDIR_INPUT, 0);
            outG = pin(grabF, PINDIR_OUTPUT, 0);
            if (out && inG && outG && inN &&
                    SUCCEEDED(graph->Connect(out, inG)) &&
                    SUCCEEDED(graph->Connect(outG, inN))) {
                printf("graph connected\n");
            } else { printf("connect failed hr=%08lx\n", hr); hr = E_FAIL; }
        }
        if (SUCCEEDED(hr) && out) { // prove which subtype the filter served
            AM_MEDIA_TYPE cmt{};
            if (SUCCEEDED(out->ConnectionMediaType(&cmt))) {
                bool isY = IsEqualGUID(cmt.subtype, kSubYUY2) != FALSE;
                int cw = 0, ch = 0;
                if (cmt.formattype == FORMAT_VideoInfo && cmt.pbFormat &&
                        cmt.cbFormat >= sizeof(VIDEOINFOHEADER)) {
                    auto* v = (VIDEOINFOHEADER*)cmt.pbFormat;
                    cw = v->bmiHeader.biWidth; ch = abs(v->bmiHeader.biHeight);
                }
                printf("negotiated: %s %dx%d\n", isY ? "YUY2" : "RGB24", cw, ch);
                g_w = cw; g_h = ch; g_yuy2 = isY ? 1 : 0;
                if (yuy2 && !isY) { printf("YUY2 REQUESTED BUT NOT SERVED\n"); hr = E_FAIL; }
                if (cmt.cbFormat && cmt.pbFormat) CoTaskMemFree(cmt.pbFormat);
                if (cmt.pUnk) cmt.pUnk->Release();
            }
        }
        if (out) out->Release(); if (inG) inG->Release();
        if (outG) outG->Release(); if (inN) inN->Release();
    }
    if (SUCCEEDED(hr)) {
        hr = control->Pause();
        printf("Pause hr=%08lx\n", hr);
        IMediaFilter* mfq = nullptr;
        if (src && SUCCEEDED(src->QueryInterface(IID_IMediaFilter, (void**)&mfq)) && mfq) {
            printf("src Pause hr=%08lx\n", mfq->Pause()); mfq->Release();
        }
        if (nullF && SUCCEEDED(nullF->QueryInterface(IID_IMediaFilter, (void**)&mfq)) && mfq) {
            printf("null Pause hr=%08lx\n", mfq->Pause()); mfq->Release();
        }
        // S_FALSE/VFW_S_STATE_INTERMEDIATE from Run is informational
        // (a renderer is still waiting on preroll): the documented client
        // pattern is to Run again until S_OK. Some quartz builds skip the
        // Run-all phase on the first call when Pause was intermediate.
        for (int i = 0; i < 5; ++i) {
            hr = control->Run();
            printf("Run#%d hr=%08lx\n", i, hr);
            if (hr == S_OK) break;
            Sleep(250);
        }
        IMediaFilter* mf = nullptr;
        if (src && SUCCEEDED(src->QueryInterface(IID_IMediaFilter, (void**)&mf)) && mf) {
            FILTER_STATE st = State_Stopped; hr = mf->GetState(0, &st);
            printf("source GetState hr=%08lx state=%d (0=stopped 1=paused 2=running)\n", hr, (int)st);
            if (st != State_Running) hr = VFW_E_WRONG_STATE;
            mf->Release();
        }
    }
    if (SUCCEEDED(hr)) {
        printf("running 4s...\n"); Sleep(4000);
        control->Stop();
        if (direct) { printf("(direct mode: see vcam_dbg.log delivery lines)\n"); }
        else printf("frames delivered: %ld (expect ~120 @30fps)\n", g_frames);
        if (!direct && g_frames < 60) { printf("FRAME FLOW: FAIL\n"); hr = E_FAIL; }
        else printf("FRAME FLOW: OK\n");
    } else printf("graph failed hr=%08lx\n", hr);
    if (grab) grab->Release();
    if (nullF) nullF->Release();
    if (grabF) grabF->Release();
    if (src) src->Release();
    if (control) control->Release();
    if (graph) graph->Release();
    CoUninitialize();
    return SUCCEEDED(hr) ? 0 : 2;
}
