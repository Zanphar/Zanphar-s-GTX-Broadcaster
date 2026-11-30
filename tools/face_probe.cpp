// Runs the real face detector on one image (binary PPM) and prints every
// surviving face box plus the one the tracker would frame, so a scene with two
// people can be checked without a camera. With an output path it draws the
// chosen box in red and the other survivors in green.
// Usage: face_probe <models-dir> <in.ppm> [out.ppm]
#define UNICODE
#define _UNICODE
#include "gtx/ai_vision.h"
#include <windows.h>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <vector>

static bool readPpm(const char* path, std::vector<uint8_t>& rgb, int& w, int& h) {
    FILE* f = fopen(path, "rb");
    if (!f) return false;
    char magic[3] = {0};
    auto skip = [&]() {
        int c;
        while ((c = fgetc(f)) != EOF) {
            if (c == '#') { while ((c = fgetc(f)) != EOF && c != '\n') {} }
            else if (!isspace(c)) { ungetc(c, f); break; }
        }
    };
    int maxv = 0;
    bool ok = fscanf(f, "%2s", magic) == 1 && !strcmp(magic, "P6");
    if (ok) { skip(); ok = fscanf(f, "%d", &w) == 1; }
    if (ok) { skip(); ok = fscanf(f, "%d", &h) == 1; }
    if (ok) { skip(); ok = fscanf(f, "%d", &maxv) == 1 && maxv == 255; }
    if (ok) fgetc(f); // the single whitespace before the pixel block
    if (ok) {
        rgb.resize((size_t)w * h * 3);
        ok = fread(rgb.data(), 1, rgb.size(), f) == rgb.size();
    }
    fclose(f);
    return ok;
}

static bool writePpm(const char* path, const std::vector<uint8_t>& rgb, int w, int h) {
    FILE* f = fopen(path, "wb");
    if (!f) return false;
    fprintf(f, "P6\n%d %d\n255\n", w, h);
    size_t n = fwrite(rgb.data(), 1, rgb.size(), f);
    fclose(f);
    return n == rgb.size();
}

static void box(std::vector<uint8_t>& img, int w, int h, float cx, float cy,
                float bw, float bh, uint8_t r, uint8_t g, uint8_t b, int t = 3) {
    int x0 = (int)((cx - bw * 0.5f) * w), x1 = (int)((cx + bw * 0.5f) * w);
    int y0 = (int)((cy - bh * 0.5f) * h), y1 = (int)((cy + bh * 0.5f) * h);
    auto put = [&](int x, int y) {
        if (x < 0 || y < 0 || x >= w || y >= h) return;
        uint8_t* p = &img[((size_t)y * w + x) * 3];
        p[0] = r; p[1] = g; p[2] = b;
    };
    for (int k = 0; k < t; ++k) {
        for (int x = x0; x <= x1; ++x) { put(x, y0 + k); put(x, y1 - k); }
        for (int y = y0; y <= y1; ++y) { put(x0 + k, y); put(x1 - k, y); }
    }
}

int main(int argc, char** argv) {
    if (argc < 3) {
        printf("usage: face_probe <models-dir> <in.ppm> [out.ppm]\n");
        return 2;
    }
    std::vector<uint8_t> rgb;
    int w = 0, h = 0;
    if (!readPpm(argv[2], rgb, w, h)) { printf("cannot read %s\n", argv[2]); return 2; }
    wchar_t dir[MAX_PATH];
    MultiByteToWideChar(CP_UTF8, 0, argv[1], -1, dir, MAX_PATH);

    gtx::AiVision ai;
    ai.load(dir);
    printf("models: seg=%d face=%d  %ls\n", (int)ai.ready(), (int)ai.faceReady(), ai.note().c_str());
    if (!ai.faceReady()) return 3;

    // The detector runs every third call; the first call reacquires at once.
    float cx = 0, cy = 0, sz = 0;
    bool hit = false;
    for (int i = 0; i < 3; ++i) hit = ai.face(rgb.data(), w, h, cx, cy, sz);
    const auto& cands = ai.faceCandidates();
    printf("image %dx%d  hit=%d  picked cx=%.3f cy=%.3f w=%.3f\n", w, h, (int)hit, cx, cy, sz);
    printf("faces after suppression: %d\n", (int)cands.size());
    for (const auto& c : cands)
        printf("  cx=%.3f cy=%.3f w=%.3f h=%.3f score=%.3f%s\n", c.cx, c.cy, c.w, c.h, c.score,
               (c.cx == cx) ? "  <- framed" : "");

    if (argc > 3) {
        for (const auto& c : cands)
            if (c.cx != cx) box(rgb, w, h, c.cx, c.cy, c.w, c.h, 40, 220, 40);
        box(rgb, w, h, cx, cy, sz, sz * (float)w / (float)h, 240, 40, 40, 4);
        if (writePpm(argv[3], rgb, w, h)) printf("wrote %s\n", argv[3]);
        else printf("write failed\n");
    }
    return hit ? 0 : 4;
}
