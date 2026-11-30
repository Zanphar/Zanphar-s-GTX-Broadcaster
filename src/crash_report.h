// src/crash_report.h - fatal-fault reporting for code that runs inside OTHER
// processes.
//
// Why this exists: ZanpharVcam.dll and ZanpharVcamMF.dll are in-proc COM
// servers, so Windows loads them into the Windows Camera Frame Server
// (svchost.exe, LocalService, session 0) and into browsers / OBS. A fault
// inside one of them kills that host, and the app's own handler never sees it -
// all the user can report is "the camera crashed Chrome". This installs the
// same treatment inside the host: a minidump plus ONE action.log line naming
// the exception and the faulting module+offset, and - because one folder now
// collects faults from several processes - the host process that produced it.
//
// Constraints inherited from the app's handler: the writer runs on a helper
// thread (MiniDumpWriteDump must not run on the faulting thread, which may hold
// the loader lock) and allocates nothing, because the heap may be the reason we
// are running at all. Header-only and static so each DLL carries its own copy,
// and no new import is introduced: dbghelp and wtsapi32 are loaded on demand.
#ifndef ZANPHAR_CRASH_REPORT_H
#define ZANPHAR_CRASH_REPORT_H

#include <windows.h>
#include <dbghelp.h>
#include <wchar.h>

namespace zcr {

// One crash per process, so static storage is enough and no heap is touched.
struct Fault {
    EXCEPTION_POINTERS* ep;  // null when there is no exception record
    DWORD tid;               // faulting thread (MiniDumpWriteDump needs it)
    const wchar_t* why;      // human reason when ep is null
    DWORD sess;              // WTS session of the host process
    bool dumpOk;
    wchar_t src[40];         // which of our modules reports (ZanpharVcamMF.dll)
    wchar_t proc[64];        // host process that crashed (svchost.exe)
    wchar_t dir[MAX_PATH * 2];
    wchar_t logPath[MAX_PATH * 2];
    wchar_t dumpName[96];
    wchar_t dumpPath[MAX_PATH * 2];
};
static Fault g_fault;
static volatile LONG g_busy = 0;
static wchar_t g_src[40] = {};
static const int kKeepDumps = 5; // same budget the app keeps for crash-*.dmp

static bool serviceProfile(const wchar_t* roaming) {
    return wcsstr(roaming, L"\\ServiceProfiles\\") != nullptr ||
           wcsstr(roaming, L"\\systemprofile\\") != nullptr;
}

// Roaming AppData of the *interactive* user. Inside Frame Server the process
// runs as LocalService, whose own %APPDATA% is a service profile - a dump
// written there would be invisible to the user and split from action.log, so
// map the console session's user to its profile through ProfileList (machine
// wide, readable by any account).
static bool consoleUserRoaming(wchar_t* out, int n) {
    wchar_t user[128] = {};
    HMODULE wts = LoadLibraryW(L"wtsapi32.dll");
    if (wts) {
        typedef DWORD (WINAPI* PFN_SESS)(void);
        typedef BOOL (WINAPI* PFN_QSI)(HANDLE, DWORD, int, wchar_t**, DWORD*);
        typedef BOOL (WINAPI* PFN_FREE)(void*);
        // WTSGetActiveConsoleSessionId lives in kernel32, NOT wtsapi32: asking
        // the wrong module returns null, which used to disable this whole
        // fallback without a trace.
        PFN_SESS gs = (PFN_SESS)GetProcAddress(
            GetModuleHandleW(L"kernel32.dll"), "WTSGetActiveConsoleSessionId");
        PFN_QSI qsi = (PFN_QSI)GetProcAddress(wts, "WTSQuerySessionInformationW");
        PFN_FREE fr = (PFN_FREE)GetProcAddress(wts, "WTSFreeMemory");
        if (gs && qsi && fr) {
            DWORD sid = gs();
            wchar_t* u = nullptr;
            DWORD cb = 0;
            // 5 == WTSUserName, WTS_CURRENT_SERVER_HANDLE == null
            if (sid != 0xFFFFFFFF && qsi(nullptr, sid, 5, &u, &cb) && u) {
                lstrcpynW(user, u, (int)_countof(user));
                fr(u);
            }
        }
        FreeLibrary(wts);
    }
    if (!user[0]) return false;
    HKEY k = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE,
            L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\ProfileList",
            0, KEY_READ | KEY_WOW64_64KEY, &k) != ERROR_SUCCESS)
        return false;
    bool ok = false;
    for (DWORD i = 0; !ok; ++i) {
        wchar_t sub[128] = {};
        DWORD subLen = (DWORD)_countof(sub);
        if (RegEnumKeyExW(k, i, sub, &subLen, nullptr, nullptr, nullptr, nullptr)
                != ERROR_SUCCESS)
            break;
        // The path lives in each per-SID subkey, not in ProfileList itself.
        wchar_t prof[MAX_PATH] = {};
        DWORD sz = (DWORD)sizeof(prof);
        if (RegGetValueW(k, sub, L"ProfileImagePath",
                RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ, nullptr, prof,
                &sz) != ERROR_SUCCESS)
            continue;
        size_t len = wcslen(prof);
        while (len > 3 && prof[len - 1] == L'\\') prof[--len] = 0;
        const wchar_t* leaf = wcsrchr(prof, L'\\');
        if (leaf && _wcsicmp(leaf + 1, user) == 0) {
            lstrcpynW(out, prof, n);
            lstrcatW(out, L"\\AppData\\Roaming");
            ok = true;
        }
    }
    RegCloseKey(k);
    return ok;
}

