#pragma once
// GTX-safe audio chain: Noise Removal + Echo Removal + Studio Voice.
// Pure C++17, no FFT lib: time-domain highpass gate + tail attenuator +
// biquad EQ presets + compressor. ONNX/RNNoise can replace process() later.
#include <cstdint>
#include <string>
#include <vector>

namespace gtx {

struct StudioPreset { double bassDb = 0, presenceDb = 0, airDb = 0, comp = 1.0; };
StudioPreset studioPresetFor(const std::string& name);

struct AudioConfig {
    float noiseStrength = 0.7f;   // 0..1 like Broadcast slider
    bool echoRemoval = true;
    std::string studioVoice = "off"; // off/default/bright/full/warm
    int sampleRate = 48000;
};

class Biquad {
public:
    Biquad() = default;
    void setLowpass(double freq, double sr, double q = 0.707);
    void setHighpass(double freq, double sr, double q = 0.707);
    void setBandpass(double f0, double sr, double q = 1.0);
    float process(float x);
    void reset() { x1 = x2 = y1 = y2 = 0; }
private:
    double b0=1,b1=0,b2=0,a1=0,a2=0;
    double x1=0,x2=0,y1=0,y2=0;
};

class AudioProcessor {
public:
    explicit AudioProcessor(const AudioConfig& cfg = {});
    void configure(const AudioConfig& cfg);
    void setStudioVoice(const std::string& preset) { cfg_.studioVoice = preset; }
    // frame: mono float [-1,1], any length. Returns processed (same size).
    std::vector<float> process(const float* frame, size_t n);
    std::vector<float>& processInPlace(std::vector<float>& io) {
        auto o = process(io.data(), io.size());
        io = std::move(o);
        return io;
    }
private:
    AudioConfig cfg_;
    Biquad hpRumble_, lowBass_, bandPresence_, highAir_;
    std::vector<float> tail_;
    float gateEnv_ = 0.f;
    float applyStudio(float x);
};

} // namespace gtx
