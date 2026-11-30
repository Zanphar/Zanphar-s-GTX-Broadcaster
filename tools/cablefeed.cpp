// cablefeed: measures what actually arrives on CABLE Output (the call-app
// side) via MME waveIn. Proves the app's feed reaches the cable.
// Usage: cablefeed.exe [seconds]  (default 4)
#include <windows.h>
#include <mmsystem.h>
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <cmath>
#include <vector>

int main(int argc, char** argv) {
    int secs = argc > 1 ? atoi(argv[1]) : 4;
    if (secs < 1) secs = 1; if (secs > 15) secs = 15;
    // Target MME input: first CABLE by default, or explicit id as argv[2].
    UINT cableId = (UINT)-1;
    UINT n = waveInGetNumDevs();
    if (argc > 2) cableId = (UINT)atoi(argv[2]);
    else for (UINT i = 0; i < n; ++i) {
        WAVEINCAPSW c{};
        if (waveInGetDevCapsW(i, &c, sizeof c) == MMSYSERR_NOERROR &&
            wcsstr(c.szPname, L"CABLE")) { cableId = i; break; }
    }
    if (cableId == (UINT)-1 || cableId >= n) { printf("input not found\n"); return 2; }
    WAVEFORMATEX fmt{};
    fmt.wFormatTag = WAVE_FORMAT_PCM; fmt.nChannels = 1;
    fmt.nSamplesPerSec = 48000; fmt.wBitsPerSample = 16;
    fmt.nBlockAlign = 2; fmt.nAvgBytesPerSec = 96000;
    HWAVEIN h = nullptr;
    if (waveInOpen(&h, cableId, &fmt, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR || !h) {
        printf("waveInOpen failed\n"); return 1;
    }
    const size_t per = 4800;
    std::vector<short> b0(per, 0), b1(per, 0);
    WAVEHDR h0{}, h1{};
    h0.lpData = (LPSTR)b0.data(); h0.dwBufferLength = (DWORD)(per * 2);
    h1.lpData = (LPSTR)b1.data(); h1.dwBufferLength = (DWORD)(per * 2);
    waveInPrepareHeader(h, &h0, sizeof h0);
    waveInPrepareHeader(h, &h1, sizeof h1);
    waveInAddBuffer(h, &h0, sizeof h0);
    waveInAddBuffer(h, &h1, sizeof h1);
    waveInStart(h);
    DWORD t0 = GetTickCount();
    uint64_t bytes = 0; float peak = 0;
    int done = 0;
    while (GetTickCount() - t0 < (DWORD)secs * 1000) {
        Sleep(50);
        for (WAVEHDR* wh : {&h0, &h1}) {
            if (wh->dwFlags & WHDR_DONE) {
                size_t ns = wh->dwBytesRecorded / 2;
                short* p = (short*)wh->lpData;
                for (size_t k = 0; k < ns; ++k) {
                    float v = p[k] / 32768.f, a = v < 0 ? -v : v;
                    if (a > peak) peak = a;
                }
                bytes += wh->dwBytesRecorded; ++done;
                // Re-arm only if time remains (keeps the stream alive).
                if (GetTickCount() - t0 < (DWORD)secs * 1000) {
                    wh->dwFlags = 0; wh->dwBytesRecorded = 0;
                    waveInPrepareHeader(h, wh, sizeof *wh);
                    waveInAddBuffer(h, wh, sizeof *wh);
                }
            }
        }
    }
    waveInStop(h);
    waveInReset(h);
    waveInUnprepareHeader(h, &h0, sizeof h0);
    waveInUnprepareHeader(h, &h1, sizeof h1);
    waveInClose(h);
    printf("cable bytes=%llu buffers=%d peak=%.4f %s\n", (unsigned long long)bytes, done, peak,
        bytes > 0 ? "(STREAMING)" : "(NO DATA)");
    return bytes > 0 ? 0 : 3;
}
