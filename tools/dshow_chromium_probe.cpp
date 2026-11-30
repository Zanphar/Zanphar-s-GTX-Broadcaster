// dshow_chromium_probe: walks the exact DirectShow sequence Chromium's
// VideoCaptureDeviceWin uses, printing the HRESULT of every step, so the step
// that makes a browser give up can be named instead of guessed.
//
//   1 moniker bind (device enumeration)
//   2 filter graph + capture graph builder
//   3 AddFilter(capture source)
//   4 FindInterface(PIN_CATEGORY_CAPTURE, IID_IAMStreamConfig)  <- capture pin
//   5 GetNumberOfCapabilities / GetStreamCaps                   <- format list
//   6 SetFormat(chosen type)
//   7 RenderStream(capture, source, sink)                       <- graph build
//   8 GetConnectedMediaType                                     <- type check
//   9 Run + first sample
//
// Usage: dshow_chromium_probe.exe [width height]
#include <windows.h>
#include <dshow.h>
#include <qedit.h>
#include <cstdio>
#include <cstdlib>

static const GUID CLSID_NullRenderer = { 0xc1f400a4, 0x3f08, 0x11d3,
    { 0x9f, 0x0b, 0x00, 0x60, 0x08, 0x03, 0x9e, 0x37 } };

// MinGW's dshow.h does not pull in strmbase's mtype.h helpers.
static void freeMediaType(AM_MEDIA_TYPE* mt) {
    if (!mt) return;
    if (mt->cbFormat && mt->pbFormat) CoTaskMemFree(mt->pbFormat);
    if (mt->pUnk) mt->pUnk->Release();
    CoTaskMemFree(mt);
}
static void freeFormatBlock(AM_MEDIA_TYPE& mt) {
    if (mt.cbFormat && mt.pbFormat) CoTaskMemFree(mt.pbFormat);
    if (mt.pUnk) mt.pUnk->Release();
    mt.cbFormat = 0; mt.pbFormat = nullptr; mt.pUnk = nullptr;
}

static HRESULT step(const char* what, HRESULT hr) {
    printf("%-58s hr=%08lx %s\n", what, (unsigned long)hr, SUCCEEDED(hr) ? "OK" : "FAIL");
    fflush(stdout);
    return hr;
}

static const char* subName(const GUID& g) {
    if (g == MEDIASUBTYPE_YUY2) return "YUY2";
    if (g == MEDIASUBTYPE_RGB24) return "RGB24";
    if (g == MEDIASUBTYPE_RGB32) return "RGB32";
    if (g == MEDIASUBTYPE_NV12) return "NV12";
    if (g == MEDIASUBTYPE_MJPG) return "MJPG";
    return "other";
}

static void printType(const AM_MEDIA_TYPE* mt) {
    if (!mt || !mt->pbFormat) { printf("   (no format block)\n"); return; }
    if (mt->formattype != FORMAT_VideoInfo) {
        printf("   format block type %08lx (not VideoInfo)\n", (unsigned long)mt->formattype.Data1);
        return;
    }
    const auto* vih = (const VIDEOINFOHEADER*)mt->pbFormat;
    double fps = vih->AvgTimePerFrame ? 1e7 / (double)vih->AvgTimePerFrame : 0;
    long stride = ((vih->bmiHeader.biWidth * vih->bmiHeader.biBitCount + 31) / 32) * 4;
    printf("   %ldx%ld %s bitcount=%d sizeImage=%ld stride=%ld fps=%.2f comp=%08lx\n",
        (long)vih->bmiHeader.biWidth, (long)vih->bmiHeader.biHeight,
        subName(mt->subtype), (int)vih->bmiHeader.biBitCount,
        (long)vih->bmiHeader.biSizeImage, stride, fps,
        (unsigned long)vih->bmiHeader.biCompression);
}

