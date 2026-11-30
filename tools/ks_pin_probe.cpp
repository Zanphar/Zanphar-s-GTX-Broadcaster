// ks_pin_probe: open the camera's KS filter and drive its PIN FACTORY
// directly, so a hang can be attributed to the device/driver instead of to a
// client stack (DirectShow, ksproxy, VfW).
//
// Why this exists: ds_capture_probe and vfw_capture_probe both block, but both
// sit on top of ksproxy/vfwwdm32 - so neither can say whether the driver is
// wedged or whether the client stops answering. This probe answers that:
//
//   stage A (RAW): SetupAPI device interface + CreateFile + IOCTL_KS_PROPERTY
//     with KSP_PIN requests. No COM, no DirectShow, no VfW, no Frame Server.
//     KSPROPERTY_PIN_CINSTANCES/DATAFLOW/COMMUNICATION/CATEGORY/DATARANGES are
//     fielded by the driver's own pin factory, so if these hang the device is
//     the problem; if they all return, the driver is alive and the hang lives
//     above it.
//
//   stage B (PROXY): ksproxy's filter object bound by property bag - no
//     moniker, no filter graph, no graph builder. Enumerating a pin's media
//     types makes ksproxy open (create) that pin instance, which is the call
//     DirectShow blocks in. Reported separately, never mixed into the verdict.
//
// Stage A's DATARANGES byte count is a raw-path detail: a driver may answer it
// with 0 bytes and still advertise formats (UVC drivers field the format list
// for the proxy instead). Stage B's types= count is the one to trust.
//
// Every potentially blocking call runs on its own thread with a hard watchdog:
// on timeout the probe calls CancelSynchronousIo on that thread, then reports
// "blocked" (cancelled) or "STILL blocked" (wedged below the ioctl) and keeps
// going. Nothing here can hang the probe itself.
//
// Usage: ks_pin_probe.exe   (probes every present capture interface)
// Exit: 0 all raw pin queries returned, 2 something blocked, 3 no filter opened

#define WIN32_LEAN_AND_MEAN
#define WINVER 0x0A00
#define _WIN32_WINNT 0x0A00
#define UNICODE
#define _UNICODE
#include <windows.h>
#include <winioctl.h>   // CTL_CODE / FILE_DEVICE_KS, needed by IOCTL_KS_PROPERTY
#include <ks.h>
#include <ksmedia.h>
#include <dshow.h>
#include <ocidl.h>
#include <setupapi.h>
#include <devguid.h>
#include <cstdio>
#include <cwchar>
#include <cstring>
#include <cwchar>
#include <string>
#include <vector>
#include <functional>

// ksproxy's filter class. mingw's ksuuids.h has no CLSID_Proxy, and DS's
// moniker is the only thing that normally instantiates it.
static const CLSID CLSID_KsProxy =
    {0x17cca71b, 0xecd7, 0x11d0, {0xb9, 0x08, 0x00, 0xa0, 0xc9, 0x22, 0x31, 0x96}};

// ---------------------------------------------------------------- watchdog
// One heap record per call: the worker reads it, and when a call is wedged we
// deliberately leak it rather than free memory a stuck thread still touches.
struct WatchCall {
    std::function<void()> fn;
    HANDLE done = nullptr;
    HANDLE thread = nullptr;
};

static DWORD WINAPI watchThunk(LPVOID pv) {
    WatchCall* c = (WatchCall*)pv;
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    c->fn();
    CoUninitialize();
    if (c->done) SetEvent(c->done);
    return 0;
}

