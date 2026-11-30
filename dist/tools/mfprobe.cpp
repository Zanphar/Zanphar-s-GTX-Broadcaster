// Finds which system DLL exports MFCreateSensorProfileCollection /
// MFCreateSensorProfile. Usage: mfprobe.exe
#define UNICODE
#define _UNICODE
#include <windows.h>
#include <cstdio>

static const wchar_t* kDlls[] = {
    L"mf.dll", L"mfplat.dll", L"mfcore.dll", L"mfsrcsnk.dll",
    L"mfsensorgroup.dll", L"evr.dll", L"mfreadwrite.dll",
    L"mfmp4srcsnk.dll", L"FrameServer.dll", L"FrameServerClient.dll",
};
static const char* kApis[] = {
    "MFCreateSensorProfileCollection",
    "MFCreateSensorProfile",
};

int main() {
    for (auto dll : kDlls) {
        HMODULE m = LoadLibraryW(dll);
        if (!m) { printf("%ls: load failed (%lu)\n", dll, GetLastError()); continue; }
        bool any = false;
        for (auto api : kApis) {
            FARPROC p = GetProcAddress(m, api);
            printf("%ls!%s = %p\n", dll, api, p);
            if (p) any = true;
        }
        if (!any) FreeLibrary(m);
    }
    printf("DONE\n");
    return 0;
}
