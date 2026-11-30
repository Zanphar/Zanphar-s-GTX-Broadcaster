// Dumps EVERY attribute on each enumerated MF video-capture activator
// (index, GUID, type, value preview) so engine-required keys can be
// identified from working cameras and mirrored onto ours.
// Usage: mf_dump.exe
#define UNICODE
#define _UNICODE
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <cstdio>

static void printVal(IMFActivate* d, const GUID& k, MF_ATTRIBUTE_TYPE t) {
    switch (t) {
    case MF_ATTRIBUTE_UINT32: {
        UINT32 v = 0;
        if (SUCCEEDED(d->GetUINT32(k, &v))) printf("      UINT32=%u (0x%x)\n", v, v);
        break;
    }
    case MF_ATTRIBUTE_UINT64: {
        UINT64 v = 0;
        if (SUCCEEDED(d->GetUINT64(k, &v))) printf("      UINT64=%llu (0x%llx)\n", v, v);
        break;
    }
    case MF_ATTRIBUTE_DOUBLE: {
        double v = 0;
        if (SUCCEEDED(d->GetDouble(k, &v))) printf("      DOUBLE=%f\n", v);
        break;
    }
    case MF_ATTRIBUTE_GUID: {
        GUID v{};
        wchar_t* s = nullptr;
        if (SUCCEEDED(d->GetGUID(k, &v)) && SUCCEEDED(StringFromIID(v, &s))) {
            printf("      GUID=%ls\n", s);
            CoTaskMemFree(s);
        }
        break;
    }
    case MF_ATTRIBUTE_STRING: {
        wchar_t* v = nullptr;
        UINT32 l = 0;
        if (SUCCEEDED(d->GetAllocatedString(k, &v, &l)) && v) {
            printf("      STRING=[%ls]\n", v);
            CoTaskMemFree(v);
        }
        break;
    }
    case MF_ATTRIBUTE_BLOB: {
        UINT32 n = 0;
        if (SUCCEEDED(d->GetBlobSize(k, &n))) printf("      BLOB size=%u\n", n);
        break;
    }
    case MF_ATTRIBUTE_IUNKNOWN: {
        printf("      IUNKNOWN\n");
        break;
    }
    default: printf("      type=%d\n", (int)t); break;
    }
}

int main() {
    HRESULT hr = MFStartup(MF_VERSION);
    if (FAILED(hr)) { printf("MFStartup failed hr=%08lx\n", hr); return 2; }
    IMFAttributes* cfg = nullptr;
    IMFActivate** devs = nullptr;
    UINT32 n = 0;
    hr = MFCreateAttributes(&cfg, 1);
    if (SUCCEEDED(hr)) hr = cfg->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE,
        MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
    if (SUCCEEDED(hr)) hr = MFEnumDeviceSources(cfg, &devs, &n);
    if (FAILED(hr)) { printf("enum failed hr=%08lx\n", hr); return 1; }
    printf("devices: %u\n", n);
    for (UINT32 i = 0; i < n; ++i) {
        wchar_t* name = nullptr;
        UINT32 len = 0;
        if (SUCCEEDED(devs[i]->GetAllocatedString(
                MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME, &name, &len)) && name) {
            printf("== [%u] %ls ==\n", i, name);
            CoTaskMemFree(name);
        } else printf("== [%u] (unnamed) ==\n", i);
        UINT32 c = 0;
        if (SUCCEEDED(devs[i]->GetCount(&c))) {
            for (UINT32 j = 0; j < c; ++j) {
                GUID k{};
                PROPVARIANT v;
                PropVariantInit(&v);
                wchar_t* ks = nullptr;
                MF_ATTRIBUTE_TYPE t = (MF_ATTRIBUTE_TYPE)0;
                if (SUCCEEDED(devs[i]->GetItemByIndex(j, &k, &v)) &&
                    SUCCEEDED(StringFromIID(k, &ks))) {
                    devs[i]->GetItemType(k, &t);
                    printf("    [%u] %ls\n", j, ks);
                    CoTaskMemFree(ks);
                    printVal(devs[i], k, t);
                }
                PropVariantClear(&v);
            }
        }
        devs[i]->Release();
    }
    CoTaskMemFree(devs);
    if (cfg) cfg->Release();
    MFShutdown();
    return 0;
}