// true = the call returned (whatever it returned); false = it blocked.
static bool runWithWatchdog(const wchar_t* label, DWORD timeoutMs,
                            std::function<void()> fn) {
    WatchCall* c = new WatchCall;
    c->fn = std::move(fn);
    c->done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!c->done) { delete c; return false; }
    c->thread = CreateThread(nullptr, 0, watchThunk, c, 0, nullptr);
    if (!c->thread) {
        std::wprintf(L"  !! %ls: CreateThread failed\n", label);
        CloseHandle(c->done);
        delete c;
        return false;
    }
    if (WaitForSingleObject(c->done, timeoutMs) == WAIT_OBJECT_0) {
        WaitForSingleObject(c->thread, 5000);
        CloseHandle(c->thread);
        CloseHandle(c->done);
        delete c;
        return true;
    }
    // Hard watchdog. CancelSynchronousIo breaks a blocked synchronous ioctl
    // in that thread; if it stays stuck it is wedged below the IOCTL layer.
    CancelSynchronousIo(c->thread);
    if (WaitForSingleObject(c->done, 3000) == WAIT_OBJECT_0) {
        std::wprintf(L"  !! %ls: blocked, cancelled after %lums\n", label, timeoutMs);
        WaitForSingleObject(c->thread, 5000);
        CloseHandle(c->thread);
        CloseHandle(c->done);
        delete c;
        return false;
    }
    std::wprintf(L"  !! %ls: STILL blocked %lums after CancelSynchronousIo"
                L" - wedged below the ioctl\n", label, timeoutMs);
    CloseHandle(c->thread);   // the thread keeps running; leak it with its record
    return false;
}

// ------------------------------------------------------------ device paths
static int g_skippedNonVideo = 0;

static std::vector<std::wstring> captureInterfacePaths() {
    std::vector<std::wstring> out;
    const GUID* cats[2] = {&KSCATEGORY_VIDEO_CAMERA, &KSCATEGORY_CAPTURE};
    for (int ci = 0; ci < 2; ++ci) {
        const bool videoCat = (ci == 0);
        HDEVINFO devs = SetupDiGetClassDevsW(cats[ci], nullptr, nullptr,
                                             DIGCF_DEVICEINTERFACE | DIGCF_PRESENT);
        if (devs == INVALID_HANDLE_VALUE) continue;
        SP_DEVICE_INTERFACE_DATA did;
        ZeroMemory(&did, sizeof(did));
        did.cbSize = sizeof(did);
        for (DWORD i = 0; SetupDiEnumDeviceInterfaces(devs, nullptr, cats[ci], i, &did); ++i) {
            DWORD need = 0;
            SetupDiGetDeviceInterfaceDetailW(devs, &did, nullptr, 0, &need, nullptr);
            if (!need) continue;
            std::vector<BYTE> buf(need);
            PSP_DEVICE_INTERFACE_DETAIL_DATA_W det =
                (PSP_DEVICE_INTERFACE_DETAIL_DATA_W)buf.data();
            det->cbSize = sizeof(*det);
            if (!SetupDiGetDeviceInterfaceDetailW(devs, &did, det, need, &need, nullptr))
                continue;
            std::wstring p = det->DevicePath ? det->DevicePath : L"";
            if (p.empty()) continue;
            // KSCATEGORY_CAPTURE covers audio filters too (wave/rt* reference
            // strings). Video capture filters register the "\\global"
            // reference, so keep those and skip the rest - probing microphones
            // here would bury the camera result.
            if (!videoCat) {
                const size_t kGlobalLen = 7;
                if (p.size() < kGlobalLen ||
                        _wcsicmp(p.c_str() + p.size() - kGlobalLen, L"\\global") != 0) {
                    ++g_skippedNonVideo;
                    continue;
                }
            }
            bool dup = false;
            for (auto& e : out) if (_wcsicmp(e.c_str(), p.c_str()) == 0) { dup = true; break; }
            if (!dup) out.push_back(p);
        }
        SetupDiDestroyDeviceInfoList(devs);
    }
    return out;
}

// Print the real category GUID: calling anything "other" from a comparison
// that may not have matched what the driver actually returns is how a
// diagnostic starts lying.
static std::wstring guidStr(const GUID& g) {
    wchar_t b[64];
    std::swprintf(b, 64, L"{%08lx-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x}",
                  (unsigned long)g.Data1, (unsigned)g.Data2, (unsigned)g.Data3,
                  g.Data4[0], g.Data4[1], g.Data4[2], g.Data4[3],
                  g.Data4[4], g.Data4[5], g.Data4[6], g.Data4[7]);
    return b;
}

static const wchar_t* dataflowName(ULONG v) {
    switch (v) {
    case 1: return L"IN";   // KSPIN_DATAFLOW_IN
    case 2: return L"OUT";  // KSPIN_DATAFLOW_OUT
    default: return L"?";
    }
}
static const wchar_t* commName(ULONG v) {
    switch (v) {
    case 0: return L"NONE";
    case 1: return L"BRIDGE";
    case 2: return L"SRC";
    case 3: return L"SINK";
    default: return L"?";
    }
}

