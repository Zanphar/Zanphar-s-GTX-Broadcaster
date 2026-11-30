// ZanpharSetup: standalone installer for Zanphar's GTX Broadcaster.
//
// Everything it installs is embedded in this executable (resources 301-303),
// so the download is a single file. It must run elevated (see setup.manifest):
// the camera DirectShow filter and the Media Foundation camera source have to
// be registered machine-wide, because Frame Server (Camera, WhatsApp,
// Messenger) is a LocalService that cannot see per-user COM registrations.
//
//   ZanpharSetup.exe                 interactive install
//   ZanpharSetup.exe /S              silent install
//   ZanpharSetup.exe /D=C:\path      install directory override
//   ZanpharSetup.exe /UNINSTALL      remove (also /S for silent)
//   ZanpharSetup.exe /SELFTEST=dir   extract payload only, no registry writes
//
// VB-CABLE is deliberately NOT bundled: VB-Audio's licence does not allow
// redistribution. The optional step opens their download page instead.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shlobj.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <string>
#include <vector>
#include <cwctype>

static const wchar_t* kAppName = L"Zanphar's GTX Broadcaster";
static const wchar_t* kPublisher = L"Zanphar";
static const wchar_t* kVersion = L"1.2.2";
static const wchar_t* kUninstallKey =
    L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\ZanpharGTXBroadcaster";

// required = false: the resource is only in this exe when the vendored runtime
// and models were present at build time (CMakeLists.txt decides). A source
// build without them installs the app alone and ai_vision falls back to its
// procedural mask, so a missing optional resource must not fail the install.
struct PayloadItem { int id; const wchar_t* name; bool required = true; };
static const PayloadItem kPayload[] = {
    { 301, L"GTXBroadcast.exe" },
    { 302, L"ZanpharVcam.dll" },
    { 303, L"ZanpharVcamMF.dll" },
    // Person segmentation + face tracking: when the runtime and its two models
    // are in the tree they ride in the setup exe like the binaries do, so one
    // download still installs everything (13 MB more payload, loaded only when
    // a background effect or Auto Frame runs).
    { 304, L"onnxruntime.dll", false },
    { 305, L"models\\person.onnx", false },
    { 306, L"models\\face.onnx", false },
};

static std::wstring g_dir;      // install directory
static bool g_silent = false;

static std::wstring exeDir() {
    wchar_t p[MAX_PATH]{};
    GetModuleFileNameW(nullptr, p, MAX_PATH);
    std::wstring s(p);
    size_t i = s.find_last_of(L'\\');
    return i == std::wstring::npos ? s : s.substr(0, i + 1);
}

// ---- payload extraction -------------------------------------------------
static bool extractResource(int id, const std::wstring& dst) {
    HMODULE self = GetModuleHandleW(nullptr);
    // RT_RCDATA is a MAKEINTRESOURCE macro that is ANSI here (no UNICODE
    // define in this TU), so cast to the wide resource type FindResourceW wants.
    HRSRC r = FindResourceW(self, MAKEINTRESOURCEW(id), (LPCWSTR)RT_RCDATA);
    if (!r) return false;
    DWORD size = SizeofResource(self, r);
    HGLOBAL h = LoadResource(self, r);
    const void* src = h ? LockResource(h) : nullptr;
    if (!src || !size) return false;
    HANDLE f = CreateFileW(dst.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
        FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD wrote = 0;
    bool ok = WriteFile(f, src, size, &wrote, nullptr) && wrote == size;
    CloseHandle(f);
    return ok;
}

// ---- registration -------------------------------------------------------
static bool callDllExport(const std::wstring& dll, const char* fn) {
    HMODULE m = LoadLibraryW(dll.c_str());
    if (!m) return false;
    typedef HRESULT (STDAPICALLTYPE *PFn)();
    PFn p = (PFn)GetProcAddress(m, fn);
    bool ok = p && SUCCEEDED(p());
    FreeLibrary(m);
    return ok;
}

static void makeShortcut(const std::wstring& linkPath, const std::wstring& target,
        const std::wstring& workDir, const std::wstring& desc) {
    IShellLinkW* link = nullptr;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER,
            IID_IShellLinkW, (void**)&link)) || !link) return;
    link->SetPath(target.c_str());
    link->SetWorkingDirectory(workDir.c_str());
    link->SetDescription(desc.c_str());
    IPersistFile* pf = nullptr;
    if (SUCCEEDED(link->QueryInterface(IID_IPersistFile, (void**)&pf)) && pf) {
        pf->Save(linkPath.c_str(), TRUE);
        pf->Release();
    }
    link->Release();
}

