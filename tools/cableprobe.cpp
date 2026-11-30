// CABLE diagnostic: enumerates audio endpoints, tests opening every
// CABLE-named output in the app's exact format, captures briefly from every
// CABLE-named input, and reports Windows defaults + endpoint states.
// Usage: cableprobe.exe  (prints report, exit 0; exit 2 if nothing CABLE found)
#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <propsys.h>
#include <propidl.h>
#include <functiondiscoverykeys_devpkey.h>
#include <mmsystem.h>
#include <cstdio>
#include <string>
#include <cmath>
#include <cstdint>

static const wchar_t* stateName(DWORD s) {
    switch (s) {
    case DEVICE_STATE_ACTIVE: return L"ACTIVE";
    case DEVICE_STATE_DISABLED: return L"DISABLED";
    case DEVICE_STATE_NOTPRESENT: return L"NOTPRESENT";
    case DEVICE_STATE_UNPLUGGED: return L"UNPLUGGED";
    default: return L"?";
    }
}

static std::wstring propName(IMMDevice* d) {
    std::wstring out;
    IPropertyStore* ps = nullptr;
    if (SUCCEEDED(d->OpenPropertyStore(STGM_READ, &ps)) && ps) {
        PROPVARIANT v{}; PropVariantInit(&v);
        if (SUCCEEDED(ps->GetValue(PKEY_Device_FriendlyName, &v)) &&
                v.vt == VT_LPWSTR && v.pwszVal) out = v.pwszVal;
        PropVariantClear(&v);
        ps->Release();
    }
    return out;
}

