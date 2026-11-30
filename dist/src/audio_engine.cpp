#include "gtx/audio_engine.h"
#include <algorithm>
#include <cmath>

namespace gtx {

StudioPreset studioPresetFor(const std::string& name) {
    if (name == "default") return {2.0, 2.5, 2.0, 3.0};
    if (name == "bright")  return {0.0, 4.0, 5.0, 3.0};
    if (name == "full")    return {4.5, 2.0, 1.5, 5.0};
    if (name == "warm")    return {4.0, -1.0, -2.0, 4.0};
    return {0, 0, 0, 1.0};
}

static constexpr double PI = 3.14159265358979323846;

void Biquad::setLowpass(double freq, double sr, double q) {
    double w = 2 * PI * freq / sr, c = std::cos(w), s = std::sin(w), a = s / (2 * q);
    double b0_= (1-c)/2, b1_= 1-c, b2_= (1-c)/2, a0_= 1+a, a1_= -2*c, a2_= 1-a;
    b0=b0_/a0_; b1=b1_/a0_; b2=b2_/a0_; a1=a1_/a0_; a2=a2_/a0_;
}
void Biquad::setHighpass(double freq, double sr, double q) {
    double w = 2 * PI * freq / sr, c = std::cos(w), s = std::sin(w), a = s / (2 * q);
    double b0_= (1+c)/2, b1_= -(1+c), b2_= (1+c)/2, a0_= 1+a, a1_= -2*c, a2_= 1-a;
    b0=b0_/a0_; b1=b1_/a0_; b2=b2_/a0_; a1=a1_/a0_; a2=a2_/a0_;
}
void Biquad::setBandpass(double f0, double sr, double q) {
    double w = 2 * PI * f0 / sr, c = std::cos(w), s = std::sin(w), a = s / (2 * q);
    double b0_= s/2, b1_= 0, b2_= -s/2, a0_= 1+a, a1_= -2*c, a2_= 1-a;
    b0=b0_/a0_; b1=b1_/a0_; b2=b2_/a0_; a1=a1_/a0_; a2=a2_/a0_;
}
float Biquad::process(float x) {
    double y = b0*x + b1*x1 + b2*x2 - a1*y1 - a2*y2;
    x2=x1; x1=x; y2=y1; y1=y;
    return (float)y;
}

AudioProcessor::AudioProcessor(const AudioConfig& cfg) { configure(cfg); }

void AudioProcessor::configure(const AudioConfig& cfg) {
    // Skip no-op reconfigures: the UI calls this every frame, and wiping
    // tail_/gateEnv_ each time would stop the echo tail and noise gate
    // from ever building up adaptive state.
    if (cfg.noiseStrength == cfg_.noiseStrength && cfg.echoRemoval == cfg_.echoRemoval &&
            cfg.studioVoice == cfg_.studioVoice && cfg.sampleRate == cfg_.sampleRate &&
            !tail_.empty())
        return;
    cfg_ = cfg;
    double sr = (double)std::max(8000, cfg_.sampleRate);
    hpRumble_.setHighpass(80, sr);
    lowBass_.setLowpass(250, sr);
    bandPresence_.setBandpass(3000, sr, 0.8);
    highAir_.setHighpass(8000, sr);
    hpRumble_.reset(); lowBass_.reset(); bandPresence_.reset(); highAir_.reset();
    tail_.assign((size_t)(sr * 0.15), 0.f);
    gateEnv_ = 0.f;
}

float AudioProcessor::applyStudio(float x) {
    StudioPreset p = studioPresetFor(cfg_.studioVoice);
    float y = x;
    if (p.bassDb != 0) {
        float low = lowBass_.process(y);
        y += low * (float)(std::pow(10.0, p.bassDb / 20.0) - 1.0) * 0.6f;
    }
    if (p.presenceDb != 0) {
        float band = bandPresence_.process(y);
        y += band * (float)(std::pow(10.0, p.presenceDb / 20.0) - 1.0) * 0.8f;
    }
    if (p.airDb != 0) {
        float high = highAir_.process(y);
        y += high * (float)(std::pow(10.0, p.airDb / 20.0) - 1.0) * 0.5f + 0.08f * std::tanh(high * 2.f);
    }
    if (p.comp > 1.0) {
        float thresh = 0.4f, over = std::max(std::fabs(y) - thresh, 0.f);
        y -= (y >= 0 ? 1.f : -1.f) * over * (float)(1 - 1 / p.comp) * 0.7f;
    }
    return std::clamp(y, -1.f, 1.f);
}

std::vector<float> AudioProcessor::process(const float* frame, size_t n) {
    std::vector<float> out(n);
    float wet = std::clamp(cfg_.noiseStrength, 0.f, 1.f);
    for (size_t i = 0; i < n; ++i) {
        float x = std::clamp(frame[i], -1.f, 1.f);
        // 1. Noise removal: rumble highpass + speech gate (keyboard/pet chops).
        float clean = hpRumble_.process(x);
        gateEnv_ = gateEnv_ * 0.995f + std::fabs(x) * 0.005f;
        float gate = gateEnv_ > 0.015f ? 1.f : 0.35f; // silence -> push down
        float y = (1 - wet) * x + wet * clean * gate;
        // 2. Echo suppression: subtract decaying tail estimate. Circular
        // indexing so chunks longer than the 0.15s tail (CLI uses 5s)
        // still get suppression across the whole buffer.
        if (cfg_.echoRemoval && !tail_.empty()) {
            float& t = tail_[i % tail_.size()];
            y -= t * 0.5f;
            t = t * 0.92f + std::fabs(y) * 0.08f;
        }
        // 3. Studio Voice.
        if (cfg_.studioVoice != "off") y = applyStudio(y);
        out[i] = std::clamp(y, -1.f, 1.f);
    }
    return out;
}

} // namespace gtx
