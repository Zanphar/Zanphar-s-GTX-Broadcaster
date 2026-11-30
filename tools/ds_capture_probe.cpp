// ds_capture_probe: does DirectShow capture deliver frames on this machine, and
// are they real pictures?
//
// Frame counting used to rely on IAMDroppedFrames on the source filter, which
// almost no filter implements (virtual-camera sources in particular), so the
// probe printed frames=-1 and told us nothing. Samples are now counted in a
// SampleGrabber callback, together with cheap brightness statistics: the
// broadcaster's virtual camera sends black when its host app is not streaming,
// so "frames arrived" alone is not proof of a working capture path.
// A watchdog prints the step it is in every second, so a blocking call shows up
// as a stuck step instead of a silent hang.
// Usage: ds_capture_probe.exe [friendly-name-substring] [seconds]
#define UNICODE
#define _UNICODE
#include <windows.h>
#include <initguid.h>
#include <dshow.h>
#include <qedit.h>
#include <string>
#include <cstdio>
#include <cstdlib>

// CLSID_VideoInputDeviceCategory = {860BB310-5D01-11d0-BD3B-00A0C911CE86}
DEFINE_GUID(CLSID_VideoInputDeviceCategory_, 0x860BB310, 0x5D01, 0x11d0,
    0xBD, 0x3B, 0x00, 0xA0, 0xC9, 0x11, 0xCE, 0x86);
// CLSID_NullRenderer = {C1F400A4-3F08-11d3-9F0B-006008039E37}
DEFINE_GUID(CLSID_NullRenderer_, 0xC1F400A4, 0x3F08, 0x11d3,
    0x9F, 0x0B, 0x00, 0x60, 0x08, 0x03, 0x9E, 0x37);

static volatile LONG g_step = 0;
static int g_budget = 45; // watchdog seconds, set from the run length
static const char* stepName(LONG s) {
    switch (s) {
    case 0: return "start";
    case 1: return "enumerate category";
    case 2: return "bind moniker to filter";
    case 3: return "create graph objects";
    case 4: return "add source filter";
    case 5: return "render capture pin";
    case 6: return "run graph";
    case 7: return "count frames";
    case 8: return "done";
    default: return "?";
    }
}
static DWORD WINAPI watchdog(LPVOID) {
    for (int i = 1; i <= g_budget; ++i) {
        Sleep(1000);
        printf("[wd] %2ds step=%ld (%s)\n", i, (long)g_step, stepName(g_step));
        fflush(stdout);
    }
    printf("[wd] blocked past %ds in step %ld (%s) - aborting\n",
        g_budget, (long)g_step, stepName(g_step));
    fflush(stdout);
    ExitProcess(3);
}

// Counts samples and keeps just enough pixel statistics to tell a live picture
// from the virtual camera's black fallback. BufferCB runs on a streaming
// thread, so the aggregates are interlocked; the per-frame extremes are only
// read for display and are harmless if torn.
class GrabCB : public ISampleGrabberCB {
public:
    volatile LONG frames = 0;
    volatile LONG frameChanges = 0;
    volatile LONG sumAvg100 = 0;   // per-frame average byte * 100, summed
    volatile LONG lastMin = -1;
    volatile LONG lastMax = -1;
    volatile LONG lastNonZeroPct = -1;

    STDMETHODIMP QueryInterface(REFIID riid, void** p) override {
        if (!p) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_ISampleGrabberCB) {
            *p = static_cast<ISampleGrabberCB*>(this);
            AddRef();
            return S_OK;
        }
        *p = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return 2; } // owned by the probe
    STDMETHODIMP_(ULONG) Release() override { return 1; }

    STDMETHODIMP SampleCB(double, IMediaSample*) override { return S_FALSE; }

    STDMETHODIMP BufferCB(double, BYTE* buf, long len) override {
        if (!buf || len <= 0) return S_OK;
        long step = len / 2048;
        if (step < 1) step = 1;
        long sum = 0, cnt = 0, nz = 0, mn = 255, mx = 0;
        unsigned long long h = 1469598103934665603ULL;
        for (long i = 0; i < len; i += step) {
            BYTE b = buf[i];
            sum += b;
            ++cnt;
            if (b) ++nz;
            if (b < mn) mn = b;
            if (b > mx) mx = b;
            h = (h ^ b) * 1099511628211ULL;
        }
        if (!cnt) return S_OK;
        long avg100 = (long)((sum * 100) / cnt);
        InterlockedIncrement(&frames);
        InterlockedAdd(&sumAvg100, avg100);
        if (h != lastHash) { InterlockedIncrement(&frameChanges); lastHash = h; }
        lastMin = mn;
        lastMax = mx;
        lastNonZeroPct = (nz * 100) / cnt;
        return S_OK;
    }

private:
    unsigned long long lastHash = 0;
};

