// Person segmentation + face detection through ONNX Runtime (Win32 only).
//
// ONNX Runtime is loaded from the exe folder at run time: the app keeps
// building with MinGW and no link-time dependency, and a machine without the
// runtime simply keeps the procedural mask. Models live next to the runtime:
//   models/person.onnx  MediaPipe selfie segmentation (256x144, Apache-2.0)
//   models/face.onnx    MediaPipe BlazeFace short range (128x128, Apache-2.0)
#include "gtx/ai_vision.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace gtx {
namespace {

constexpr float kNmsIou = 0.30f;      // overlap above this = the same face
constexpr float kCenterBias = 0.45f;  // discount for faces away from the middle
constexpr float kStickyIou = 0.35f;   // overlap that means "still the same face"
constexpr float kStickyBonus = 1.25f; // prefer keeping the face we had

float boxIou(const AiVision::FaceCand& a, const AiVision::FaceCand& b) {
    float ax0 = a.cx - a.w * 0.5f, ax1 = a.cx + a.w * 0.5f;
    float ay0 = a.cy - a.h * 0.5f, ay1 = a.cy + a.h * 0.5f;
    float bx0 = b.cx - b.w * 0.5f, bx1 = b.cx + b.w * 0.5f;
    float by0 = b.cy - b.h * 0.5f, by1 = b.cy + b.h * 0.5f;
    float iw = std::min(ax1, bx1) - std::max(ax0, bx0);
    float ih = std::min(ay1, by1) - std::max(ay0, by0);
    if (iw <= 0.f || ih <= 0.f) return 0.f;
    float inter = iw * ih;
    float uni = a.w * a.h + b.w * b.h - inter;
    return uni > 0.f ? inter / uni : 0.f;
}

} // namespace

bool AiVision::pickFace(std::vector<FaceCand>& cands, const FaceCand* prev, FaceCand& out) {
    // 1. Non-maximum suppression. Without it the "best" hit could jump between
    //    anchors of two different faces from one refresh to the next, which is
    //    exactly the flip the tracker showed in multi-face scenes.
    std::sort(cands.begin(), cands.end(),
        [](const FaceCand& a, const FaceCand& b) { return a.score > b.score; });
    std::vector<FaceCand> kept;
    kept.reserve(cands.size());
    for (const FaceCand& c : cands) {
        bool dup = false;
        for (const FaceCand& k : kept)
            if (boxIou(c, k) > kNmsIou) { dup = true; break; }
        if (!dup) kept.push_back(c);
    }
    if (kept.empty()) { cands.clear(); return false; }
    // 2. Largest central face. Area scaled down by distance from the middle:
    //    a background face has to be much bigger than the central one to win,
    //    while a large face at the edge still beats a small central one.
    auto weight = [](const FaceCand& f, float stick) {
        float dx = f.cx - 0.5f, dy = f.cy - 0.5f;
        float d = std::sqrt(dx * dx + dy * dy) / 0.70710678f; // 0 centre, 1 corner
        return f.w * f.h * (1.f - kCenterBias * std::min(1.f, d)) * stick;
    };
    // The stickiness bonus goes to at most one box: the one that best matches
    // the tracked face. Giving it to every box that merely overlaps would let
    // a slightly bigger neighbour inherit it and take the frame instead.
    int stickIdx = -1;
    float stickIou = kStickyIou;
    if (prev && prev->w > 0) {
        for (int i = 0; i < (int)kept.size(); ++i) {
            float iou = boxIou(kept[i], *prev);
            if (iou > stickIou) { stickIou = iou; stickIdx = i; }
        }
    }
    const FaceCand* best = &kept[0];
    float bestWeight = -1.f;
    for (int i = 0; i < (int)kept.size(); ++i) {
        float wgt = weight(kept[i], i == stickIdx ? kStickyBonus : 1.f);
        if (wgt > bestWeight) { bestWeight = wgt; best = &kept[i]; }
    }
    out = *best;
    cands = kept; // one box per face for diagnostics/tests
    return true;
}

} // namespace gtx

#ifdef _WIN32

#ifndef _stdcall
#define _stdcall __stdcall // MinGW spelling of the MSVC calling convention
#endif
#include "onnxruntime_c_api.h"
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstring>

