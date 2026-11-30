// GTXBroadcast-cli: File Processor (mirrors Broadcast File Processor).
// Native: .wav (audio) + .bmp (image). MP4 needs ffmpeg (optional,
// absolutely-necessary-only external): we shell to it if present.
#include "gtx/audio_engine.h"
#include "gtx/media_io.h"
#include "gtx/video_engine.h"
#include <cctype>
#include <cstdio>
#include <string>

static std::string arg(const char* k, int argc, char** argv, const std::string& d = "") {
    for (int i = 1; i < argc - 1; ++i)
        if (std::string(argv[i]) == k) return argv[i + 1];
    return d;
}
static bool has(const char* k, int argc, char** argv) {
    for (int i = 1; i < argc; ++i)
        if (std::string(argv[i]) == k) return true;
    return false;
}
static bool ends(const std::string& s, const std::string& e) {
    if (s.size() < e.size()) return false;
    // Case-insensitive so .WAV/.BMP/.MP4 work too.
    for (size_t i = 0; i < e.size(); ++i)
        if (tolower((unsigned char)s[s.size() - e.size() + i]) != tolower((unsigned char)e[i]))
            return false;
    return true;
}
static float argFloat(const char* k, int argc, char** argv, float d) {
    // Never let a typo'd number crash the tool (std::stof throws).
    for (int i = 1; i < argc - 1; ++i)
        if (std::string(argv[i]) == k) {
            try { return std::stof(argv[i + 1]); } catch (...) { return d; }
        }
    return d;
}
static int argInt(const char* k, int argc, char** argv, int d) {
    for (int i = 1; i < argc - 1; ++i)
        if (std::string(argv[i]) == k) {
            try { return std::stoi(argv[i + 1]); } catch (...) { return d; }
        }
    return d;
}

int main(int argc, char** argv) {
    std::string in = arg("--input", argc, argv), out = arg("--output", argc, argv);
    if (in.empty() || out.empty()) {
        printf("Usage: GTXBroadcast-cli --input IN --output OUT [--noise-strength 0.7]\n"
               "  [--studio-voice off|default|bright|full|warm] [--blur N]\n"
               "  [--denoise] [--keylight] [--vignette] [--background-mode off|blur|remove|replace]\n"
               "  [--filter none|warm|cool|vivid|mono|sepia|cinematic|fade]\n"
               "  [--lens none|fisheye|wide|tilt-shift|prism|mirror]\n"
               "  Native formats: .wav (audio) + .bmp (image).\n");
        return 2;
    }
    float ns = argFloat("--noise-strength", argc, argv, 0.7f);
    if (ns < 0.f) ns = 0.f; if (ns > 1.f) ns = 1.f;
    std::string sv = arg("--studio-voice", argc, argv, "off");
    std::string bg = arg("--background-mode", argc, argv, "off");
    int blurN = argInt("--blur", argc, argv, 7);
    if (blurN < 0) blurN = 0;

    if (ends(in, ".wav")) {
        auto w = gtx::loadWavMono(in);
        if (!w.ok) { printf("cannot read %s\n", in.c_str()); return 1; }
        gtx::AudioConfig c; c.noiseStrength = ns; c.studioVoice = sv; c.sampleRate = w.sampleRate;
        gtx::AudioProcessor ap(c);
        size_t chunk = (size_t)w.sampleRate * 5, pos = 0;
        while (pos < w.samples.size()) {
            size_t n = std::min(chunk, w.samples.size() - pos);
            auto o = ap.process(w.samples.data() + pos, n);
            for (size_t i = 0; i < n; ++i) w.samples[pos + i] = o[i];
            pos += n;
        }
        if (!gtx::saveWavMono(out, w.samples.data(), w.samples.size(), w.sampleRate)) { printf("write failed\n"); return 1; }
        printf("audio done -> %s\n", out.c_str());
        return 0;
    }
    if (ends(in, ".bmp")) {
        gtx::Image img = gtx::loadBmp(in);
        if (img.empty()) { printf("cannot read %s\n", in.c_str()); return 1; }
        gtx::VideoConfig c;
        c.width = img.w; c.height = img.h;
        c.backgroundMode = bg; c.blurRadius = blurN;
        c.denoise = has("--denoise", argc, argv);
        c.keyLight = has("--keylight", argc, argv);
        c.vignette = has("--vignette", argc, argv);
        c.colorFilter = arg("--filter", argc, argv, "none");
        c.lens = arg("--lens", argc, argv, "none");
        gtx::VideoProcessor vp(c);
        gtx::Image o = vp.process(img);
        if (!gtx::saveBmp(out, o)) { printf("write failed\n"); return 1; }
        printf("image done -> %s\n", out.c_str());
        return 0;
    }
    // Optional MP4 bridge: requires ffmpeg on PATH (standard, GTX-safe).
    if (ends(in, ".mp4") || ends(in, ".mov") || ends(in, ".mkv")) {
        // No video demuxer here: say so instead of printing a pipe example
        // that this CLI cannot read (it has no stdin input path).
        printf("%s: video files are not read by this native CLI.\n"
               "Native formats: .wav (audio) and .bmp (image), zero deps.\n"
               "Video: python -m gtx_broadcast.file_processor --input IN --output OUT\n",
               in.c_str());
        return 3;
    }
    printf("unsupported extension (use .wav/.bmp natively)\n");
    return 2;
}