static bool roamingDir(wchar_t* out, int n) {
    wchar_t v[MAX_PATH] = {};
    DWORD got = GetEnvironmentVariableW(L"APPDATA", v, (DWORD)_countof(v));
    if (got == 0 || got >= (DWORD)_countof(v)) {
        v[0] = 0;
        HKEY k = nullptr;
        if (RegOpenKeyExW(HKEY_CURRENT_USER,
                L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Shell Folders",
                0, KEY_READ, &k) == ERROR_SUCCESS) {
            DWORD sz = (DWORD)sizeof(v);
            DWORD type = 0;
            if (RegQueryValueExW(k, L"AppData", nullptr, &type, (BYTE*)v, &sz)
                    != ERROR_SUCCESS)
                v[0] = 0;
            RegCloseKey(k);
        }
    }
    if (v[0] && !serviceProfile(v)) {
        lstrcpynW(out, v, n);
        return true;
    }
    return consoleUserRoaming(out, n);
}

// Same folder the app and its dumps use: %APPDATA%\GTXBroadcast.
static void dumpDir(wchar_t* dir, int n) {
    wchar_t roam[MAX_PATH] = {};
    if (roamingDir(roam, (int)_countof(roam)) && roam[0]) {
        lstrcpynW(dir, roam, n);
        lstrcatW(dir, L"\\GTXBroadcast");
        return;
    }
    // Last resort, but not a silent one: the line records the path used.
    lstrcpynW(dir, L"C:\\ProgramData\\Zanphar\\GTXBroadcaster", n);
}

// Host exe name without extension, filename-safe: "svchost", "chrome".
static void procTag(wchar_t* out, int n) {
    wchar_t exe[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, exe, (DWORD)_countof(exe));
    const wchar_t* b = wcsrchr(exe, L'\\');
    b = b ? b + 1 : exe;
    int k = 0;
    for (const wchar_t* p = b; *p && k < n - 1; ++p) {
        if (*p == L'.') break; // drop ".exe"
        wchar_t c = *p;
        bool keep = (c >= L'0' && c <= L'9') || (c >= L'A' && c <= L'Z') ||
                    (c >= L'a' && c <= L'z') || c == L'_' || c == L'-';
        out[k++] = keep ? c : L'_';
    }
    out[k] = 0;
    if (!k) lstrcpynW(out, L"proc", n);
}

// Module basename + offset: "ZanpharVcamMF.dll+0x1A2C" places the fault without
// a symbol store.
static void moduleFor(const void* addr, wchar_t* mod, int n, DWORD_PTR* off) {
    mod[0] = 0;
    *off = 0;
    HMODULE hm = nullptr;
    if (addr && GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
            (LPCWSTR)addr, &hm) && hm) {
        wchar_t full[MAX_PATH] = {};
        if (GetModuleFileNameW(hm, full, (DWORD)_countof(full))) {
            const wchar_t* b = wcsrchr(full, L'\\');
            lstrcpynW(mod, b ? b + 1 : full, n);
        }
        *off = (DWORD_PTR)addr - (DWORD_PTR)hm;
    }
}

static const wchar_t* codeName(DWORD code) {
    switch (code) {
    case 0xC0000005: return L"access violation";
    case 0xC000001D: return L"illegal instruction";
    case 0xC0000025: return L"noncontinuable exception";
    case 0xC000008C: return L"array bounds exceeded";
    case 0xC0000094: return L"integer divide by zero";
    case 0xC0000095: return L"integer overflow";
    case 0xC0000096: return L"privileged instruction";
    case 0xC00000FD: return L"stack overflow";
    case 0xC0000374: return L"heap corruption";
    case 0xC0000409: return L"stack buffer overrun / fast fail";
    case 0x80000003: return L"breakpoint";
    case 0xE06D7363: return L"C++ exception (MSVC)";
    case 0x20474343: return L"C++ exception (uncaught throw)";
    default: return nullptr;
    }
}

