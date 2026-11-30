// ds_enum_fast: can the camera list be built WITHOUT devenum's blocking call?
//
// Measured problem: with the webcam streaming, ICreateDevEnum's
// CreateClassEnumerator on CLSID_VideoInputDeviceCategory does not return for
// seconds (the app's 2500 ms deadline fires on every rescan, so the dropdown
// keeps an old list and a replugged camera can never appear).
//
// This probe times both routes side by side:
//   * devenum  - the current path (monikers, watchdogged so it cannot hang us)
//   * PnP      - CM_Get_Device_Interface_ListW over the KS video-camera device
//                interface class {E5323777-F976-4F5B-9B55-B94699C46E44}, which
//                is pure PnP registry data and never activates the driver
//
// It also checks the thing the app depends on: the DirectShow device path
// devenum hands out ("@device:pnp:\\?\usb#...#{65E8773D-...}\global") must be
// reconstructible from the interface path alone, and MkParseDisplayName must
// accept the reconstruction. With --load it additionally builds the ksproxy
// filter from each path (only meaningful while the camera is NOT streaming).
//
// Usage: ds_enum_fast.exe [--load]
// Exit: 0 = routes agree, 1 = they disagree, 2 = a route blocked

#define WIN32_LEAN_AND_MEAN
#define WINVER 0x0A00
#define _WIN32_WINNT 0x0A00
#define UNICODE
#define _UNICODE
#include <windows.h>
#include <dshow.h>
#include <ocidl.h>
#include <cfgmgr32.h>
#include <initguid.h>
#include <devpkey.h>
#include <cstdio>
#include <cwchar>
#include <string>
#include <vector>
#include <atomic>
#include <memory>
#include <thread>

// KSCATEGORY_VIDEO_CAMERA: the device interface class devenum itself walks.
static const GUID GUID_KsVideoCamera =
    {0xe5323777, 0xf976, 0x4f5b, {0x9b, 0x55, 0xb9, 0x46, 0x99, 0xc4, 0x6e, 0x44}};
static const CLSID CLSID_KsProxy =
    {0x17cca71b, 0xecd7, 0x11d0, {0xb9, 0x08, 0x00, 0xa0, 0xc9, 0x22, 0x31, 0x96}};
static const CLSID CLSID_VideoInputCategory =
    {0x860bb310, 0x5d01, 0x11d0, {0xbd, 0x3b, 0x00, 0xa0, 0xc9, 0x11, 0xce, 0x86}};

// Property bag for ksproxy's IPersistPropertyBag::Load (same trick the app
// uses to skip the moniker).
class PathBag : public IPropertyBag {
    LONG refs = 1;
    std::wstring path;
public:
    explicit PathBag(std::wstring p) : path(std::move(p)) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IPropertyBag) {
            *ppv = (IPropertyBag*)this; AddRef(); return S_OK;
        }
        *ppv = nullptr; return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return (ULONG)InterlockedIncrement(&refs); }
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
    HRESULT STDMETHODCALLTYPE Write(LPCOLESTR, VARIANT*) override { return E_NOTIMPL; }
};

static const DEVPROPKEY kPkeyFriendly =
    { { 0xa45c254e, 0xdf1c, 0x4efd, { 0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0 } }, 14 };