namespace gtx {
namespace {

constexpr int kFaceSide = 128;   // BlazeFace input
constexpr int kFaceEvery = 3;    // run the detector every third processed frame
constexpr float kFaceMin = 0.6f; // detector confidence floor
// Segmentation cadence: the mask is refreshed every other processed frame and
// the frame in between reuses it. A person mask changes slowly, and the saved
// inference is the single biggest CPU item in the blur/replace path. Build with
// -DGTX_MASK_EVERY=1 to get the old every-frame cadence back for A/B runs.
#ifndef GTX_MASK_EVERY
#define GTX_MASK_EVERY 2
#endif
constexpr int kMaskEvery = GTX_MASK_EVERY;
// Blend weight per refresh. It was 0.55 at one refresh per frame; at half the
// cadence 0.65 keeps the mask settling about as quickly in wall-clock terms
// (roughly 100 ms to follow a step) without letting edges crawl.
constexpr float kMaskBlend = 0.65f;

inline float sigmoidf(float x) { return 1.f / (1.f + std::exp(-x)); }

// Bilinear sample of a packed RGB frame; clamps at the edges.
inline void sampleRgb(const uint8_t* rgb, int w, int h, float fx, float fy, float* out) {
    fx = std::clamp(fx, 0.f, (float)(w - 1));
    fy = std::clamp(fy, 0.f, (float)(h - 1));
    int x0 = (int)fx, y0 = (int)fy;
    int x1 = std::min(x0 + 1, w - 1), y1 = std::min(y0 + 1, h - 1);
    float ax = fx - x0, ay = fy - y0;
    for (int c = 0; c < 3; ++c) {
        float v00 = rgb[((size_t)y0 * w + x0) * 3 + c];
        float v10 = rgb[((size_t)y0 * w + x1) * 3 + c];
        float v01 = rgb[((size_t)y1 * w + x0) * 3 + c];
        float v11 = rgb[((size_t)y1 * w + x1) * 3 + c];
        out[c] = (v00 * (1 - ax) + v10 * ax) * (1 - ay) + (v01 * (1 - ax) + v11 * ax) * ay;
    }
}

// BlazeFace SSD anchors: strides 8,16,16,16 (two boxes per 16x16 cell, six per
// 8x8 cell = 896), anchor centres in [0,1] of the letterboxed input.
void buildAnchors(std::vector<float>& ax, std::vector<float>& ay) {
    const int strides[4] = {8, 16, 16, 16};
    ax.clear(); ay.clear();
    ax.reserve(896); ay.reserve(896);
    for (size_t idx = 0; idx < 4;) {
        size_t last = idx;
        while (last < 4 && strides[last] == strides[idx]) ++last;
        int repeats = 2 * (int)(last - idx);
        int cells = kFaceSide / strides[idx];
        for (int y = 0; y < cells; ++y)
            for (int x = 0; x < cells; ++x)
                for (int r = 0; r < repeats; ++r) {
                    ax.push_back((x + 0.5f) / cells);
                    ay.push_back((y + 0.5f) / cells);
                }
        idx = last;
    }
}

} // namespace

struct AiVision::State {
    HMODULE dll = nullptr;
    const OrtApi* api = nullptr;
    OrtEnv* env = nullptr;
    OrtMemoryInfo* mi = nullptr;
    OrtSession* seg = nullptr;
    OrtSession* face = nullptr;
    OrtValue* segIn = nullptr;
    OrtValue* faceIn = nullptr;
    std::vector<float> segBuf;  // 3 * 144 * 256
    std::vector<float> faceBuf; // 128 * 128 * 3
    std::vector<float> mask;    // 144 * 256
    bool haveMask = false;
    std::vector<float> ax, ay;
    std::vector<FaceCand> cands; // threshold-passing hits, then survivors
    float fcx = 0.5f, fcy = 0.45f, fsz = 0.22f;
    int misses = 99, tick = 0, segTick = 0;
};

const std::vector<AiVision::FaceCand>& AiVision::faceCandidates() const {
    static const std::vector<FaceCand> none;
    return st_ ? st_->cands : none;
}

namespace {

bool statusOk(const OrtApi* api, OrtStatus* st, std::wstring& err) {
    if (!st) return true;
    const char* msg = api->GetErrorMessage(st);
    err = msg ? std::wstring(msg, msg + strlen(msg)) : L"unknown error";
    api->ReleaseStatus(st);
    return false;
}

bool makeSession(const OrtApi* api, OrtEnv* env, const std::wstring& path, int threads,
                 const std::wstring& label, OrtSession** out, std::wstring& err) {
    OrtSessionOptions* so = nullptr;
    if (!statusOk(api, api->CreateSessionOptions(&so), err)) return false;
    api->SetIntraOpNumThreads(so, threads);
    api->SetSessionGraphOptimizationLevel(so, ORT_ENABLE_ALL);
    OrtStatus* st = api->CreateSession(env, path.c_str(), so, out);
    api->ReleaseSessionOptions(so);
    if (!statusOk(api, st, err)) { err = label + L": " + err; return false; }
    return true;
}

} // namespace

AiVision::AiVision() = default;

AiVision::~AiVision() {
    if (!st_) return;
    const OrtApi* api = st_->api;
    if (st_->segIn) api->ReleaseValue(st_->segIn);
    if (st_->faceIn) api->ReleaseValue(st_->faceIn);
    if (st_->seg) api->ReleaseSession(st_->seg);
    if (st_->face) api->ReleaseSession(st_->face);
    if (st_->mi) api->ReleaseMemoryInfo(st_->mi);
    if (st_->env) api->ReleaseEnv(st_->env);
    if (st_->dll) FreeLibrary(st_->dll);
    delete st_;
}

bool AiVision::load(const std::wstring& dirIn) {
    if (st_) return ready();
    std::wstring dir = dirIn;
    while (!dir.empty() && (dir.back() == L'\\' || dir.back() == L'/')) dir.pop_back();
    State* s = new State();
    st_ = s;
    s->dll = LoadLibraryW((dir + L"\\onnxruntime.dll").c_str());
    if (!s->dll) {
        note_ = L"person segmentation off: onnxruntime.dll not next to the exe";
        return false;
    }
    typedef const OrtApiBase* (ORT_API_CALL * BaseFn)(void);
    BaseFn base = (BaseFn)GetProcAddress(s->dll, "OrtGetApiBase");
    const OrtApiBase* apiBase = base ? base() : nullptr;
    s->api = apiBase ? apiBase->GetApi(ORT_API_VERSION) : nullptr;
    if (!s->api) {
        note_ = L"person segmentation off: onnxruntime.dll has no C API";
        return false;
    }
    const OrtApi* api = s->api;
    std::wstring err;
    if (!statusOk(api, api->CreateEnv(ORT_LOGGING_LEVEL_WARNING, "gtxbroadcast", &s->env), err) ||
        !statusOk(api, api->CreateCpuMemoryInfo(OrtArenaAllocator, OrtMemTypeDefault, &s->mi), err)) {
        note_ = L"person segmentation off: ONNX Runtime init failed (" + err + L")";
        return false;
    }
    std::wstring segPath = dir + L"\\models\\person.onnx";
    std::wstring facePath = dir + L"\\models\\face.onnx";
    std::wstring segErr, faceErr;
    if (!makeSession(api, s->env, segPath, 4, L"models\\person.onnx", &s->seg, segErr))
        segErr = L"person model: " + segErr;
    if (!makeSession(api, s->env, facePath, 2, L"models\\face.onnx", &s->face, faceErr))
        faceErr = L"face model: " + faceErr;

    if (s->seg) {
        const int64_t shape[4] = {1, 3, kMaskH, kMaskW};
        s->segBuf.assign((size_t)3 * kMaskH * kMaskW, 0.f);
        if (!statusOk(api, api->CreateTensorWithDataAsOrtValue(s->mi, s->segBuf.data(),
                s->segBuf.size() * sizeof(float), shape, 4, ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT,
                &s->segIn), err)) {
            api->ReleaseSession(s->seg);
            s->seg = nullptr;
        }
    }
    if (s->face) {
        const int64_t shape[4] = {1, kFaceSide, kFaceSide, 3};
        s->faceBuf.assign((size_t)kFaceSide * kFaceSide * 3, 0.f);
        if (!statusOk(api, api->CreateTensorWithDataAsOrtValue(s->mi, s->faceBuf.data(),
                s->faceBuf.size() * sizeof(float), shape, 4, ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT,
                &s->faceIn), err)) {
            api->ReleaseSession(s->face);
            s->face = nullptr;
        }
    }
    if (s->face) buildAnchors(s->ax, s->ay);

    if (s->seg && s->face) note_ = L"person segmentation + face tracking: models loaded";
    else if (s->seg) note_ = L"person segmentation: models loaded, face model missing (" + faceErr + L")";
    else if (s->face) note_ = L"face tracking: models loaded, person model missing (" + segErr + L")";
    else note_ = L"person segmentation off: " + (segErr.empty() ? faceErr : segErr);
    return s->seg != nullptr;
}

bool AiVision::ready() const { return st_ && st_->seg; }
bool AiVision::faceReady() const { return st_ && st_->face; }

const std::vector<float>& AiVision::mask() const {
    static const std::vector<float> empty;
    return st_ ? st_->mask : empty;
}

void AiVision::reset() {
    if (!st_) return;
    st_->haveMask = false;
    st_->misses = 99;
    st_->tick = 0;
    st_->segTick = 0;
    st_->fcx = 0.5f; st_->fcy = 0.45f; st_->fsz = 0.22f;
}

bool AiVision::segment(const uint8_t* rgb, int w, int h) {
    if (!st_ || !st_->seg || !rgb || w <= 0 || h <= 0) return false;
    State* s = st_;
    // Frames in between refreshes keep the previous mask: returning true (not
    // false) keeps the caller painting it instead of dropping to the ellipse.
    if (s->segTick++ % kMaskEvery != 0 && s->haveMask) return true;
    const OrtApi* api = s->api;
    // Frame -> 256x144 NCHW RGB, 0..1 (the model's own preprocessing).
    float* r = s->segBuf.data();
    float* g = r + (size_t)kMaskW * kMaskH;
    float* b = g + (size_t)kMaskW * kMaskH;
    for (int y = 0; y < kMaskH; ++y) {
        float fy = (y + 0.5f) * h / kMaskH - 0.5f;
        for (int x = 0; x < kMaskW; ++x) {
            float c[3];
            sampleRgb(rgb, w, h, (x + 0.5f) * w / kMaskW - 0.5f, fy, c);
            size_t p = (size_t)y * kMaskW + x;
            r[p] = c[0] / 255.f; g[p] = c[1] / 255.f; b[p] = c[2] / 255.f;
        }
    }
    const char* inN[] = {"pixel_values"};
    const char* outN[] = {"alphas"};
    OrtValue* out = nullptr;
    OrtStatus* st = api->Run(s->seg, nullptr, inN, (const OrtValue* const*)&s->segIn, 1,
        outN, 1, &out);
    if (st) { api->ReleaseStatus(st); return false; }
    float* m = nullptr;
    OrtStatus* gd = api->GetTensorMutableData(out, (void**)&m);
    if (gd) { api->ReleaseStatus(gd); api->ReleaseValue(out); return false; }
    const size_t n = (size_t)kMaskW * kMaskH;
    if (!s->haveMask || s->mask.size() != n) {
        s->mask.assign(m, m + n);
        s->haveMask = true;
    } else {
        // Blend new into previous: kills the per-refresh edge crawl without
        // letting a fast-moving hand leave a trail for more than a frame or two.
        for (size_t i = 0; i < n; ++i) s->mask[i] += (m[i] - s->mask[i]) * kMaskBlend;
    }
    api->ReleaseValue(out);
    return true;
}

bool AiVision::face(const uint8_t* rgb, int w, int h, float& cx, float& cy, float& size) {
    if (!st_ || !st_->face || !rgb || w <= 0 || h <= 0) return false;
    State* s = st_;
    if (s->tick++ % kFaceEvery != 0) {
        if (s->misses > 6) return false;
        cx = s->fcx; cy = s->fcy; size = s->fsz;
        return true;
    }
    // Letterbox (keep aspect, zero border) into 128x128 RGB in [-1,1].
    float sc = (float)kFaceSide / std::max(w, h);
    float dw = (kFaceSide - w * sc) * 0.5f, dh = (kFaceSide - h * sc) * 0.5f;
    float* buf = s->faceBuf.data();
    for (int y = 0; y < kFaceSide; ++y) {
        for (int x = 0; x < kFaceSide; ++x) {
            float sx = (x + 0.5f - dw) / sc, sy = (y + 0.5f - dh) / sc;
            float* p = &buf[((size_t)y * kFaceSide + x) * 3];
            if (sx < 0 || sy < 0 || sx >= w || sy >= h) { p[0] = p[1] = p[2] = -1.f; continue; }
            float c[3];
            sampleRgb(rgb, w, h, sx - 0.5f, sy - 0.5f, c);
            p[0] = c[0] / 127.5f - 1.f; p[1] = c[1] / 127.5f - 1.f; p[2] = c[2] / 127.5f - 1.f;
        }
    }
    const OrtApi* api = s->api;
    const char* inN[] = {"input"};
    const char* outN[] = {"regressors", "classificators"};
    OrtValue* out[2] = {nullptr, nullptr};
    OrtStatus* st = api->Run(s->face, nullptr, inN, (const OrtValue* const*)&s->faceIn, 1,
        outN, 2, out);
    if (st) { api->ReleaseStatus(st); ++s->misses; return false; }
    float* reg = nullptr;
    float* cls = nullptr;
    bool ok = !api->GetTensorMutableData(out[0], (void**)&reg) &&
              !api->GetTensorMutableData(out[1], (void**)&cls);
    // Collect every hit above the floor, back-projected from the letterboxed
    // 128px input into frame fractions. BlazeFace's SSD regressors store the
    // box around the anchor as fractions of that input (0..2 offset, 0..2 size).
    s->cands.clear();
    if (ok) {
        for (int i = 0; i < (int)s->ax.size(); ++i) {
            float score = sigmoidf(cls[i]);
            if (score < kFaceMin) continue;
            const float* rr = &reg[i * 16];
            float px = (s->ax[i] + rr[0] / kFaceSide) * kFaceSide - dw;
            float py = (s->ay[i] + rr[1] / kFaceSide) * kFaceSide - dh;
            FaceCand c;
            c.cx = px / sc / w;
            c.cy = py / sc / h;
            c.w = rr[2] / sc / w;
            c.h = rr[3] / sc / h; // SSD regressor order is x, y, w, h (rr[4..] are keypoints)
            c.score = score;
            if (c.w > 0.f && c.h > 0.f) s->cands.push_back(c);
        }
    }
    api->ReleaseValue(out[0]);
    api->ReleaseValue(out[1]);
    // Suppress duplicates, then take the largest central face. The stickiness
    // bias only applies while actively tracking: after a long miss the next
    // face found should win on its own merit.
    FaceCand prev{ s->fcx, s->fcy, s->fsz, s->fsz * (float)w / (float)h, 1.f };
    FaceCand pick;
    bool have = pickFace(s->cands, s->misses == 0 ? &prev : nullptr, pick);
    if (!have) {
        ++s->misses;
        if (s->misses > 6) return false; // ~2 s without a face: release the frame
        cx = s->fcx; cy = s->fcy; size = s->fsz;
        return true;
    }
    float fcx = pick.cx, fcy = pick.cy, fsz = pick.w;
    if (s->misses > 6) { s->fcx = fcx; s->fcy = fcy; s->fsz = fsz; } // reacquire at once
    else {
        s->fcx += (fcx - s->fcx) * 0.45f;
        s->fcy += (fcy - s->fcy) * 0.45f;
        s->fsz += (fsz - s->fsz) * 0.35f;
    }
    s->misses = 0;
    cx = s->fcx; cy = s->fcy; size = s->fsz;
    return true;
}

} // namespace gtx

#else // !_WIN32: the CLI smoke test and Linux builds keep the procedural path.

namespace gtx {
struct AiVision::State {};
AiVision::AiVision() = default;
AiVision::~AiVision() = default;
bool AiVision::load(const std::wstring&) { return false; }
bool AiVision::ready() const { return false; }
bool AiVision::faceReady() const { return false; }
const std::vector<float>& AiVision::mask() const { static const std::vector<float> e; return e; }
void AiVision::reset() {}
bool AiVision::segment(const uint8_t*, int, int) { return false; }
bool AiVision::face(const uint8_t*, int, int, float&, float&, float&) { return false; }
const std::vector<AiVision::FaceCand>& AiVision::faceCandidates() const {
    static const std::vector<FaceCand> none;
    return none;
}
} // namespace gtx

#endif
