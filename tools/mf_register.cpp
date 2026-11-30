// Ensures (or removes) the "Zanphar Broadcaster Camera" MediaFoundation
// virtual camera: regsvr32 the MF source DLL, then Start()/Remove() the
// System-lifetime virtual camera. Usage: mf_register.exe [--remove]
// Exit 0 = camera present and started (or removed); 2 = failure.
#define UNICODE
#define _UNICODE
#include <windows.h>
#include <mfapi.h>
#include <shellapi.h>
#include <cstdio>
#include <string>

typedef HRESULT (STDAPICALLTYPE *POp)();
typedef HRESULT (STDAPICALLTYPE *PReg)();
// True when the Frame Server-visible HKLM COM entry for our activator exists.
static bool hklmPresent(const wchar_t* dllPath) {
    (void)dllPath;
    HKEY h = nullptr;
    LONG r = RegOpenKeyEx(HKEY_LOCAL_MACHINE,
        L"Software\\Classes\\CLSID\\{B84D2F1A-3E5C-4A7B-9D2E-6F8A0B4C7D21}\\InprocServer32",
        0, KEY_READ, &h);
    if (r == ERROR_SUCCESS) RegCloseKey(h);
    return r == ERROR_SUCCESS;
}

int main(int argc, char** argv) {
    bool remove = false, elevate = false;
    for (int i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "--remove")) remove = true;
        if (!strcmp(argv[i], "--elevate")) elevate = true;
    }
    // The working sample initializes COM (STA) + MediaFoundation before
    // MFCreateVirtualCamera; without this the call cannot reach Frame Server.
    HRESULT hrInit = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    HRESULT hrMF = MFStartup(MF_VERSION);
    HMODULE dll = LoadLibraryW(L"ZanpharVcamMF.dll");
    if (!dll) {
        wchar_t dir[MAX_PATH]{};
        GetModuleFileName(nullptr, dir, MAX_PATH);
        wchar_t* bs = wcsrchr(dir, L'\\');
        std::wstring p = bs ? std::wstring(dir, bs + 1) + L"ZanpharVcamMF.dll"
                            : L"ZanpharVcamMF.dll";
        dll = LoadLibraryW(p.c_str());
    }
    if (!dll) { printf("cannot load ZanpharVcamMF.dll (%lu)\n", GetLastError()); return 2; }
    // Self-register first: writes HKCU always, HKLM when elevated. Without
    // the HKLM entry Frame Server returns Start 80070003 (PATH_NOT_FOUND).
    if (PReg reg = (PReg)GetProcAddress(dll, "DllRegisterServer")) reg();
    // One-time admin step is opt-in (--elevate) so plain runs never block on
    // a UAC prompt (CI, app startup checks). Without HKLM, Ensure below
    // reports 80070003 with an actionable message instead of hanging.
    if (!remove && !hklmPresent(nullptr) && elevate) {
        wchar_t mod[MAX_PATH]{};
        GetModuleFileName((HMODULE)dll, mod, MAX_PATH);
        SHELLEXECUTEINFOW sei{};
        sei.cbSize = sizeof sei;
        sei.lpVerb = L"runas"; // one-time UAC: HKLM COM entry for Frame Server
        sei.lpFile = L"regsvr32";
        wchar_t args[MAX_PATH + 64]{};
        _snwprintf(args, MAX_PATH + 63, L"/s \"%ls\"", mod);
        sei.lpParameters = args;
        sei.nShow = SW_HIDE;
        if (ShellExecuteExW(&sei)) {
            if (!hklmPresent(nullptr))
                printf("note: HKLM registration still missing; approve the UAC prompt, then re-run.\n");
            else printf("elevated HKLM registration done.\n");
        } else if (GetLastError() == ERROR_CANCELLED) {
            printf("UAC declined: HKLM COM entry missing, Frame Server Start will stay 80070003.\n");
        }
    } else if (!remove && !hklmPresent(nullptr)) {
        printf("note: HKLM COM entry missing (admin needed once). Re-run as admin:\n");
        printf("  mf_register.exe --elevate   (or reinstall with Setup, which is admin-privileged)\n");
    }
    POp op = (POp)GetProcAddress(dll, remove ? "RemoveZanpharMFCamera" : "EnsureZanpharMFCamera");
    if (!op) { printf("export missing\n"); FreeLibrary(dll); return 2; }
    HRESULT hr = op();
    printf("%s hr=%08lx\n", remove ? "removed" : "ensured", hr);
    FreeLibrary(dll);
    if (hrMF == S_OK) MFShutdown();
    if (SUCCEEDED(hrInit)) CoUninitialize();
    if (hr == E_NOTIMPL) { printf("(pre-Win11 OS: no virtual-camera API)\n"); return 2; }
    return SUCCEEDED(hr) ? 0 : 2;
}