// ------------------------------------------------------------ stage A (raw)
struct QueryOut {
    BOOL ok = FALSE;
    DWORD got = 0;
    LONG err = 0;
    DWORD ms = 0;
    BYTE buf[4096];
    QueryOut() { ZeroMemory(buf, sizeof(buf)); }
};

// One IOCTL_KS_PROPERTY(KSP_PIN) request with its own hard watchdog.
static QueryOut ksPinQuery(HANDLE h, ULONG pinId, ULONG propId, DWORD cb, DWORD timeoutMs) {
    QueryOut r;
    KSP_PIN p;
    ZeroMemory(&p, sizeof(p));
    p.Property.Set = KSPROPSETID_Pin;
    p.Property.Id = propId;
    p.Property.Flags = KSPROPERTY_TYPE_GET;
    p.PinId = pinId;

    DWORD t0 = GetTickCount();
    bool returned = runWithWatchdog(L"IOCTL_KS_PROPERTY", timeoutMs, [&] {
        DWORD got = 0;
        BOOL ok = DeviceIoControl(h, IOCTL_KS_PROPERTY, &p, sizeof(p),
                                  r.buf, cb, &got, nullptr);
        r.ok = ok;
        r.got = got;
        r.err = ok ? 0 : (LONG)GetLastError();
    });
    r.ms = GetTickCount() - t0;
    if (!returned) r.err = -1;   // blocked: distinguishable from a device error
    return r;
}

// --------------------------------------------------------- stage B (proxy)
class DevPathBag : public IPropertyBag {
    LONG refs = 1;
    std::wstring path;
public:
    explicit DevPathBag(std::wstring p) : path(std::move(p)) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IPropertyBag) {
            *ppv = (IPropertyBag*)this;
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override {
        return (ULONG)InterlockedIncrement(&refs);
    }
    ULONG STDMETHODCALLTYPE Release() override {
        LONG r = InterlockedDecrement(&refs);
        if (!r) delete this;
        return (ULONG)r;
    }
    HRESULT STDMETHODCALLTYPE Read(LPCOLESTR name, VARIANT* vt, IErrorLog*) override {
        if (!vt || !name) return E_POINTER;
        if (wcscmp(name, L"DevicePath") != 0) return E_INVALIDARG;
        VariantInit(vt);
        vt->vt = VT_BSTR;
        vt->bstrVal = SysAllocString(path.c_str());
        return vt->bstrVal ? S_OK : E_OUTOFMEMORY;
    }
    HRESULT STDMETHODCALLTYPE Write(LPCOLESTR, VARIANT*) override {
        return E_NOTIMPL;
    }
};

static int g_stageBPins = 0;      // pins ksproxy opened (created) successfully
static int g_stageBBlocked = 0;   // stage-B calls a watchdog had to cancel

