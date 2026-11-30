// mf_capture_probe: can Media Foundation capture real frames from a camera
// right now? The Windows Camera Frame Server on this machine dies at start
// (0x80070002), and the app's MF path surfaces that as MFCaptureEngine 258.
// This probe answers two questions with hard numbers:
//   1. does MFEnumDeviceSources list the camera at all?
//   2. does ActivateObject + SourceReader deliver frames (and how fast)?
// Every step is printed before it runs and a watchdog thread reports the
// step it is stuck in, so a blocking activation shows up as a stuck step
// instead of a silent hang.
// Usage: mf_capture_probe.exe [friendly-name-substring] [seconds]
#define UNICODE
#define _UNICODE
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <string>
#include <cstdio>

static volatile LONG g_step = 0;
static const char* stepName(LONG s) {
    switch (s) {
    case 0: return "start";
    case 1: return "MFStartup";
    case 2: return "MFEnumDeviceSources";
    case 3: return "ActivateObject (Frame Server activation)";
    case 4: return "CreateSourceReader";
    case 5: return "SetCurrentMediaType (NV12)";
    case 6: return "ReadSample";
    case 7: return "done";
    default: return "?";
    }
}
static DWORD WINAPI watchdog(LPVOID) {
    for (int i = 1; i <= 30; ++i) {
        Sleep(1000);
        printf("[wd] %2ds step=%ld (%s)\n", i, (long)g_step, stepName(g_step));
        fflush(stdout);
    }
    printf("[wd] still blocked after 30s in step %ld (%s) - aborting\n",
        (long)g_step, stepName(g_step));
    fflush(stdout);
    ExitProcess(3);
}

static std::wstring widen(const char* s) {
    wchar_t buf[256] = {};
    MultiByteToWideChar(CP_UTF8, 0, s, -1, buf, 256);
    return buf;
}

int main(int argc, char** argv) {
    std::wstring want = argc > 1 ? widen(argv[1]) : L"USB Webcam";
    int seconds = argc > 2 ? atoi(argv[2]) : 5;
    if (seconds < 1) seconds = 5;
    CreateThread(nullptr, 0, watchdog, nullptr, 0, nullptr);

    g_step = 1;
    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    printf("CoInitializeEx hr=%08lx\n", (unsigned long)hr); fflush(stdout);
    hr = MFStartup(MF_VERSION, MFSTARTUP_FULL);
    printf("MFStartup hr=%08lx\n", (unsigned long)hr); fflush(stdout);
    if (FAILED(hr)) return 4;

    g_step = 2;
    IMFAttributes* attr = nullptr;
    hr = MFCreateAttributes(&attr, 2);
    if (SUCCEEDED(hr))
        hr = attr->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE,
                           MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
    IMFActivate** devs = nullptr;
    UINT32 n = 0;
    printf("enumerating...\n"); fflush(stdout);
    hr = attr ? MFEnumDeviceSources(attr, &devs, &n) : E_FAIL;
    printf("MFEnumDeviceSources hr=%08lx count=%u\n", (unsigned long)hr, n);
    fflush(stdout);
    IMFActivate* pick = nullptr;
    for (UINT32 i = 0; i < n; ++i) {
        WCHAR* nm = nullptr; UINT32 len = 0;
        if (SUCCEEDED(devs[i]->GetAllocatedString(MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME,
                                                  &nm, &len)) && nm) {
            printf("  mf camera: %ls\n", nm);
            if (!pick && want.size() && std::wstring(nm).find(want) != std::wstring::npos)
                pick = devs[i];
            CoTaskMemFree(nm);
        }
    }
    fflush(stdout);
    if (!pick) { printf("RESULT: FAIL - no MF camera matched\n"); return 5; }

    g_step = 3;
    printf("activating source...\n"); fflush(stdout);
    IMFMediaSource* src = nullptr;
    DWORD t0 = GetTickCount();
    hr = pick->ActivateObject(IID_IMFMediaSource, (void**)&src);
    printf("ActivateObject hr=%08lx in %lu ms\n", (unsigned long)hr,
           (unsigned long)(GetTickCount() - t0)); fflush(stdout);
    if (FAILED(hr) || !src) { printf("RESULT: FAIL - activation\n"); return 6; }

    g_step = 4;
    IMFSourceReader* reader = nullptr;
    hr = MFCreateSourceReaderFromMediaSource(src, nullptr, &reader);
    printf("CreateSourceReader hr=%08lx\n", (unsigned long)hr); fflush(stdout);
    if (FAILED(hr) || !reader) return 7;

    g_step = 5;
    IMFMediaType* mt = nullptr;
    MFCreateMediaType(&mt);
    mt->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    mt->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
    hr = reader->SetCurrentMediaType((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, nullptr, mt);
    printf("SetCurrentMediaType(NV12) hr=%08lx\n", (unsigned long)hr); fflush(stdout);

    g_step = 6;
    DWORD start = GetTickCount();
    int frames = 0, errors = 0;
    DWORD firstFrameMs = 0;
    int w = 0, h = 0;
    while (GetTickCount() - start < (DWORD)seconds * 1000) {
        DWORD flags = 0; LONGLONG ts = 0;
        IMFSample* sample = nullptr;
        hr = reader->ReadSample((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0,
                                nullptr, &flags, &ts, &sample);
        if (FAILED(hr)) {
            if (!errors) printf("ReadSample hr=%08lx\n", (unsigned long)hr);
            ++errors;
            Sleep(50);
            continue;
        }
        if (flags & MF_SOURCE_READERF_ENDOFSTREAM) break;
        if (sample) {
            if (!frames) {
                firstFrameMs = GetTickCount() - start;
                IMFMediaType* cur = nullptr;
                UINT32 tw = 0, th = 0;
                if (SUCCEEDED(reader->GetCurrentMediaType(
                        (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, &cur)) && cur) {
                    MFGetAttributeSize(cur, MF_MT_FRAME_SIZE, &tw, &th);
                    w = (int)tw; h = (int)th;
                    cur->Release();
                }
                printf("first frame after %lu ms  %dx%d  nv12=%d\n",
                       (unsigned long)firstFrameMs, w, h, FAILED(hr) ? 0 : 1);
                fflush(stdout);
            }
            ++frames;
            sample->Release();
        }
    }
    printf("frames=%d errors=%d over %ds\n", frames, errors, seconds);
    g_step = 7;
    if (frames > 0) printf("RESULT: PASS - camera delivers frames over Media Foundation\n");
    else            printf("RESULT: FAIL - activation ok but no frames\n");
    fflush(stdout);
    return frames > 0 ? 0 : 8;
}