static std::wstring friendlyForInstance(const std::wstring& inst) {
    DEVINST dev = 0;
    if (inst.empty() ||
            CM_Locate_DevNodeW(&dev, (DEVINSTID_W)inst.c_str(), CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS)
        return L"";
    DEVPROPTYPE type = 0; wchar_t buf[512] = {}; ULONG size = sizeof(buf);
    if (CM_Get_DevNode_PropertyW(dev, &kPkeyFriendly, &type, (PBYTE)buf, &size, 0) == CR_SUCCESS &&
            type == DEVPROP_TYPE_STRING)
        return buf;
    return L"";
}

// "\\?\usb#vid_...#{e5323777-...}" -> "usb\vid_...\6&..."
static std::wstring instanceFromInterface(const std::wstring& p) {
    std::wstring id = p;
    if (id.rfind(L"\\\\?\\", 0) == 0) id.erase(0, 4);
    size_t cls = id.find(L"#{");      // drop the interface class GUID + instance
    if (cls != std::wstring::npos) id.erase(cls);
    for (auto& c : id) if (c == L'#') c = L'\\';
    return id;
}

// The DirectShow moniker display name for a KS camera interface path.
static std::wstring dsPathFromInterface(const std::wstring& iface) {
    std::wstring p = iface;
    size_t cls = p.rfind(L"#{");
    if (cls != std::wstring::npos) p.erase(cls);
    return L"@device:pnp:" + p + L"#{65e8773d-8f56-11d0-a3b9-00a0c9223196}\\global";
}

struct Dev { std::wstring name, path; };
// devenum reports these paths lower-cased, PnP upper-cased; device paths are
// case-insensitive, so compare that way rather than calling a match a mismatch.
static bool ciEq(const std::wstring& a, const std::wstring& b) {
    return a.size() == b.size() && !_wcsicmp(a.c_str(), b.c_str());
}

static std::atomic<long> g_step(0);

// devenum route, on its own thread so a block is measured instead of hanging.
static bool enumDevenum(std::vector<Dev>& out, DWORD& ms) {
    struct Buf { std::vector<Dev> v; DWORD ms = 0; HRESULT hr = E_FAIL; };
    auto buf = std::make_shared<Buf>();
    auto done = std::make_shared<std::atomic<bool>>(false);
    std::thread th([buf, done] {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        DWORD t = GetTickCount();
        ICreateDevEnum* de = nullptr;
        IEnumMoniker* en = nullptr;
        HRESULT hr = CoCreateInstance(CLSID_SystemDeviceEnum, nullptr, CLSCTX_INPROC_SERVER,
            IID_ICreateDevEnum, (void**)&de);
        if (SUCCEEDED(hr) && de) {
            hr = de->CreateClassEnumerator(CLSID_VideoInputCategory, &en, 0);
            if (SUCCEEDED(hr) && en) {
                IMoniker* m = nullptr;
                while (en->Next(1, &m, nullptr) == S_OK) {
                    std::wstring dn;
                    LPOLESTR d = nullptr;
                    if (SUCCEEDED(m->GetDisplayName(nullptr, nullptr, &d)) && d) {
                        dn = d; CoTaskMemFree(d);
                    }
                    std::wstring inst = dn;
                    if (inst.rfind(L"@device:pnp:", 0) == 0) inst.erase(0, 12);
                    if (inst.rfind(L"\\\\?\\", 0) == 0) inst.erase(0, 4);
                    size_t hash = inst.find(L"#{");
                    if (hash != std::wstring::npos) inst.erase(hash);
                    for (auto& c : inst) if (c == L'#') c = L'\\';
                    std::wstring nm = friendlyForInstance(inst);
                    if (!nm.empty() || !dn.empty()) buf->v.push_back({nm.empty() ? inst : nm, dn});
                    m->Release(); m = nullptr;
                }
                en->Release();
            }
            de->Release();
        }
        buf->hr = hr;
        buf->ms = GetTickCount() - t;
        CoUninitialize();
        *done = true;
    });
    DWORD start = GetTickCount();
    while (!*done && GetTickCount() - start < 8000) Sleep(10);
    if (!*done) {
        std::wprintf(L"devenum      : BLOCKED (still running after %lums)\n", GetTickCount() - start);
        th.detach();
        return false;
    }
    th.join();
    out = std::move(buf->v);
    ms = buf->ms;
    return true;
}

static std::vector<Dev> enumPnp(DWORD& ms) {
    std::vector<Dev> out;
    DWORD t = GetTickCount();
    ULONG len = 0;
    CONFIGRET cr = CM_Get_Device_Interface_List_SizeW(&len, (LPGUID)&GUID_KsVideoCamera,
        nullptr, CM_GET_DEVICE_INTERFACE_LIST_PRESENT);
    if (cr != CR_SUCCESS || len == 0) { ms = GetTickCount() - t; return out; }
    std::vector<wchar_t> buf(len + 2);
    cr = CM_Get_Device_Interface_ListW((LPGUID)&GUID_KsVideoCamera, nullptr, buf.data(),
        (ULONG)buf.size(), CM_GET_DEVICE_INTERFACE_LIST_PRESENT);
    ms = GetTickCount() - t;
    if (cr != CR_SUCCESS) return out;
    for (const wchar_t* p = buf.data(); *p; p += wcslen(p) + 1) {
        std::wstring iface = p;
        out.push_back({friendlyForInstance(instanceFromInterface(iface)),
                       dsPathFromInterface(iface)});
    }
    return out;
}

static int loadPins(const std::wstring& path) {
    std::wstring p = path;
    if (p.rfind(L"@device:pnp:", 0) == 0) p.erase(0, 12);
    IPersistPropertyBag* ppb = nullptr;
    if (FAILED(CoCreateInstance(CLSID_KsProxy, nullptr, CLSCTX_INPROC_SERVER,
            IID_IPersistPropertyBag, (void**)&ppb)) || !ppb)
        return -1;
    PathBag* bag = new PathBag(p);
    HRESULT hr = ppb->Load(bag, nullptr);
    bag->Release();
    IEnumPins* pins = nullptr;
    int n = -1;
    if (SUCCEEDED(hr)) {
        IBaseFilter* f = nullptr;
        if (SUCCEEDED(ppb->QueryInterface(IID_IBaseFilter, (void**)&f)) && f) {
            if (SUCCEEDED(f->EnumPins(&pins)) && pins) {
                IPin* pin = nullptr; n = 0;
                while (pins->Next(1, &pin, nullptr) == S_OK) { ++n; pin->Release(); }
                pins->Release();
            }
            f->Release();
        }
    } else {
        std::wprintf(L"             ksproxy Load hr=%08lx\n", (unsigned long)hr);
    }
    ppb->Release();
    return n;
}

int wmain(int argc, wchar_t** argv) {
    bool doLoad = false;
    for (int i = 1; i < argc; ++i) if (!wcscmp(argv[i], L"--load")) doLoad = true;
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);

    DWORD dsMs = 0, pnpMs = 0;
    std::vector<Dev> ds, pnp;
    bool dsOk = enumDevenum(ds, dsMs);
    if (dsOk) std::wprintf(L"devenum      : %zu device(s) in %lums\n", ds.size(), dsMs);
    pnp = enumPnp(pnpMs);
    std::wprintf(L"pnp iface    : %zu device(s) in %lums\n", pnp.size(), pnpMs);

    for (auto& d : ds) std::wprintf(L"  ds  : %ls\n         %ls\n", d.name.c_str(), d.path.c_str());
    for (auto& d : pnp) std::wprintf(L"  pnp : %ls\n         %ls\n", d.name.c_str(), d.path.c_str());

    // Reconstruction check: every present PnP device's synthetic path must be
    // one devenum also produced (same bytes), and must parse as a moniker.
    int mismatches = 0, parsed = 0;
    for (auto& p : pnp) {
        bool found = false;
        for (auto& d : ds) if (ciEq(d.path, p.path)) { found = true; break; }
        IBindCtx* ctx = nullptr; IMoniker* mon = nullptr; ULONG eaten = 0;
        bool okParse = false;
        if (SUCCEEDED(CreateBindCtx(0, &ctx)) && ctx) {
            okParse = SUCCEEDED(MkParseDisplayName(ctx, p.path.c_str(), &eaten, &mon));
            if (mon) mon->Release();
            ctx->Release();
        }
        std::wprintf(L"  check: %ls -> devenum match=%ls MkParseDisplayName=%ls\n",
            p.path.c_str(), found ? L"yes" : L"NO", okParse ? L"ok" : L"FAILED");
        if (okParse) ++parsed;
        if (!found || !okParse) ++mismatches;
    }
    if (doLoad) {
        for (auto& p : pnp) {
            std::wprintf(L"  load: %ls -> pins=%d\n", p.path.c_str(), loadPins(p.path));
            std::wstring iface = p.path;
            // also try the raw KS interface path (what a PnP-only list would use)
            std::wstring raw = p.path.rfind(L"@device:pnp:", 0) == 0 ? p.path.substr(12) : p.path;
            size_t g = raw.rfind(L"#{");
            if (g != std::wstring::npos) {
                raw.erase(g);
                raw += L"#{e5323777-f976-4f5b-9b55-b94699c46e44}";
                std::wprintf(L"  load(raw iface): %ls -> pins=%d\n", raw.c_str(), loadPins(raw));
            }
        }
    }

    CoUninitialize();
    if (!dsOk) return 2;
    if (mismatches) return 1;
    std::wprintf(L"OK: pnp list matches devenum and every path parses (%d)\n", parsed);
    return 0;
}
