// Lists video-capture devices visible through MediaFoundation
// (MFEnumDeviceSources) — the enumeration path Chromium/Edge use.
// If "Zanphar Broadcaster Camera" is missing here but present in
// DirectShow (vcam_verify), browsers will never list it, and the fix is
// an MF-side registration, not more DirectShow tweaks.
// Usage: mf_enum.exe
#define UNICODE
#define _UNICODE
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <cstdio>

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
    if (SUCCEEDED(hr)) {
        printf("MF video capture devices: %u\n", n);
        for (UINT32 i = 0; i < n; ++i) {
            wchar_t* name = nullptr;
            UINT32 len = 0;
            if (SUCCEEDED(devs[i]->GetAllocatedString(
                    MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME, &name, &len)) && name) {
                printf("mf camera: %ls\n", name);
                CoTaskMemFree(name);
            } else printf("mf camera: (unnamed)\n");
            bool ours = false;
            wchar_t* nm2 = nullptr;
            if (SUCCEEDED(devs[i]->GetAllocatedString(
                    MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME, &nm2, &len)) && nm2) {
                ours = !wcscmp(nm2, L"Zanphar Broadcaster Camera");
                CoTaskMemFree(nm2);
            }
            if (ours) printf("registered-mf: YES\n");
            devs[i]->Release();
        }
        CoTaskMemFree(devs);
        if (n == 0) printf("registered-mf: NO (empty list)\n");
    } else printf("MFEnumDeviceSources failed hr=%08lx\n", hr);
    if (cfg) cfg->Release();
    MFShutdown();
    return 0;
}