static std::wstring knownFolder(REFKNOWNFOLDERID id) {
    PWSTR p = nullptr;
    std::wstring out;
    if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &p)) && p) {
        out = p;
        CoTaskMemFree(p);
    }
    return out;
}

static std::wstring startMenuLink() {
    return knownFolder(FOLDERID_Programs) + L"\\" + kAppName + L".lnk";
}
static std::wstring desktopLink() {
    return knownFolder(FOLDERID_Desktop) + L"\\" + kAppName + L".lnk";
}

// ---- install / uninstall ------------------------------------------------
static void writeUninstallEntry() {
    HKEY k{};
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, kUninstallKey, 0, nullptr, 0,
            KEY_WRITE | KEY_WOW64_64KEY, nullptr, &k, nullptr) != ERROR_SUCCESS)
        return;
    std::wstring exe = g_dir + L"ZanpharSetup.exe";
    std::wstring un = L"\"" + exe + L"\" /UNINSTALL";
    std::wstring icon = g_dir + L"GTXBroadcast.exe";
    RegSetValueExW(k, L"DisplayName", 0, REG_SZ, (const BYTE*)kAppName,
        (DWORD)(wcslen(kAppName) + 1) * 2);
    RegSetValueExW(k, L"Publisher", 0, REG_SZ, (const BYTE*)kPublisher,
        (DWORD)(wcslen(kPublisher) + 1) * 2);
    RegSetValueExW(k, L"DisplayVersion", 0, REG_SZ, (const BYTE*)kVersion,
        (DWORD)(wcslen(kVersion) + 1) * 2);
    RegSetValueExW(k, L"InstallLocation", 0, REG_SZ, (const BYTE*)g_dir.c_str(),
        (DWORD)(g_dir.size() + 1) * 2);
    RegSetValueExW(k, L"DisplayIcon", 0, REG_SZ, (const BYTE*)icon.c_str(),
        (DWORD)(icon.size() + 1) * 2);
    RegSetValueExW(k, L"UninstallString", 0, REG_SZ, (const BYTE*)un.c_str(),
        (DWORD)(un.size() + 1) * 2);
    DWORD one = 1;
    RegSetValueExW(k, L"NoModify", 0, REG_DWORD, (const BYTE*)&one, sizeof one);
    RegSetValueExW(k, L"NoRepair", 0, REG_DWORD, (const BYTE*)&one, sizeof one);
    RegCloseKey(k);
}

static bool installFiles() {
    CreateDirectoryW(g_dir.c_str(), nullptr);
    CreateDirectoryW((g_dir + L"models").c_str(), nullptr);
    bool ok = true;
    for (const auto& it : kPayload) {
        if (extractResource(it.id, g_dir + it.name)) continue;
        // Optional payload this build does not carry is not a failure.
        if (it.required) ok = false;
    }
    // The installer itself must live beside the app so Uninstall works and
    // the uninstall command stays valid.
    std::wstring self = exeDir() + L"ZanpharSetup.exe";
    std::wstring dst = g_dir + L"ZanpharSetup.exe";
    if (GetFileAttributesW(self.c_str()) != INVALID_FILE_ATTRIBUTES)
        CopyFileW(self.c_str(), dst.c_str(), FALSE);
    return ok;
}

static bool registerAll() {
    bool ds = callDllExport(g_dir + L"ZanpharVcam.dll", "DllRegisterServer");
    bool mf = callDllExport(g_dir + L"ZanpharVcamMF.dll", "DllRegisterServer");
    // Publish the machine-wide virtual camera so Frame Server shows it.
    callDllExport(g_dir + L"ZanpharVcamMF.dll", "EnsureZanpharMFCamera");
    return ds || mf;
}