int main() {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    IMMDeviceEnumerator* de = nullptr;
    HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_INPROC_SERVER,
        __uuidof(IMMDeviceEnumerator), (void**)&de);
    if (FAILED(hr) || !de) { printf("no MMDeviceEnumerator hr=0x%08lx\n", hr); return 1; }

    bool foundCable = false;
    for (int flow = 0; flow < 2; ++flow) {
        EDataFlow dir = flow ? eCapture : eRender;
        printf("=== %s endpoints (WASAPI) ===\n", flow ? "CAPTURE" : "RENDER");
        IMMDeviceCollection* col = nullptr;
        if (FAILED(de->EnumAudioEndpoints(dir, DEVICE_STATEMASK_ALL, &col)) || !col) {
            printf("  enum failed\n"); continue;
        }
        UINT n = 0; col->GetCount(&n);
        for (UINT i = 0; i < n; ++i) {
            IMMDevice* d = nullptr;
            if (FAILED(col->Item(i, &d)) || !d) continue;
            LPWSTR id = nullptr; d->GetId(&id);
            DWORD st = 0; d->GetState(&st);
            std::wstring nm = propName(d);
            bool cable = nm.find(L"CABLE") != std::wstring::npos;
            if (cable) foundCable = true;
            printf("  [%ls] %ls state=%ls\n", cable ? L"CABLE" : L"     ",
                nm.c_str(), stateName(st));
            if (cable) {
                wprintf(L"        id=%ls\n", id ? id : L"?");
                if (st == DEVICE_STATE_ACTIVE) {
                    IAudioClient* cli = nullptr;
                    hr = d->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void**)&cli);
                    printf("        Activate(IAudioClient) hr=0x%08lx\n", hr);
                    if (SUCCEEDED(hr) && cli) {
                        WAVEFORMATEX* mix = nullptr;
                        if (SUCCEEDED(cli->GetMixFormat(&mix)) && mix) {
                            printf("        mix: tag=%u ch=%u sr=%lu bits=%u\n",
                                mix->wFormatTag, mix->nChannels, mix->nSamplesPerSec, mix->wBitsPerSample);
                            CoTaskMemFree(mix);
                        }
                        // The app's exact feed/capture format: 48k mono PCM16.
                        WAVEFORMATEX app{}; app.wFormatTag = WAVE_FORMAT_PCM;
                        app.nChannels = 1; app.nSamplesPerSec = 48000;
                        app.wBitsPerSample = 16; app.nBlockAlign = 2; app.nAvgBytesPerSec = 96000;
                        if (!flow) { // render: can shared mode take our format?
                            hr = cli->IsFormatSupported(AUDCLNT_SHAREMODE_SHARED, &app, nullptr);
                            printf("        IsFormatSupported(48k/mono16,shared) hr=0x%08lx%s\n",
                                hr, SUCCEEDED(hr) ? " OK" : " FAIL");
                            if (SUCCEEDED(hr)) {
                                hr = cli->Initialize(AUDCLNT_SHAREMODE_SHARED,
                                    AUDCLNT_STREAMFLAGS_EVENTCALLBACK, 1000000, 0, &app, nullptr);
                                printf("        Initialize(render,event) hr=0x%08lx%s\n",
                                    hr, SUCCEEDED(hr) ? " OK" : " FAIL");
                                if (SUCCEEDED(hr)) cli->Stop();
                            }
                        } else { // capture: 2s sample, count packets + peak
                            hr = cli->Initialize(AUDCLNT_SHAREMODE_SHARED, 0, 1000000, 0, &app, nullptr);
                            printf("        Initialize(capture) hr=0x%08lx%s\n",
                                hr, SUCCEEDED(hr) ? " OK" : " FAIL");
                            if (SUCCEEDED(hr)) {
                                IAudioCaptureClient* cap = nullptr;
                                hr = cli->GetService(__uuidof(IAudioCaptureClient), (void**)&cap);
                                if (SUCCEEDED(hr) && cap) {
                                    cli->Start();
                                    uint64_t frames = 0, pkts = 0; float peak = 0;
                                    DWORD t0 = GetTickCount();
                                    while (GetTickCount() - t0 < 2000) {
                                        UINT32 np = 0;
                                        if (FAILED(cap->GetNextPacketSize(&np)) || !np) { Sleep(20); continue; }
                                        BYTE* data = nullptr; UINT32 got = 0; DWORD fl = 0;
                                        if (FAILED(cap->GetBuffer(&data, &got, &fl, nullptr, nullptr))) break;
                                        if (!(fl & AUDCLNT_BUFFERFLAGS_SILENT) && data) {
                                            short* p = (short*)data;
                                            for (UINT32 k = 0; k < got; ++k) {
                                                float v = p[k] / 32768.f;
                                                float a = v < 0 ? -v : v;
                                                if (a > peak) peak = a;
                                            }
                                        }
                                        cap->ReleaseBuffer(got);
                                        frames += got; ++pkts;
                                    }
                                    cli->Stop();
                                    printf("        2s capture: packets=%llu frames=%llu peak=%.3f %s\n",
                                        (unsigned long long)pkts, (unsigned long long)frames, peak,
                                        frames ? "(STREAMING)" : "(NO DATA)");
                                }
                                if (cap) cap->Release();
                            }
                        }
                        cli->Release();
                    }
                }
            }
            if (id) CoTaskMemFree(id);
            d->Release();
        }
        col->Release();
    }

    printf("=== MME outputs (waveOut) ===\n");
    UINT nOut = waveOutGetNumDevs();
    for (UINT i = 0; i < nOut; ++i) {
        WAVEOUTCAPSW c{};
        if (waveOutGetDevCapsW(i, &c, sizeof c) != MMSYSERR_NOERROR) { printf("  [%u] <caps fail>\n", i); continue; }
        bool cable = wcsstr(c.szPname, L"CABLE") != nullptr;
        if (cable) foundCable = true;
        printf("  [%u][%ls] %ls\n", i, cable ? L"CABLE" : L"     ", c.szPname);
        if (cable) {
            WAVEFORMATEX app{}; app.wFormatTag = WAVE_FORMAT_PCM;
            app.nChannels = 1; app.nSamplesPerSec = 48000;
            app.wBitsPerSample = 16; app.nBlockAlign = 2; app.nAvgBytesPerSec = 96000;
            HWAVEOUT h = nullptr;
            MMRESULT r = waveOutOpen(&h, i, &app, 0, 0, CALLBACK_NULL);
            printf("      waveOutOpen(48k/mono16) mmr=%u%s\n", r, r == MMSYSERR_NOERROR ? " OK" : " FAIL");
            if (r == MMSYSERR_NOERROR) {
                // Write 0.5s of 440Hz tone: proves the cable actually sinks data.
                const int N = 24000; static short buf[N];
                for (int k = 0; k < N; ++k) buf[k] = (short)(10000 * sin(6.2832 * 440 * k / 48000));
                WAVEHDR wh{}; wh.lpData = (LPSTR)buf; wh.dwBufferLength = sizeof buf;
                r = waveOutPrepareHeader(h, &wh, sizeof wh);
                printf("      prepare mmr=%u%s\n", r, r == MMSYSERR_NOERROR ? " OK" : " FAIL");
                if (r == MMSYSERR_NOERROR) {
                    r = waveOutWrite(h, &wh, sizeof wh);
                    printf("      write mmr=%u%s (tone sent, check CABLE Output side)\n",
                        r, r == MMSYSERR_NOERROR ? " OK" : " FAIL");
                    DWORD t0 = GetTickCount();
                    while (!(wh.dwFlags & WHDR_DONE) && GetTickCount() - t0 < 3000) Sleep(20);
                    printf("      played=%s\n", (wh.dwFlags & WHDR_DONE) ? "YES" : "TIMEOUT");
                    waveOutUnprepareHeader(h, &wh, sizeof wh);
                }
                waveOutClose(h);
            }
        }
    }
    printf("=== MME inputs (waveIn) ===\n");
    UINT nIn = waveInGetNumDevs();
    for (UINT i = 0; i < nIn; ++i) {
        WAVEINCAPSW c{};
        if (waveInGetDevCapsW(i, &c, sizeof c) != MMSYSERR_NOERROR) { printf("  [%u] <caps fail>\n", i); continue; }
        bool cable = wcsstr(c.szPname, L"CABLE") != nullptr;
        if (cable) foundCable = true;
        printf("  [%u][%ls] %ls\n", i, cable ? L"CABLE" : L"     ", c.szPname);
    }

    printf("=== Windows defaults ===\n");
    for (int k = 0; k < 4; ++k) {
        EDataFlow dir = (k < 2) ? eRender : eCapture;
        ERole role = (k % 2) ? eCommunications : eConsole;
        IMMDevice* d = nullptr;
        hr = de->GetDefaultAudioEndpoint(dir, role, &d);
        if (SUCCEEDED(hr) && d) {
            wprintf(L"  %ls/%ls: %ls\n", dir == eRender ? L"render" : L"capture",
                role == eConsole ? L"console" : L"comm", propName(d).c_str());
            d->Release();
        } else printf("  default %d hr=0x%08lx\n", k, hr);
    }
    de->Release();
    CoUninitialize();
    printf(foundCable ? "CABLE devices present\n" : "NO CABLE devices found at all\n");
    return foundCable ? 0 : 2;
}
