// devpath_probe: try to open device-interface symbolic links exactly as the
// frame server / KS proxy would, and report the Win32 error code.
#include <windows.h>
#include <stdio.h>

static DWORD WINAPI open_it(LPVOID p)
{
    HANDLE h = CreateFileW((const wchar_t *)p, GENERIC_READ | GENERIC_WRITE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE)
        return GetLastError();
    CloseHandle(h);
    return 0;
}

static void probe(const wchar_t *path)
{
    HANDLE th = CreateThread(NULL, 0, open_it, (LPVOID)path, 0, NULL);
    DWORD wr = WaitForSingleObject(th, 4000);
    if (wr != WAIT_OBJECT_0) {
        wprintf(L"TIMEOUT (>4s)      %ls\n", path);
        return;
    }
    DWORD code = 0;
    GetExitCodeThread(th, &code);
    CloseHandle(th);
    if (code == 0)
        wprintf(L"OK                 %ls\n", path);
    else
        wprintf(L"MISS %-5lu (0x%08lX) %ls\n", code, code, path);
}

int wmain(void)
{
    /* sensor camera class, which FrameServer read just before exiting */
    probe(L"\\\\?\\ROOT#SYSTEM#0000#{3c0d501a-140b-11d1-b40f-00a0c9223196}");
    probe(L"\\\\?\\USB#VID_048E&PID_0880&MI_00#6&23884205&0&0000#{3c0d501a-140b-11d1-b40f-00a0c9223196}");
    /* the camera's real KS interfaces */
    probe(L"\\\\?\\USB#VID_048E&PID_0880&MI_00#6&23884205&0&0000#{e5323777-f976-4f5b-9b55-b94699c46e44}\\GLOBAL");
    probe(L"\\\\?\\USB#VID_048E&PID_0880&MI_00#6&23884205&0&0000#{65e8773d-8f56-11d0-a3b9-00a0c9223196}\\GLOBAL");
    probe(L"\\\\?\\USB#VID_048E&PID_0880&MI_00#6&23884205&0&0000#{6994ad05-93ef-11d0-a3cc-00a0c9223196}\\GLOBAL");
    return 0;
}