static bool unregisterAll(const std::wstring& dir) {
    callDllExport(dir + L"ZanpharVcamMF.dll", "RemoveZanpharMFCamera");
    callDllExport(dir + L"ZanpharVcamMF.dll", "DllUnregisterServer");
    callDllExport(dir + L"ZanpharVcam.dll", "DllUnregisterServer");
    return true;
}

static void createShortcuts() {
    std::wstring exe = g_dir + L"GTXBroadcast.exe";
    std::wstring sm = startMenuLink(), dt = desktopLink();
    if (!sm.empty()) makeShortcut(sm, exe, g_dir, kAppName);
    if (!dt.empty()) makeShortcut(dt, exe, g_dir, kAppName);
}

static void removeShortcuts() {
    std::wstring sm = startMenuLink(), dt = desktopLink();
    if (!sm.empty()) DeleteFileW(sm.c_str());
    if (!dt.empty()) DeleteFileW(dt.c_str());
}

static int doInstall() {
    if (!installFiles()) {
        MessageBoxW(nullptr, L"Could not write the program files.\n\n"
            L"Close any running instance and try again, or choose another folder.",
            kAppName, MB_ICONERROR | MB_OK);
        return 2;
    }
    if (!registerAll())
        MessageBoxW(nullptr, L"Files installed, but the camera could not be registered.\n"
            L"Run the app's Install/Repair driver option to retry.",
            kAppName, MB_ICONWARNING | MB_OK);
    createShortcuts();
    writeUninstallEntry();
    if (!g_silent) {
        std::wstring msg = std::wstring(L"Installed to:\n  ") + g_dir +
            L"\n\nStart it from the Start Menu or the desktop shortcut.\n\n"
            L"The virtual microphone needs VB-CABLE. Install it now from VB-Audio?\n"
            L"(free donationware, not bundled here - their licence forbids it)";
        if (MessageBoxW(nullptr, msg.c_str(), kAppName,
                MB_YESNO | MB_ICONINFORMATION) == IDYES)
            ShellExecuteW(nullptr, L"open", L"https://vb-audio.com/Cable/",
                nullptr, nullptr, SW_SHOWNORMAL);
    }
    return 0;
}

static int doUninstall() {
    // Stop the app first: it holds the camera DLLs.
    std::wstring exe = g_dir + L"GTXBroadcast.exe";
    std::wstring kill = L"GTXBroadcast.exe";
    HANDLE h = CreateFileW((g_dir + L"ZanpharVcamMF.dll").c_str(), GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
        OPEN_EXISTING, 0, nullptr);
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    (void)kill;
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    std::wstring cmd = L"taskkill /IM GTXBroadcast.exe /F";
    std::vector<wchar_t> buf(cmd.begin(), cmd.end());
    buf.push_back(0);
    if (CreateProcessW(nullptr, buf.data(), nullptr, nullptr, FALSE,
            CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        WaitForSingleObject(pi.hProcess, 5000);
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
    }
    unregisterAll(g_dir);
    removeShortcuts();
    RegDeleteTreeW(HKEY_LOCAL_MACHINE, kUninstallKey);
    for (const auto& it : kPayload) DeleteFileW((g_dir + it.name).c_str());
    DeleteFileW((g_dir + L"ZanpharSetup.exe").c_str());
    RemoveDirectoryW((g_dir + L"models").c_str());
    RemoveDirectoryW(g_dir.c_str());
    if (!g_silent)
        MessageBoxW(nullptr, L"Removed. Your settings and the VB-CABLE driver "
            L"were left in place.", kAppName, MB_OK | MB_ICONINFORMATION);
    return 0;
}

static int selfTest(std::wstring dir) {
    // The caller passes a bare directory; every payload path is dir + name,
    // so the separator has to be there or files land as sibling names
    // ("ztestGTXBroadcast.exe" beside the folder instead of inside it).
    if (!dir.empty() && dir.back() != L'\\') dir += L'\\';
    CreateDirectoryW(dir.c_str(), nullptr);
    CreateDirectoryW((dir + L"models").c_str(), nullptr);
    int n = 0;
    for (const auto& it : kPayload) {
        std::wstring dst = dir + it.name;
        if (!extractResource(it.id, dst)) {
            if (!it.required) continue; // not in this build
            MessageBoxW(nullptr, L"selftest: extraction failed", kAppName, MB_ICONERROR);
            return 3;
        }
        HANDLE f = CreateFileW(dst.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
            OPEN_EXISTING, 0, nullptr);
        LARGE_INTEGER sz{};
        GetFileSizeEx(f, &sz);
        CloseHandle(f);
        wchar_t line[512]{};
        swprintf(line, 512, L"selftest: %ls = %lld bytes\n", it.name,
            (long long)sz.QuadPart);
        OutputDebugStringW(line);
        ++n;
    }
    std::wstring msg = L"selftest OK: " + std::to_wstring(n) + L" payload files in\n" + dir;
    if (!g_silent)
        MessageBoxW(nullptr, msg.c_str(), kAppName, MB_OK | MB_ICONINFORMATION);
    return 0;
}

// Elevation: this installer writes to Program Files and registers COM
// machine-wide, so it must be elevated. It asks for it itself rather than
// embedding requireAdministrator - MinGW already links a default manifest and
// a second RT_MANIFEST resource makes the link fail.
static bool isElevated() {
    HANDLE tok = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok)) return false;
    TOKEN_ELEVATION e{};
    DWORD sz = sizeof e;
    bool on = GetTokenInformation(tok, TokenElevation, &e, sz, &sz) && e.TokenIsElevated;
    CloseHandle(tok);
    return on;
}

