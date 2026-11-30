// Isolates IMFSample time/duration slot behavior: set known values,
// read them back. If set-succeeds-but-read-reports-unset, the MinGW
// vtable order does not match mfplat reality.
// Usage: stest.exe
#define UNICODE
#define _UNICODE
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <cstdio>

int main() {
    CoInitialize(nullptr);
    MFStartup(MF_VERSION);
    IMFSample* s = nullptr;
    HRESULT hr = MFCreateSample(&s);
    printf("create hr=%08lx s=%p\n", hr, s); fflush(stdout);
    if (SUCCEEDED(hr) && s) {
        hr = s->SetSampleTime(12345);
        printf("SetSampleTime hr=%08lx\n", hr); fflush(stdout);
        LONGLONG tt = -1;
        hr = s->GetSampleTime(&tt);
        printf("GetSampleTime hr=%08lx tt=%lld (expect 12345)\n", hr, tt); fflush(stdout);
        hr = s->SetSampleDuration(777);
        printf("SetSampleDuration hr=%08lx\n", hr); fflush(stdout);
        LONGLONG du = -1;
        hr = s->GetSampleDuration(&du);
        printf("GetSampleDuration hr=%08lx du=%lld (expect 777)\n", hr, du); fflush(stdout);
        s->Release();
    }
    MFShutdown();
    CoUninitialize();
    printf("DONE\n");
    return 0;
}