// Same encoding actLog writes (UTF-8), appended atomically at EOF.
static void appendUtf8(const wchar_t* path, const wchar_t* line) {
    if (!path[0] || !line[0]) return;
    char utf8[2600] = {};
    int n = WideCharToMultiByte(CP_UTF8, 0, line, -1, utf8, (int)sizeof utf8 - 1,
        nullptr, nullptr);
    if (n <= 0) return;
    HANDLE f = CreateFileW(path, FILE_APPEND_DATA,
        FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS,
        FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    DWORD wrote = 0;
    WriteFile(f, utf8, (DWORD)(n - 1), &wrote, nullptr);
    WriteFile(f, "\r\n", 2, &wrote, nullptr);
    CloseHandle(f);
}

// Keep the newest few dumps in the shared folder (the app prunes it too; a
// repeatedly failing host must not fill the disk between app starts).
static int pruneDumps(const wchar_t* dir) {
    if (!dir || !dir[0]) return 0;
    const int kMax = 32;
    struct Ent { wchar_t name[72]; ULARGE_INTEGER wt; };
    Ent ents[kMax];
    int n = 0, removed = 0;
    wchar_t pat[MAX_PATH * 2] = {};
    lstrcpynW(pat, dir, (int)_countof(pat));
    lstrcatW(pat, L"\\crash-*.dmp");
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return 0;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        if (n >= kMax) break;
        lstrcpynW(ents[n].name, fd.cFileName, (int)_countof(ents[n].name));
        ents[n].wt.LowPart = fd.ftLastWriteTime.dwLowDateTime;
        ents[n].wt.HighPart = fd.ftLastWriteTime.dwHighDateTime;
        ++n;
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    if (n <= kKeepDumps) return 0;
    for (int i = 1; i < n; ++i) { // newest first
        Ent k = ents[i];
        int j = i - 1;
        while (j >= 0 && ents[j].wt.QuadPart < k.wt.QuadPart) {
            ents[j + 1] = ents[j];
            --j;
        }
        ents[j + 1] = k;
    }
    for (int i = kKeepDumps; i < n; ++i) {
        wchar_t full[MAX_PATH * 2] = {};
        lstrcpynW(full, dir, (int)_countof(full));
        lstrcatW(full, L"\\");
        lstrcatW(full, ents[i].name);
        if (DeleteFileW(full)) ++removed;
    }
    return removed;
}

// Helper thread: MiniDumpWriteDump must not run on the faulting thread (it can
// deadlock on the loader lock the crash may be holding).
static DWORD WINAPI writer(LPVOID) {
    Fault* p = &g_fault;
    CreateDirectoryW(p->dir, nullptr);
    HANDLE f = CreateFileW(p->dumpPath, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
        FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f != INVALID_HANDLE_VALUE) {
        HMODULE dbg = LoadLibraryW(L"dbghelp.dll");
        typedef BOOL (WINAPI* PFN_MDWD)(HANDLE, DWORD, HANDLE, MINIDUMP_TYPE,
            const MINIDUMP_EXCEPTION_INFORMATION*,
            const MINIDUMP_USER_STREAM_INFORMATION*,
            const MINIDUMP_CALLBACK_INFORMATION*);
        PFN_MDWD fn = dbg ? (PFN_MDWD)GetProcAddress(dbg, "MiniDumpWriteDump")
                          : nullptr;
        if (fn) {
            MINIDUMP_EXCEPTION_INFORMATION mei{};
            mei.ThreadId = p->tid;
            mei.ExceptionPointers = p->ep;
            mei.ClientPointers = FALSE;
            p->dumpOk = fn(GetCurrentProcess(), GetCurrentProcessId(), f,
                MiniDumpNormal, p->ep ? &mei : nullptr, nullptr, nullptr) == TRUE;
        }
        CloseHandle(f);
        if (!p->dumpOk) DeleteFileW(p->dumpPath); // never leave a torn dump
    }
    EXCEPTION_RECORD* er = (p->ep ? p->ep->ExceptionRecord : nullptr);
    wchar_t what[192] = {};
    wchar_t where[96] = {};
    if (er) {
        const wchar_t* nm = codeName(er->ExceptionCode);
        if (er->ExceptionCode == 0xC0000005 && er->NumberParameters >= 2) {
            wsprintfW(what, L"%s (%s 0x%p)", nm ? nm : L"exception",
                er->ExceptionInformation[0] == 1 ? L"write to" :
                er->ExceptionInformation[0] == 8 ? L"execute at" : L"read of",
                (void*)(DWORD_PTR)er->ExceptionInformation[1]);
        } else {
            wsprintfW(what, L"%s", nm ? nm : L"exception");
        }
        wchar_t mod[64] = {};
        DWORD_PTR off = 0;
        moduleFor((const void*)er->ExceptionAddress, mod, 64, &off);
        if (mod[0]) wsprintfW(where, L"%s+0x%lX", mod, (unsigned long)off);
        else wsprintfW(where, L"0x%p", (void*)er->ExceptionAddress);
    } else {
        wsprintfW(what, L"%s", p->why ? p->why : L"unhandled exception");
        wsprintfW(where, L"-");
    }
    // proc= answers "which process produced this dump?" without opening it.
    wchar_t line[1024] = {};
    if (er) {
        wsprintfW(line,
            L"dll crash: src=%s proc=%s pid=%u sess=%u code=0x%08lX %s at %s "
            L"tid=%u dump=%s",
            p->src, p->proc, (unsigned)GetCurrentProcessId(), (unsigned)p->sess,
            (unsigned long)er->ExceptionCode, what, where, (unsigned)p->tid,
            p->dumpOk ? p->dumpName : L"FAILED");
    } else {
        wsprintfW(line,
            L"dll crash: src=%s proc=%s pid=%u sess=%u %s tid=%u dump=%s",
            p->src, p->proc, (unsigned)GetCurrentProcessId(), (unsigned)p->sess,
            what, (unsigned)p->tid, p->dumpOk ? p->dumpName : L"FAILED");
    }
    appendUtf8(p->logPath, line);
    pruneDumps(p->dir);
    return 0;
}

static LONG WINAPI filter(EXCEPTION_POINTERS* ep) {
    if (InterlockedExchange(&g_busy, 1) != 0)
        return EXCEPTION_EXECUTE_HANDLER; // already reporting: just die
    Fault* p = &g_fault;
    p->ep = ep;
    p->tid = GetCurrentThreadId();
    p->dumpOk = false;
    p->src[0] = 0;
    lstrcpynW(p->src, g_src, (int)_countof(p->src));
    procTag(p->proc, (int)_countof(p->proc));
    DWORD sess = 0xFFFFFFFF;
    if (!ProcessIdToSessionId(GetCurrentProcessId(), &sess)) sess = 0xFFFFFFFF;
    p->sess = sess;
    dumpDir(p->dir, (int)_countof(p->dir));
    lstrcpynW(p->logPath, p->dir, (int)_countof(p->logPath));
    lstrcatW(p->logPath, L"\\action.log");
    SYSTEMTIME st{};
    GetLocalTime(&st);
    // The dump name carries the host process as well, so a folder holding
    // faults from the app, Frame Server and a browser stays readable.
    wsprintfW(p->dumpName, L"crash-%s-%04d%02d%02d-%02d%02d%02d-%u.dmp",
        p->proc, st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond,
        (unsigned)GetCurrentProcessId());
    lstrcpynW(p->dumpPath, p->dir, (int)_countof(p->dumpPath));
    lstrcatW(p->dumpPath, L"\\");
    lstrcatW(p->dumpPath, p->dumpName);
    HANDLE th = CreateThread(nullptr, 0, writer, nullptr, 0, nullptr);
    if (!th) {
        writer(nullptr); // no thread available: best effort
        return EXCEPTION_EXECUTE_HANDLER;
    }
    WaitForSingleObject(th, 20000);
    CloseHandle(th);
    return EXCEPTION_EXECUTE_HANDLER; // terminate the host, as before
}

// Install from DllMain(DLL_PROCESS_ATTACH). Skipped inside our own app, which
// already installs a handler: taking it over would replace a working report
// with a second, differently named one.
static void install(const wchar_t* src) {
    if (!src) return;
    wchar_t exe[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, exe, (DWORD)_countof(exe));
    const wchar_t* b = wcsrchr(exe, L'\\');
    b = b ? b + 1 : exe;
    if (_wcsicmp(b, L"GTXBroadcast.exe") == 0) return;
    lstrcpynW(g_src, src, (int)_countof(g_src));
    SetUnhandledExceptionFilter(filter);
}

} // namespace zcr

#endif // ZANPHAR_CRASH_REPORT_H