int main(int argc, char** argv) {
    const int wantW = argc > 2 ? atoi(argv[1]) : 0;
    const int wantH = argc > 2 ? atoi(argv[2]) : 0;
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    printf("requested: %s\n", wantW ? "explicit size" : "(default: pick the first cap)");
    if (wantW) printf("  %dx%d\n", wantW, wantH);

    // 1. moniker bind, the way Chromium enumerates devices.
    ICreateDevEnum* devEnum = nullptr;
    IEnumMoniker* monikers = nullptr;
    IBaseFilter* src = nullptr;
    HRESULT hr = step("1 CoCreate CLSID_SystemDeviceEnum",
        CoCreateInstance(CLSID_SystemDeviceEnum, nullptr, CLSCTX_INPROC_SERVER,
            IID_ICreateDevEnum, (void**)&devEnum));
    if (SUCCEEDED(hr))
        hr = step("1 CreateClassEnumerator(VideoInputDeviceCategory)",
            devEnum->CreateClassEnumerator(CLSID_VideoInputDeviceCategory, &monikers, 0));
    if (SUCCEEDED(hr) && monikers) {
        IMoniker* m = nullptr;
        while (monikers->Next(1, &m, nullptr) == S_OK) {
            IPropertyBag* bag = nullptr;
            VARIANT v;
            VariantInit(&v);
            wchar_t name[256] = L"";
            if (SUCCEEDED(m->BindToStorage(nullptr, nullptr, IID_IPropertyBag, (void**)&bag)) && bag) {
                if (SUCCEEDED(bag->Read(L"FriendlyName", &v, nullptr)) && v.vt == VT_BSTR)
                    wcsncpy(name, v.bstrVal, 255);
                VariantClear(&v);
                bag->Release();
            }
            printf("   device: %ls\n", name);
            bool ours = wcsstr(name, L"Zanphar Broadcaster Camera") && !wcsstr(name, L"Windows Virtual");
            if (ours && !src) {
                hr = step("1 BindToObject(moniker -> IBaseFilter)",
                    m->BindToObject(nullptr, nullptr, IID_IBaseFilter, (void**)&src));
            }
            m->Release();
        }
        monikers->Release();
    }
    if (!src) { printf("no DirectShow Zanphar device found\n"); return 2; }

    // 2. graph + builder
    IGraphBuilder* graph = nullptr;
    ICaptureGraphBuilder2* builder = nullptr;
    step("2 CoCreate CLSID_FilterGraph",
        CoCreateInstance(CLSID_FilterGraph, nullptr, CLSCTX_INPROC_SERVER,
            IID_IGraphBuilder, (void**)&graph));
    step("2 CoCreate CLSID_CaptureGraphBuilder2",
        CoCreateInstance(CLSID_CaptureGraphBuilder2, nullptr, CLSCTX_INPROC_SERVER,
            IID_ICaptureGraphBuilder2, (void**)&builder));
    if (!graph || !builder) return 2;
    step("2 SetFiltergraph", builder->SetFiltergraph(graph));

    // 3. add the source
    step("3 AddFilter(capture source)", graph->AddFilter(src, L"Capture"));

    // 4. capture pin lookup: Chromium asks the builder for IAMStreamConfig
    IAMStreamConfig* cfg = nullptr;
    hr = step("4 FindInterface(PIN_CATEGORY_CAPTURE, IAMStreamConfig)",
        builder->FindInterface(&PIN_CATEGORY_CAPTURE, &MEDIATYPE_Video, src,
            IID_IAMStreamConfig, (void**)&cfg));
    if (!cfg) {
        // Same lookup Chromium falls back to: find the capture pin, then ask it.
        IEnumPins* pins = nullptr;
        if (SUCCEEDED(src->EnumPins(&pins)) && pins) {
            IPin* p = nullptr;
            while (pins->Next(1, &p, nullptr) == S_OK) {
                PIN_INFO pi{};
                p->QueryPinInfo(&pi);
                if (pi.pFilter) pi.pFilter->Release();
                printf("   pin %ls dir=%d\n", pi.achName, (int)pi.dir);
                if (!cfg && pi.dir == PINDIR_OUTPUT)
                    p->QueryInterface(IID_IAMStreamConfig, (void**)&cfg);
                p->Release();
            }
            pins->Release();
        }
        step("4 fallback: pin QueryInterface(IAMStreamConfig)", cfg ? S_OK : E_NOINTERFACE);
    }

    // 5. format list
    int nCaps = 0, capSize = 0;
    AM_MEDIA_TYPE* chosen = nullptr;
    int chosenIdx = -1;
    if (cfg) {
        step("5 GetNumberOfCapabilities", cfg->GetNumberOfCapabilities(&nCaps, &capSize));
        printf("   caps=%d structSize=%d\n", nCaps, capSize);
        for (int i = 0; i < nCaps; ++i) {
            AM_MEDIA_TYPE* mt = nullptr;
            BYTE* scc = (BYTE*)CoTaskMemAlloc(capSize);
            HRESULT h = cfg->GetStreamCaps(i, &mt, scc);
            printf("   cap[%d] hr=%08lx\n", i, (unsigned long)h);
            if (SUCCEEDED(h) && mt) {
                printType(mt);
                bool match = wantW ? (mt->pbFormat &&
                    ((VIDEOINFOHEADER*)mt->pbFormat)->bmiHeader.biWidth == wantW &&
                    ((VIDEOINFOHEADER*)mt->pbFormat)->bmiHeader.biHeight == wantH) : (i == 0);
                if (match && !chosen) { chosen = mt; chosenIdx = i; } else freeMediaType(mt);
            }
            CoTaskMemFree(scc);
        }
    }

    // 6. SetFormat on the chosen type
    if (chosen) {
        printf("   chosen cap[%d]:\n", chosenIdx);
        printType(chosen);
        step("6 SetFormat(chosen)", cfg->SetFormat(chosen));
    } else {
        printf("   no suitable cap to SetFormat\n");
    }

    // 6b. Variants a browser actually asks for. Chromium builds its own type
    // from the caps and, for RGB, flips biHeight negative (top-down DIB); it
    // also re-times AvgTimePerFrame to the requested frame rate.
    if (cfg) {
        struct Variant { const char* name; int w, h, bpp, heightSign; DWORD fcc; long dur; };
        const Variant vs[] = {
            { "RGB24 bottom-up (as advertised)", 1280, 720, 24, +1, 0, 333333 },
            { "RGB24 top-down (Chromium style)", 1280, 720, 24, -1, 0, 333333 },
            { "RGB24 60fps re-timed", 1280, 720, 24, +1, 0, 166666 },
            { "RGB24 15fps re-timed", 1280, 720, 24, +1, 0, 666666 },
            { "RGB24 1280x960 (odd size)", 1280, 960, 24, +1, 0, 333333 },
        };
        for (const auto& v : vs) {
            AM_MEDIA_TYPE mt{};
            mt.majortype = MEDIATYPE_Video;
            mt.subtype = MEDIASUBTYPE_RGB24;
            mt.formattype = FORMAT_VideoInfo;
            mt.cbFormat = sizeof(VIDEOINFOHEADER);
            auto* vih = (VIDEOINFOHEADER*)CoTaskMemAlloc(sizeof(VIDEOINFOHEADER));
            ZeroMemory(vih, sizeof(VIDEOINFOHEADER));
            vih->AvgTimePerFrame = v.dur;
            vih->bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            vih->bmiHeader.biWidth = v.w;
            vih->bmiHeader.biHeight = v.h * v.heightSign;
            vih->bmiHeader.biPlanes = 1;
            vih->bmiHeader.biBitCount = (WORD)v.bpp;
            vih->bmiHeader.biCompression = v.fcc;
            vih->bmiHeader.biSizeImage = v.w * v.h * v.bpp / 8;
            mt.pbFormat = (BYTE*)vih;
            HRESULT h = cfg->SetFormat(&mt);
            printf("6b SetFormat %-34s hr=%08lx %s\n", v.name, (unsigned long)h,
                SUCCEEDED(h) ? "OK" : "FAIL");
            CoTaskMemFree(vih);
        }
        // Put the chosen type back so the graph build below uses it.
        if (chosen) cfg->SetFormat(chosen);
    }

    // 7. graph build, sink = SampleGrabber (Chromium uses its own sink filter)
    IBaseFilter* grab = nullptr;
    ISampleGrabber* sg = nullptr;
    step("7 CoCreate CLSID_SampleGrabber",
        CoCreateInstance(CLSID_SampleGrabber, nullptr, CLSCTX_INPROC_SERVER,
            IID_IBaseFilter, (void**)&grab));
    if (grab) {
        grab->QueryInterface(IID_ISampleGrabber, (void**)&sg);
        if (sg) {
            sg->SetBufferSamples(TRUE);
            sg->SetOneShot(FALSE);
        }
        step("7 AddFilter(sink)", graph->AddFilter(grab, L"Sink"));
        hr = step("7 RenderStream(capture, source -> sink)",
            builder->RenderStream(&PIN_CATEGORY_CAPTURE, &MEDIATYPE_Video, src, nullptr, grab));
        if (FAILED(hr)) {
            // Second attempt with the media type pinned, which is what most
            // capture apps do when RenderStream cannot choose.
            hr = step("7b RenderStream with explicit type",
                builder->RenderStream(&PIN_CATEGORY_CAPTURE, chosen ? &chosen->subtype : &MEDIATYPE_Video,
                    src, nullptr, grab));
        }

        // 8. connected-type check
        if (sg) {
            AM_MEDIA_TYPE conn{};
            hr = step("8 GetConnectedMediaType", sg->GetConnectedMediaType(&conn));
            if (SUCCEEDED(hr)) {
                printType(&conn);
                if (chosen && conn.pbFormat) {
                    auto* a = (VIDEOINFOHEADER*)chosen->pbFormat;
                    auto* b = (VIDEOINFOHEADER*)conn.pbFormat;
                    printf("   match: %ldx%ld vs %ldx%ld -> %s\n",
                        (long)a->bmiHeader.biWidth, (long)a->bmiHeader.biHeight,
                        (long)b->bmiHeader.biWidth, (long)b->bmiHeader.biHeight,
                        (a->bmiHeader.biWidth == b->bmiHeader.biWidth &&
                         a->bmiHeader.biHeight == b->bmiHeader.biHeight) ? "same" : "DIFFERENT");
                }
                freeFormatBlock(conn);
            }
        }
    }

    // 9. run and wait for the first sample
    IMediaControl* ctl = nullptr;
    if (SUCCEEDED(graph->QueryInterface(IID_IMediaControl, (void**)&ctl)) && ctl) {
        hr = step("9 Run()", ctl->Run());
        OAFilterState st = State_Stopped;
        for (int i = 0; i < 30; ++i) {
            LONG l = 0;
            ctl->GetState(30, &l);
            st = (OAFilterState)l;
            long len = 0, len2 = 0;
            bool got = sg && SUCCEEDED(sg->GetCurrentBuffer(&len, nullptr));
            if (got) {
                sg->GetCurrentBuffer(&len, nullptr);
                sg->GetCurrentBuffer(&len2, nullptr);
                printf("9 first sample after %d ms, buffer=%ld bytes, state=%d\n",
                    i * 100, len, (int)st);
                break;
            }
            if (i == 29) printf("9 NO SAMPLE in 3 s, state=%d\n", (int)st);
            Sleep(100);
        }
        ctl->Stop();
        ctl->Release();
    }
    printf("done\n");
    return 0;
}