static bool relaunchElevated() {
    wchar_t self[MAX_PATH]{};
    if (!GetModuleFileNameW(nullptr, self, MAX_PATH)) return false;
    // Re-pass our own arguments, skipping the program path (quoted or not).
    const wchar_t* cl = GetCommandLineW();
    const wchar_t* args = cl;
    if (*args == L'"') {
        ++args;
        while (*args && *args != L'"') ++args;
        if (*args == L'"') ++args;
    } else {
        while (*args && *args != L' ' && *args != L'\t') ++args;
    }
    while (*args == L' ' || *args == L'\t') ++args;
    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof sei;
    sei.fMask = SEE_MASK_NOCLOSEPROCESS;
    sei.lpVerb = L"runas";
    sei.lpFile = self;
    sei.lpParameters = args;
    sei.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&sei)) return false;
    if (sei.hProcess) CloseHandle(sei.hProcess);
    return true;
}

int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);

    bool uninstall = false;
    std::wstring overrideDir, selftestDir;
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    for (int i = 1; i < argc; ++i) {
        std::wstring a = argv[i];
        wchar_t up[16]{};
        for (size_t k = 0; k < a.size() && k < 15; ++k) up[k] = towupper(a[k]);
        if (!wcscmp(up, L"/S") || !wcscmp(up, L"/SILENT")) g_silent = true;
        else if (!wcsncmp(up, L"/UNINSTALL", 10)) uninstall = true;
        else if (!wcsncmp(up, L"/D=", 3)) overrideDir = a.substr(3);
        else if (!wcsncmp(up, L"/SELFTEST=", 10)) selftestDir = a.substr(10);
    }
    if (argv) LocalFree(argv);

    // Selftest needs no privileges: it only extracts the payload to a folder.
    if (!selftestDir.empty()) return selfTest(selftestDir);

    if (!isElevated()) {
        if (relaunchElevated()) return 0; // elevated copy takes over
        MessageBoxW(nullptr, L"Administrator rights are required to install "
            L"the camera drivers and register them for all users.",
            kAppName, MB_ICONERROR | MB_OK);
        return 3;
    }

    if (overrideDir.empty()) {
        std::wstring pf = knownFolder(FOLDERID_ProgramFiles);
        if (pf.empty()) pf = L"C:\\Program Files";
        g_dir = pf + L"\\Zanphar\\GTX Broadcaster\\";
    } else {
        g_dir = overrideDir;
        if (!g_dir.empty() && g_dir.back() != L'\\') g_dir += L'\\';
    }

    int rc = uninstall ? doUninstall() : doInstall();
    CoUninitialize();
    return rc;
}
