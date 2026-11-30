// Holds the microphone endpoint exclusively for a few seconds, so the app's
// "device in use" path can be walked without a second audio application.
//
//   mic_busy [--seconds N] [--device <substring>] [--shared]
//
// It prints the endpoint it claims, the result of the exclusive open, what a
// shared-mode client gets while the hold is up (expected: AUDCLNT_E_DEVICE_IN_USE),
// and what the app's own MME path gets (waveInOpen over WAVE_MAPPER) - then it
// releases the endpoint and the meter/feed recover on the next tick.
//
// Exit: 0 held and released, 3 the endpoint was already held by someone else,
//       2 nothing to claim (no capture device, or exclusive mode not allowed).
#define UNICODE
#define _UNICODE
#define WINVER 0x0A00
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <mmreg.h>
#include <mmsystem.h>
#include <cstdio>
#include <cstring>
#include <string>

// Local GUIDs: the tool then needs nothing beyond ole32 to link, and none of
// the DEFINE_GUID symbols the headers only declare.
static const GUID kCLSID_Enum = { 0xbcde0395, 0xe52f, 0x467c,
    { 0x8e, 0x3d, 0xc4, 0x57, 0x92, 0x91, 0x69, 0x2e } };
static const GUID kIID_Enum = { 0xa95664d2, 0x9614, 0x4f35,
    { 0xa7, 0x46, 0xde, 0x8d, 0xb6, 0x36, 0x17, 0xe6 } };
static const GUID kIID_Client = { 0x1cb9ad4c, 0xdbfa, 0x4c32,
    { 0xb1, 0x78, 0xc2, 0xf5, 0x68, 0xa7, 0x03, 0xb2 } };
static const PROPERTYKEY kFriendlyName = {
    { 0xa45c254e, 0xdf1c, 0x4efd, { 0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0 } },
    14 };

static std::wstring wide(const char* s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, nullptr, 0);
    std::wstring w((size_t)(n > 0 ? n - 1 : 0), L'\0');
    if (n > 1) MultiByteToWideChar(CP_UTF8, 0, s, -1, &w[0], n);
    return w;
}

static std::wstring nameOf(IMMDevice* d) {
    IPropertyStore* ps = nullptr;
    if (!d || FAILED(d->OpenPropertyStore(STGM_READ, &ps)) || !ps) return L"?";
    PROPVARIANT v;
    PropVariantInit(&v);
    std::wstring out = L"?";
    if (SUCCEEDED(ps->GetValue(kFriendlyName, &v)) && v.vt == VT_LPWSTR && v.pwszVal)
        out = v.pwszVal;
    PropVariantClear(&v);
    ps->Release();
    return out;
}

// The app captures over MME (waveIn), not WASAPI, so the interesting question
// is what that path answers while the endpoint is claimed exclusively.
static MMRESULT mmeProbe() {
    WAVEFORMATEX f = {};
    f.wFormatTag = WAVE_FORMAT_PCM;
    f.nChannels = 1;
    f.nSamplesPerSec = 44100;
    f.wBitsPerSample = 16;
    f.nBlockAlign = (WORD)(f.nChannels * f.wBitsPerSample / 8);
    f.nAvgBytesPerSec = f.nSamplesPerSec * f.nBlockAlign;
    HWAVEIN h = nullptr;
    MMRESULT r = waveInOpen(&h, WAVE_MAPPER, &f, 0, 0, CALLBACK_NULL);
    if (r == MMSYSERR_NOERROR) {
        waveInStart(h);
        Sleep(250);
        waveInReset(h);
        waveInClose(h);
    }
    return r;
}