// Ask ksproxy to open this pin instance. Enumerating media types is what makes
// ksproxy CreateFile the pin and issue KSPROPERTY_PIN_DATARANGES - i.e. the
// pin gets created here, exactly where DirectShow blocks.
static void probePinViaKsProxy(const std::wstring& path, int pinId) {
    IPersistPropertyBag* ppb = nullptr;
    HRESULT hr = E_FAIL;
    runWithWatchdog(L"CoCreateInstance(ksproxy)", 8000, [&] {
        hr = CoCreateInstance(CLSID_KsProxy, nullptr, CLSCTX_INPROC_SERVER,
                              IID_IPersistPropertyBag, (void**)&ppb);
    });
    if (hr != S_OK || !ppb) {
        std::wprintf(L"  stage B: ksproxy does not expose IPersistPropertyBag"
                    L" (hr=0x%08lx) - pin creation here needs DirectShow\n", (unsigned long)hr);
        return;
    }
    DevPathBag* bag = new DevPathBag(path);
    HRESULT hrLoad = E_FAIL;
    bool returned = runWithWatchdog(L"ksproxy Load(DevicePath)", 10000, [&] {
        hrLoad = ppb->Load(bag, nullptr);
    });
    bag->Release();
    if (!returned) { std::wprintf(L"  stage B: Load(DevicePath) blocked\n"); return; }
    if (hrLoad != S_OK) {
        std::wprintf(L"  stage B: Load(DevicePath) hr=0x%08lx (bind unavailable)\n",
                    (unsigned long)hrLoad);
        ppb->Release();
        return;
    }
    IBaseFilter* bf = nullptr;
    if (FAILED(ppb->QueryInterface(IID_IBaseFilter, (void**)&bf)) || !bf) {
        std::wprintf(L"  stage B: filter bound but is not an IBaseFilter\n");
        ppb->Release();
        return;
    }
    IEnumPins* eps = nullptr;
    HRESULT hrEnum = E_FAIL;
    returned = runWithWatchdog(L"IBaseFilter::EnumPins", 10000, [&] {
        hrEnum = bf->EnumPins(&eps);
    });
    if (!returned) { bf->Release(); ppb->Release(); return; }
    std::wprintf(L"  stage B: EnumPins hr=0x%08lx\n", (unsigned long)hrEnum);
    if (SUCCEEDED(hrEnum) && eps) {
        IPin* pin = nullptr;
        int seen = 0;
        while (eps->Next(1, &pin, nullptr) == S_OK) {
            PIN_DIRECTION dir = PINDIR_OUTPUT;
            pin->QueryDirection(&dir);
            // Creating the pin: media-type enumeration forces ksproxy to open
            // the pin instance. Watchdogged because that is the blocking step.
            IEnumMediaTypes* emt = nullptr;
            HRESULT hrMt = E_FAIL;
            bool ok = runWithWatchdog(L"IPin::EnumMediaTypes (pin open)", 15000, [&] {
                hrMt = pin->EnumMediaTypes(&emt);
            });
            if (!ok) ++g_stageBBlocked;
            else if (hrMt >= 0) ++g_stageBPins;
            int types = 0;
            if (ok && SUCCEEDED(hrMt) && emt) {
                AM_MEDIA_TYPE* mt = nullptr;
                while (types < 64 && emt->Next(1, &mt, nullptr) == S_OK) {
                    ++types;
                    CoTaskMemFree(mt->pbFormat);
                    CoTaskMemFree(mt);
                }
                emt->Release();
            }
            std::wprintf(L"  stage B: pin %d dir=%ls created=%ls hr=0x%08lx types=%d\n",
                        seen, dir == PINDIR_OUTPUT ? L"OUT" : L"IN",
                        !ok ? L"BLOCKED" : (hrMt >= 0 ? L"yes" : L"no"),
                        (unsigned long)hrMt, types);
            if (emt) emt = nullptr;
            pin->Release();
            pin = nullptr;
            ++seen;
            if (seen > pinId && pinId >= 0) break;
        }
        eps->Release();
    }
    bf->Release();
    ppb->Release();
}

