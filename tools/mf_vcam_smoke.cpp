// Opens the published MF virtual camera the way a client does - through the
// device source (which for a virtual camera is hosted by the Frame Server) -
// and reads frames with an IMFSourceReader. Prints how many arrived, at what
// size, and how long they took, so "the camera starts" can be checked without
// a browser.
#define UNICODE
#define _UNICODE
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <cstdio>
#include <vector>

int main(int argc, char** argv) {
    const wchar_t* want = (argc > 1) ? L"" : L"Zanphar";
    (void)want;
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(MFStartup(MF_VERSION))) { printf("MFStartup failed\n"); return 2; }
    IMFAttributes* at = nullptr;
    MFCreateAttributes(&at, 1);
    at->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
    IMFActivate** acts = nullptr;
    UINT32 n = 0;
    HRESULT hr = MFEnumDeviceSources(at, &acts, &n);
    printf("MFEnumDeviceSources hr=%08lx devices=%u\n", hr, n);
    IMFActivate* pick = nullptr;
    for (UINT32 i = 0; i < n; ++i) {
        wchar_t* name = nullptr; UINT32 len = 0;
        if (SUCCEEDED(acts[i]->GetAllocatedString(MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME, &name, &len)) && name) {
            printf("  [%u] %ls\n", i, name);
            if (wcsstr(name, L"Zanphar") && !pick) { pick = acts[i]; pick->AddRef(); }
            CoTaskMemFree(name);
        }
        acts[i]->Release();
    }
    CoTaskMemFree(acts);
    at->Release();
    if (!pick) { printf("virtual camera not listed\n"); return 2; }

    IMFMediaSource* src = nullptr;
    hr = pick->ActivateObject(IID_PPV_ARGS(&src));
    printf("ActivateObject hr=%08lx\n", hr);
    pick->Release();
    if (FAILED(hr) || !src) return 2;

    IMFSourceReader* rd = nullptr;
    hr = MFCreateSourceReaderFromMediaSource(src, nullptr, &rd);
    printf("MFCreateSourceReader hr=%08lx\n", hr);
    if (SUCCEEDED(hr) && rd) {
        // Native type is offered by the source; leave it at default.
        DWORD start = GetTickCount();
        int got = 0; LONG w = 0, h = 0;
        for (int i = 0; i < 400 && GetTickCount() - start < 8000; ++i) {
            DWORD flags = 0; LONGLONG ts = 0; IMFSample* s = nullptr;
            hr = rd->ReadSample(MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, nullptr, &flags, &ts, &s);
            if (FAILED(hr)) { printf("ReadSample hr=%08lx after %d\n", hr, got); break; }
            if (s) {
                ++got;
                if (got == 1) {
                    IMFMediaType* mt = nullptr;
                    if (SUCCEEDED(rd->GetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, &mt)) && mt) {
                        UINT32 uw = 0, uh = 0;
                        MFGetAttributeSize(mt, MF_MT_FRAME_SIZE, &uw, &uh);
                        w = (LONG)uw; h = (LONG)uh; mt->Release();
                    }
                    printf("first sample ts=%lld\n", ts);
                }
                s->Release();
            } else if (flags & MF_SOURCE_READERF_ENDOFSTREAM) {
                printf("end of stream after %d\n", got);
                break;
            }
        }
        printf("frames=%d in %lu ms, %ldx%ld\n", got, (unsigned long)(GetTickCount() - start), w, h);
        rd->Release();
    }
    src->Shutdown();
    src->Release();
    MFShutdown();
    CoUninitialize();
    return 0;
}
