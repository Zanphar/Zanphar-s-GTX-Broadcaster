#pragma once
// Minimal WAV (PCM16 mono/stereo) + BMP (24-bit) readers/writers.
// Hand-rolled so the C++ app builds with zero third-party libs.
#include <cstdint>
#include <string>
#include <vector>

namespace gtx {

struct WavData {
    std::vector<float> samples; // mono mix, [-1,1]
    int sampleRate = 48000;
    bool ok = false;
};

WavData loadWavMono(const std::string& path);
bool saveWavMono(const std::string& path, const float* s, size_t n, int sr);

} // namespace gtx