// -------------------------------------------------------------------- main
int main() {
    std::wstring want;
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);

    std::vector<std::wstring> paths = captureInterfacePaths();
    if (want.size()) {
        std::vector<std::wstring> keep;
        for (auto& p : paths) if (wcsstr(p.c_str(), want.c_str())) keep.push_back(p);
        paths.swap(keep);
    }
    std::wprintf(L"ks_pin_probe: %zu video capture interface(s), %d non-video"
                 L" KSCATEGORY_CAPTURE filter(s) skipped\n",
                 paths.size(), g_skippedNonVideo);
    if (paths.empty()) {
        std::wprintf(L"no filter interface matched - nothing to probe\n");
        CoUninitialize();
        return 3;
    }

    int blocked = 0;
    for (auto& path : paths) {
        std::wprintf(L"\n=== %ls\n", path.c_str());

        HANDLE h = INVALID_HANDLE_VALUE;
        DWORD openErr = 0;
        bool opened = runWithWatchdog(L"CreateFile(filter)", 8000, [&] {
            h = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE,
                            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                            OPEN_EXISTING, 0, nullptr);
            if (h == INVALID_HANDLE_VALUE) openErr = GetLastError();
        });
        if (!opened) { ++blocked; std::wprintf(L"  filter open BLOCKED\n"); continue; }
        if (h == INVALID_HANDLE_VALUE) {
            std::wprintf(L"  filter open failed: err=%lu\n", (unsigned long)openErr);
            continue;
        }
        std::wprintf(L"  filter open OK\n");

        // ---- stage A: the pin factory, straight from the driver.
        int pins = 0, answered = 0, setNotFound = 0;
        for (ULONG id = 0; id < 16; ++id) {
            QueryOut c = ksPinQuery(h, id, KSPROPERTY_PIN_CINSTANCES,
                                    sizeof(KSPIN_CINSTANCES), 8000);
            if (c.err == -1) { ++blocked; std::wprintf(L"  pin %lu CINSTANCES BLOCKED\n", id); break; }
            if (!c.ok) {
                if (c.err == 1170 /* ERROR_SET_NOT_FOUND */) {
                    if (setNotFound++ == 0)
                        std::wprintf(L"  pin %lu CINSTANCES err=1170 (no KSPROPSETID_Pin"
                                    L" on this interface)\n", id);
                    continue;
                }
                std::wprintf(L"  pin %lu CINSTANCES err=%ld (%lums)\n", id, c.err,
                            (unsigned long)c.ms);
                continue;
            }
            ++answered;
            KSPIN_CINSTANCES inst;
            ZeroMemory(&inst, sizeof(inst));
            if (c.got >= sizeof(inst)) CopyMemory(&inst, c.buf, sizeof(inst));

            QueryOut df = ksPinQuery(h, id, KSPROPERTY_PIN_DATAFLOW, sizeof(ULONG), 8000);
            QueryOut cm = ksPinQuery(h, id, KSPROPERTY_PIN_COMMUNICATION, sizeof(ULONG), 8000);
            QueryOut cg = ksPinQuery(h, id, KSPROPERTY_PIN_CATEGORY, sizeof(GUID), 8000);
            QueryOut dr = ksPinQuery(h, id, KSPROPERTY_PIN_DATARANGES, sizeof(dr.buf), 8000);
            if (df.err == -1 || cm.err == -1 || cg.err == -1 || dr.err == -1) {
                ++blocked;
                std::wprintf(L"  pin %lu sub-query BLOCKED (dataflow=%ld comm=%ld"
                            L" cat=%ld ranges=%ld)\n", id, df.err, cm.err, cg.err, dr.err);
                break;
            }
            ULONG flow = df.ok ? *(ULONG*)df.buf : 0;
            ULONG comm = cm.ok ? *(ULONG*)cm.buf : 0;
            GUID cat;
            ZeroMemory(&cat, sizeof(cat));
            if (cg.ok && cg.got >= sizeof(GUID)) CopyMemory(&cat, cg.buf, sizeof(GUID));
            // A pin category is a STREAM category (e.g. KSCATEGORY_VIDEO), not
            // the filter's registration category (KSCATEGORY_CAPTURE /
            // KSCATEGORY_VIDEO_CAMERA), and ksmedia/ksguid disagree with the
            // headers about some of the values. Print the raw GUID rather than
            // guess a name: a wrong name is worse than no name.
            std::wstring catText = cg.ok ? guidStr(cat) : L"err";
            std::wprintf(L"  pin %lu: instances=%lu/%lu flow=%ls comm=%ls cat=%ls"
                        L" ranges=%luB %lums\n",
                        id, (unsigned long)inst.CurrentCount,
                        (unsigned long)inst.PossibleCount,
                        dataflowName(flow), commName(comm), catText.c_str(),
                        (unsigned long)dr.got, (unsigned long)(c.ms + df.ms + cm.ms + cg.ms + dr.ms));
            ++pins;
        }
        std::wprintf(L"  stage A: %d pin(s) answered, %d refused the set\n", pins, setNotFound);

        // ---- stage B: same filter through ksproxy, no DirectShow.
        probePinViaKsProxy(path, 8);

        CloseHandle(h);
    }

    std::wprintf(L"\nVERDICT\n");
        if (blocked || g_stageBBlocked) {
        std::wprintf(L"  BLOCKED: a pin-factory query or pin open was cancelled by the\n"
                     L"  watchdog with NO DirectShow and NO VfW in the path\n"
                     L"  (%d raw block(s), %d stage-B block(s)) - the device/driver\n"
                     L"  is what hangs.\n", blocked, g_stageBBlocked);
    } else {
        std::wprintf(L"  ANSWERED: every pin-factory query returned and ksproxy opened\n"
                     L"  %d pin(s) with no DirectShow in the path. Pin creation is not\n"
                     L"  what hangs here - whatever blocks, blocks later (connection,\n"
                     L"  state change or streaming), or in vfwwdm32 specifically.\n",
                     g_stageBPins);
    }
    CoUninitialize();
    return blocked ? 2 : 0;
}