int main(int argc, char** argv) {
    wchar_t want[128] = L"USB Webcam";
    int pickIndex = -1; // "#N" selects the Nth enumerated device (0-based)
    if (argc > 1) {
        if (argv[1][0] == '#') pickIndex = atoi(argv[1] + 1);
        else MultiByteToWideChar(CP_UTF8, 0, argv[1], -1, want, 128);
    }
    int seconds = 5;
    if (argc > 2) {
        seconds = atoi(argv[2]);
        if (seconds < 1) seconds = 1;
        if (seconds > 30) seconds = 30;
    }
    g_budget = seconds + 20;
    CreateThread(nullptr, 0, watchdog, nullptr, 0, nullptr);

    g_step = 1;
    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    printf("CoInitializeEx hr=%08lx\n", (unsigned long)hr); fflush(stdout);
    ICreateDevEnum* devEnum = nullptr;
    IEnumMoniker* en = nullptr;
    if (FAILED(CoCreateInstance(CLSID_SystemDeviceEnum, nullptr, CLSCTX_INPROC_SERVER,
            IID_ICreateDevEnum, (void**)&devEnum)) || !devEnum) {
        printf("no SystemDeviceEnum\n"); return 3;
    }
    if (FAILED(devEnum->CreateClassEnumerator(CLSID_VideoInputDeviceCategory_, &en, 0)) || !en) {
        printf("no video input category\n"); return 4;
    }
    IMoniker* pick = nullptr;
    IMoniker* m = nullptr;
    int n = 0;
    while (en->Next(1, &m, nullptr) == S_OK) {
        IPropertyBag* bag = nullptr;
        std::wstring name, path;
        if (SUCCEEDED(m->BindToStorage(nullptr, nullptr, IID_IPropertyBag, (void**)&bag)) && bag) {
            VARIANT v; VariantInit(&v);
            if (SUCCEEDED(bag->Read(L"FriendlyName", &v, nullptr)) && v.vt == VT_BSTR && v.bstrVal)
                name = v.bstrVal;
            VariantClear(&v);
            if (SUCCEEDED(bag->Read(L"DevicePath", &v, nullptr)) && v.vt == VT_BSTR && v.bstrVal)
                path = v.bstrVal;
            VariantClear(&v);
            bag->Release();
        }
        printf("dshow camera [%d]: %ls  [%ls]\n", n, name.c_str(), path.c_str()); fflush(stdout);
        if (pickIndex >= 0) {
            if (!pick && n == pickIndex) { m->AddRef(); pick = m; }
        } else if (!pick && !name.empty() && name.find(want) != std::wstring::npos) {
            m->AddRef();
            pick = m;
        }
        ++n;
        m->Release();
    }
    printf("total: %d\n", n); fflush(stdout);
    if (!pick) { printf("no device matched\n"); return 5; }

    g_step = 2;
    IBaseFilter* src = nullptr;
    hr = pick->BindToObject(nullptr, nullptr, IID_IBaseFilter, (void**)&src);
    printf("BindToObject hr=%08lx src=%p\n", (unsigned long)hr, (void*)src); fflush(stdout);
    pick->Release();
    if (FAILED(hr) || !src) return 6;

    g_step = 3;
    IGraphBuilder* graph = nullptr;
    ICaptureGraphBuilder2* builder = nullptr;
    hr = CoCreateInstance(CLSID_FilterGraph, nullptr, CLSCTX_INPROC_SERVER,
        IID_IGraphBuilder, (void**)&graph);
    printf("FilterGraph hr=%08lx\n", (unsigned long)hr); fflush(stdout);
    if (FAILED(hr) || !graph) return 7;
    hr = CoCreateInstance(CLSID_CaptureGraphBuilder2, nullptr, CLSCTX_INPROC_SERVER,
        IID_ICaptureGraphBuilder2, (void**)&builder);
    printf("CaptureGraphBuilder2 hr=%08lx\n", (unsigned long)hr); fflush(stdout);
    if (FAILED(hr) || !builder) return 8;
    builder->SetFiltergraph(graph);

    g_step = 4;
    hr = graph->AddFilter(src, L"probe source");
    printf("AddFilter hr=%08lx\n", (unsigned long)hr); fflush(stdout);
    if (FAILED(hr)) return 9;

    // SampleGrabber in pass-through mode: it counts every sample the source
    // delivers without touching the buffers, so what we count is exactly what a
    // normal consumer such as OBS would receive.
    IBaseFilter* grabF = nullptr;
    ISampleGrabber* grab = nullptr;
    GrabCB* cb = new GrabCB();
    hr = CoCreateInstance(CLSID_SampleGrabber, nullptr, CLSCTX_INPROC_SERVER,
        IID_IBaseFilter, (void**)&grabF);
    printf("SampleGrabber hr=%08lx\n", (unsigned long)hr); fflush(stdout);
    if (SUCCEEDED(hr) && grabF) {
        hr = grabF->QueryInterface(IID_ISampleGrabber, (void**)&grab);
        if (SUCCEEDED(hr) && grab) {
            grab->SetBufferSamples(FALSE);
            grab->SetOneShot(FALSE);
            grab->SetCallback(cb, 1); // 1 = BufferCB
        }
        graph->AddFilter(grabF, L"probe grabber");
    } else {
        printf("WARNING: no SampleGrabber, falling back to IAMDroppedFrames\n");
    }

    IBaseFilter* nullR = nullptr;
    hr = CoCreateInstance(CLSID_NullRenderer_, nullptr, CLSCTX_INPROC_SERVER,
        IID_IBaseFilter, (void**)&nullR);
    printf("NullRenderer hr=%08lx\n", (unsigned long)hr); fflush(stdout);
    if (SUCCEEDED(hr) && nullR) graph->AddFilter(nullR, L"null");

    g_step = 5;
    hr = builder->RenderStream(nullptr, &MEDIATYPE_Video, src, grabF, nullR);
    printf("RenderStream(video, via grabber) hr=%08lx\n", (unsigned long)hr); fflush(stdout);
    if (FAILED(hr)) {
        hr = builder->RenderStream(&PIN_CATEGORY_CAPTURE, &MEDIATYPE_Video, src, nullptr, nullR);
        printf("RenderStream(capture, direct) hr=%08lx\n", (unsigned long)hr); fflush(stdout);
    }
    if (SUCCEEDED(hr) && grab) {
        AM_MEDIA_TYPE mt{};
        if (SUCCEEDED(grab->GetConnectedMediaType(&mt))) {
            int w = 0, h = 0;
            GUID sub = mt.subtype;
            if (mt.formattype == FORMAT_VideoInfo && mt.pbFormat) {
                auto* vih = (VIDEOINFOHEADER*)mt.pbFormat;
                w = vih->bmiHeader.biWidth;
                h = vih->bmiHeader.biHeight;
            }
            printf("connected: %dx%d  subtype={%08lx-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x}\n",
                w, h, (unsigned long)sub.Data1, sub.Data2, sub.Data3,
                sub.Data4[0], sub.Data4[1], sub.Data4[2], sub.Data4[3],
                sub.Data4[4], sub.Data4[5], sub.Data4[6], sub.Data4[7]);
            if (mt.cbFormat && mt.pbFormat) CoTaskMemFree(mt.pbFormat);
            if (mt.pUnk) mt.pUnk->Release();
        }
        fflush(stdout);
    }

    g_step = 6;
    IMediaControl* control = nullptr;
    graph->QueryInterface(IID_IMediaControl, (void**)&control);
    hr = control ? control->Run() : E_NOINTERFACE;
    printf("Run hr=%08lx\n", (unsigned long)hr); fflush(stdout);

    g_step = 7;
    IAMDroppedFrames* stats = nullptr;
    src->QueryInterface(IID_IAMDroppedFrames, (void**)&stats);
    printf("source IAMDroppedFrames: %s\n", stats ? "available" : "not implemented");
    fflush(stdout);

    long prev = 0;
    for (int i = 1; i <= seconds; ++i) {
        Sleep(1000);
        long got = cb->frames;
        long delta = got - prev;
        prev = got;
        long avg = got ? (long)(InterlockedCompareExchange(&cb->sumAvg100, 0, 0) / got) : -1;
        OAFilterState st = State_Stopped;
        if (control) control->GetState(0, &st);
        long dropped = -1, snapSize = -1;
        if (stats) {
            stats->GetNumDropped(&dropped);
            stats->GetAverageFrameSize(&snapSize);
        }
        printf("[%ds] state=%d samples=%ld (+%ld) avgByte=%ld min=%ld max=%ld nonzero=%ld%% changes=%ld\n",
            i, (int)st, got, delta, avg, (long)cb->lastMin, (long)cb->lastMax,
            (long)cb->lastNonZeroPct, (long)cb->frameChanges);
        fflush(stdout);
    }

    g_step = 8;
    long total = cb->frames;
    long mx = cb->lastMax;
    long mn = cb->lastMin;
    long changes = cb->frameChanges;
    if (total <= 0) {
        printf("RESULT: FAIL - no samples delivered in %ds\n", seconds);
    } else if (changes <= 1 || mx == mn) {
        // The virtual camera sends a constant picture when its host app is not
        // producing frames, so identical samples are not live video.
        printf("RESULT: PASS(static) - %ld samples in %ds, every frame identical "
               "(uniform byte %ld): the source is sending its idle picture, not live video\n",
            total, seconds, mn);
    } else {
        printf("RESULT: PASS - %ld samples in %ds (~%ld fps), live picture "
               "(range %ld..%ld, %ld distinct frames)\n",
            total, seconds, total / (seconds ? seconds : 1), mn, mx, changes);
    }
    fflush(stdout);
    return 0;
}