int main(int argc, char** argv) {
    int seconds = 8;
    std::wstring want;
    bool shared = false;
    for (int i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "--seconds") && i + 1 < argc) seconds = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--device") && i + 1 < argc) want = wide(argv[++i]);
        else if (!strcmp(argv[i], "--shared")) shared = true;
        else if (argv[i][0] != '-' && atoi(argv[i]) > 0) seconds = atoi(argv[i]);
        else {
            printf("usage: mic_busy [seconds] [--device <substring>] [--shared]\n");
            return 2;
        }
    }
    if (seconds < 1) seconds = 1;

    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    IMMDeviceEnumerator* en = nullptr;
    if (FAILED(CoCreateInstance(kCLSID_Enum, nullptr, CLSCTX_ALL, kIID_Enum, (void**)&en)) || !en) {
        printf("no MMDeviceEnumerator\n");
        return 2;
    }
    IMMDevice* dev = nullptr;
    if (want.empty()) {
        if (FAILED(en->GetDefaultAudioEndpoint(eCapture, eConsole, &dev))) dev = nullptr;
    } else {
        IMMDeviceCollection* all = nullptr;
        UINT32 n = 0;
        if (SUCCEEDED(en->EnumAudioEndpoints(eCapture, DEVICE_STATE_ACTIVE, &all)) && all &&
                SUCCEEDED(all->GetCount(&n))) {
            for (UINT32 i = 0; i < n && !dev; ++i) {
                IMMDevice* d = nullptr;
                if (FAILED(all->Item(i, &d)) || !d) continue;
                if (nameOf(d).find(want) != std::wstring::npos) dev = d;
                else d->Release();
            }
        }
        if (all) all->Release();
    }
    en->Release();
    if (!dev) { printf("no capture endpoint matches\n"); return 2; }
    printf("device: %ls\n", nameOf(dev).c_str());

    IAudioClient* cl = nullptr;
    if (FAILED(dev->Activate(kIID_Client, CLSCTX_ALL, nullptr, (void**)&cl)) || !cl) {
        printf("Activate(IAudioClient) failed\n");
        dev->Release();
        return 2;
    }
    WAVEFORMATEX* mix = nullptr;
    if (FAILED(cl->GetMixFormat(&mix)) || !mix) {
        printf("GetMixFormat failed\n");
        cl->Release();
        dev->Release();
        return 2;
    }
    const AUDCLNT_SHAREMODE mode = shared ? AUDCLNT_SHAREMODE_SHARED : AUDCLNT_SHAREMODE_EXCLUSIVE;
    // Exclusive mode only accepts the device's own formats, and asking for a
    // format it rejects still costs the running apps a capture hiccup - so the
    // format is negotiated first and Initialize only runs on an accepted one.
    WAVEFORMATEX* chosen = nullptr;
    if (shared) {
        chosen = (WAVEFORMATEX*)CoTaskMemAlloc(sizeof(WAVEFORMATEX) + mix->cbSize);
        CopyMemory(chosen, mix, sizeof(WAVEFORMATEX) + mix->cbSize);
    } else {
        // An exclusive open only takes a format the device itself handles, and
        // multi-channel / high-rate devices expect WAVEFORMATEXTENSIBLE. Each
        // candidate is negotiated with IsFormatSupported first (ppClosestMatch
        // must be NULL in exclusive mode), so Initialize only runs on a format
        // the device already agreed to.
        static const GUID kSubPcm = { 0x00000001, 0x0000, 0x0010,
            { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 } };
        static const GUID kSubFloat = { 0x00000003, 0x0000, 0x0010,
            { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 } };
        struct Cand { WAVEFORMATEXTENSIBLE x; } cands[6] = {};
        int nc = 0;
        auto add = [&](const GUID& sub, WORD bits, WORD ch, DWORD rate) {
            if (nc >= 6) return;
            WAVEFORMATEXTENSIBLE& w = cands[nc++].x;
            WAVEFORMATEX& f = w.Format;
            f.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
            f.nChannels = ch;
            f.nSamplesPerSec = rate;
            f.wBitsPerSample = bits;
            f.nBlockAlign = (WORD)(ch * bits / 8);
            f.nAvgBytesPerSec = rate * f.nBlockAlign;
            f.cbSize = sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX);
            w.Samples.wValidBitsPerSample = bits;
            w.dwChannelMask = ch == 1 ? SPEAKER_FRONT_CENTER : (SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT);
            w.SubFormat = sub;
        };
        const WORD mixCh = mix->nChannels ? mix->nChannels : 2;
        const DWORD mixRate = mix->nSamplesPerSec ? mix->nSamplesPerSec : 48000;
        add(kSubPcm, 16, mixCh, mixRate);
        add(kSubFloat, 32, mixCh, mixRate);
        add(kSubPcm, 16, 1, mixRate);
        add(kSubPcm, 16, 2, 48000);
        add(kSubPcm, 16, 1, 48000);
        add(kSubFloat, 32, 1, 48000);
        for (int i = 0; i < nc && !chosen; ++i) {
            if (cl->IsFormatSupported(mode, &cands[i].x.Format, nullptr) != S_OK) continue;
            chosen = (WAVEFORMATEX*)CoTaskMemAlloc(sizeof(WAVEFORMATEXTENSIBLE));
            CopyMemory(chosen, &cands[i].x, sizeof(WAVEFORMATEXTENSIBLE));
            printf("format: %u ch, %lu Hz, %u bit%s\n", (unsigned)cands[i].x.Format.nChannels,
                (unsigned long)cands[i].x.Format.nSamplesPerSec,
                (unsigned)cands[i].x.Format.wBitsPerSample,
                IsEqualGUID(cands[i].x.SubFormat, kSubFloat) ? " float" : "");
        }
    }
    // 200 ms: the exclusive-mode ceiling is 500 ms (pull) / 2 s (push), and a
    // longer request fails the whole open with AUDCLNT_E_BUFFER_SIZE_ERROR.
    HRESULT hr = chosen ? cl->Initialize(mode, 0, 2000000, 0, chosen, nullptr)
                        : AUDCLNT_E_UNSUPPORTED_FORMAT;
    printf("%s open: hr=%08lx%s\n", shared ? "shared" : "exclusive", (unsigned long)hr,
        hr == S_OK ? (shared ? " (not exclusive - the app keeps the mic)" : " (endpoint claimed)") : "");
    auto done = [&](int code) {
        CoTaskMemFree(chosen);
        CoTaskMemFree(mix);
        cl->Release();
        dev->Release();
        CoUninitialize();
        return code;
    };
    if (hr == AUDCLNT_E_DEVICE_IN_USE) {
        printf("already held by another app (or the live feed) - stop it first\n");
        return done(3);
    }
    if (hr == AUDCLNT_E_EXCLUSIVE_MODE_NOT_ALLOWED) {
        printf("this endpoint forbids exclusive mode: Sound settings > the device >\n"
               "Advanced > allow applications to take exclusive control\n");
        return done(2);
    }
    if (FAILED(hr)) {
        printf("no exclusive format the endpoint accepts\n");
        return done(2);
    }
    if (FAILED(cl->Start())) { printf("Start failed\n"); }

    printf("holding for %d s - press Test microphone now\n", seconds);
    Sleep(300);

    // What a second (shared) client sees while the hold is up.
    IAudioClient* probe = nullptr;
    if (SUCCEEDED(dev->Activate(kIID_Client, CLSCTX_ALL, nullptr, (void**)&probe)) && probe) {
        HRESULT phr = probe->Initialize(AUDCLNT_SHAREMODE_SHARED, 0, 10000000, 0, mix, nullptr);
        printf("shared client while held: hr=%08lx%s\n", (unsigned long)phr,
            phr == AUDCLNT_E_DEVICE_IN_USE ? " (device in use, as expected)" : "");
        probe->Release();
    }

    // And what the app's own capture path answers.
    MMRESULT mr = mmeProbe();
    printf("mme (waveInOpen, the app's path): %u%s\n", (unsigned)mr,
        mr == MMSYSERR_NOERROR ? " (opened - the app sees the endpoint, likely silent)"
                               : " (refused)");

    Sleep((DWORD)(seconds > 1 ? (seconds - 1) * 1000 : 0));
    cl->Stop();
    printf("released\n");
    return done(0);
}
