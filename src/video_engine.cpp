#include "gtx/video_engine.h"
#include <algorithm>
#include <cmath>

namespace gtx {

VideoProcessor::VideoProcessor(const VideoConfig& cfg) : cfg_(cfg) {}

Image resizeBilinear(const Image& in, int w, int h) {
    Image o;
    // Validate BEFORE allocating: negative/huge dims must not size a vector.
    if (in.empty() || w <= 0 || h <= 0 || w > 8192 || h > 8192) return o;
    o.w = w; o.h = h; o.px.resize((size_t)w * h * 3);
    for (int y = 0; y < h; ++y) {
        float sy = (y + .5f) * in.h / h - .5f;
        int y0 = std::clamp((int)std::floor(sy), 0, in.h - 1);
        int y1 = std::clamp(y0 + 1, 0, in.h - 1);
        float fy = std::clamp(sy - y0, 0.f, 1.f);
        for (int x = 0; x < w; ++x) {
            float sx = (x + .5f) * in.w / w - .5f;
            int x0 = std::clamp((int)std::floor(sx), 0, in.w - 1);
            int x1 = std::clamp(x0 + 1, 0, in.w - 1);
            float fx = std::clamp(sx - x0, 0.f, 1.f);
            for (int c = 0; c < 3; ++c) {
                float a = in.at(x0, y0)[c], b = in.at(x1, y0)[c];
                float cc = in.at(x0, y1)[c], d = in.at(x1, y1)[c];
                o.at(x, y)[c] = (uint8_t)std::clamp(
                    (a*(1-fx)+b*fx)*(1-fy) + (cc*(1-fx)+d*fx)*fy, 0.f, 255.f);
            }
        }
    }
    return o;
}

Image boxBlur(const Image& in, int radius) {
    if (radius <= 0 || in.empty()) return in;
    radius = std::min(radius, 64); // CLI passes user input; cap the cost
    Image o = in;
    // separable box blur, GTX/CPU-safe
    std::vector<uint8_t> tmp(in.px.size());
    int w = in.w, h = in.h;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            for (int c = 0; c < 3; ++c) {
                int s = 0, n = 0;
                for (int k = -radius; k <= radius; ++k) {
                    int xx = std::clamp(x + k, 0, w - 1);
                    s += in.at(xx, y)[c]; ++n;
                }
                tmp[((size_t)(y * w + x)) * 3 + c] = (uint8_t)(s / n);
            }
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            for (int c = 0; c < 3; ++c) {
                int s = 0, n = 0;
                for (int k = -radius; k <= radius; ++k) {
                    int yy = std::clamp(y + k, 0, h - 1);
                    s += tmp[((size_t)(yy * w + x)) * 3 + c]; ++n;
                }
                o.at(x, y)[c] = (uint8_t)(s / n);
            }
    return o;
}

std::vector<float> VideoProcessor::defaultMask(int w, int h) {
    // Guard API misuse: a mask whose size doesn't match w/h would OOB.
    if (!extMask_.empty() && extW_ > 0 && extH_ > 0 &&
            extMask_.size() == (size_t)extW_ * extH_) {
        // resample external mask nearest
        std::vector<float> m((size_t)w * h);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                int sx = x * extW_ / w, sy = y * extH_ / h;
                m[(size_t)y * w + x] = std::clamp(extMask_[(size_t)sy * extW_ + sx], 0.f, 1.f);
            }
        return m;
    }
    // Center-weighted ellipse fallback (no model needed). It has to hug a
    // seated head-and-shoulders: the old 0.38w x 0.42h ellipse covered almost
    // the whole frame, so blur/remove only ever touched the four corners and
    // looked like it did nothing. The soft band is what keeps the silhouette
    // from getting a hard cut-out edge.
    std::vector<float> m((size_t)w * h);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            float nx = (x - w / 2.f) / (w * 0.30f);
            float ny = (y - h * 0.60f) / (h * 0.55f);
            float d = nx * nx + ny * ny;
            m[(size_t)y * w + x] = std::clamp(1.25f - d, 0.f, 1.f);
        }
    return m;
}

// Background blur at quarter res, then upscale: a blurred backdrop needs no
// detail, and full-res box blur at 720p costs ~250M ops/frame (dropped
// frames). Visually identical smoothness for ~1/16th the cost.
static Image blurFast(const Image& in, int radius) {
    if (radius <= 0 || in.empty()) return in;
    int sw = std::max(1, in.w / 4), sh = std::max(1, in.h / 4);
    Image small = resizeBilinear(in, sw, sh);
    small = boxBlur(small, std::max(1, radius / 4));
    return resizeBilinear(small, in.w, in.h);
}

static void applyColorFilter(Image& frame, const std::string& name, float strength) {
    if (frame.empty() || name == "none" || strength <= 0.f) return;
    float s = std::clamp(strength, 0.f, 1.f);
    for (size_t i = 0; i < frame.px.size(); i += 3) {
        float r = frame.px[i], g = frame.px[i + 1], b = frame.px[i + 2];
        float fr = r, fg = g, fb = b;
        if (name == "warm") { fr = r * 1.08f + 4; fg = g * 1.01f; fb = b * 0.90f; }
        else if (name == "cool") { fr = r * 0.90f; fg = g * 1.00f; fb = b * 1.08f + 4; }
        else if (name == "vivid") {
            float l = (r + g + b) / 3.f;
            fr = l + (r - l) * 1.35f; fg = l + (g - l) * 1.35f; fb = l + (b - l) * 1.35f;
        }
        else if (name == "mono") {
            float l = 0.299f * r + 0.587f * g + 0.114f * b;
            fr = fg = fb = l;
        }
        else if (name == "sepia") {
            fr = 0.393f * r + 0.769f * g + 0.189f * b;
            fg = 0.349f * r + 0.686f * g + 0.168f * b;
            fb = 0.272f * r + 0.534f * g + 0.131f * b;
        }
        else if (name == "cinematic") { // contrast + teal shadows/orange highs
            float cr = (r - 128.f) * 1.12f + 128.f;
            float cg = (g - 128.f) * 1.12f + 128.f;
            float cb = (b - 128.f) * 1.12f + 128.f;
            float hi = std::clamp((r + g + b) / 3.f / 255.f, 0.f, 1.f);
            fr = cr * (1.00f + 0.06f * hi) + 6 * hi - 6 * (1 - hi);
            fg = cg * 0.99f;
            fb = cb * (1.00f - 0.08f * hi) - 6 * (1 - hi) + 2;
        }
        else if (name == "fade") { fr = r * 0.82f + 34; fg = g * 0.82f + 34; fb = b * 0.82f + 34; }
        else return; // unknown preset: leave the frame untouched
        frame.px[i] = (uint8_t)std::clamp(r + (fr - r) * s, 0.f, 255.f);
        frame.px[i + 1] = (uint8_t)std::clamp(g + (fg - g) * s, 0.f, 255.f);
        frame.px[i + 2] = (uint8_t)std::clamp(b + (fb - b) * s, 0.f, 255.f);
    }
}

static void sampleBilinearClamp(const Image& in, float x, float y, uint8_t out[3]) {
    x = std::clamp(x, 0.f, (float)(in.w - 1));
    y = std::clamp(y, 0.f, (float)(in.h - 1));
    int x0 = (int)x, y0 = (int)y;
    int x1 = std::min(x0 + 1, in.w - 1), y1 = std::min(y0 + 1, in.h - 1);
    float fx = x - x0, fy = y - y0;
    const uint8_t* a = in.at(x0, y0), *b = in.at(x1, y0);
    const uint8_t* c = in.at(x0, y1), *d = in.at(x1, y1);
    for (int k = 0; k < 3; ++k)
        out[k] = (uint8_t)std::clamp(
            (a[k] * (1 - fx) + b[k] * fx) * (1 - fy) +
            (c[k] * (1 - fx) + d[k] * fx) * fy, 0.f, 255.f);
}

static void applyLens(Image& frame, const std::string& name, float strength) {
    if (frame.empty() || name == "none" || strength <= 0.f) return;
    float s = std::clamp(strength, 0.f, 1.f);
    int w = frame.w, h = frame.h;
    if (name == "mirror") { // right half = mirrored left, blended by strength
        for (int y = 0; y < h; ++y)
            for (int x = w / 2; x < w; ++x) {
                const uint8_t* src = frame.at(w - 1 - x, y);
                uint8_t* dst = frame.at(x, y);
                for (int c = 0; c < 3; ++c)
                    dst[c] = (uint8_t)(dst[c] * (1 - s) + src[c] * s);
            }
        return;
    }
    if (name == "tilt-shift") { // sharp center band, creamy top/bottom
        Image blur = blurFast(frame, 2 + (int)(10 * s));
        if (blur.empty()) return;
        float cy = h / 2.f, hb = h * 0.18f, ramp = h * 0.15f;
        for (int y = 0; y < h; ++y) {
            float m = std::clamp((std::fabs(y - cy) - hb) / ramp, 0.f, 1.f);
            if (m <= 0.f) continue;
            for (int x = 0; x < w; ++x) {
                uint8_t* d = frame.at(x, y);
                const uint8_t* b = blur.at(x, y);
                for (int c = 0; c < 3; ++c) d[c] = (uint8_t)(d[c] * (1 - m) + b[c] * m);
            }
        }
        return;
    }
    if (name != "fisheye" && name != "wide" && name != "prism") return;
    Image src = frame; // remaps read the original while writing the result
    float cx = w / 2.f, cy = h / 2.f, R = std::min(w, h) / 2.f;
    if (R < 1.f) return;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            float nx = (x - cx) / R, ny = (y - cy) / R;
            float r = std::sqrt(nx * nx + ny * ny);
            uint8_t* dst = frame.at(x, y);
            if (name == "prism") { // radial chromatic aberration
                float d = 0.020f * s * r;
                uint8_t pc[3], rc[3], bc[3];
                sampleBilinearClamp(src, (float)x, (float)y, pc);
                sampleBilinearClamp(src, cx + (x - cx) * (1 - d), cy + (y - cy) * (1 - d), rc);
                sampleBilinearClamp(src, cx + (x - cx) * (1 + d), cy + (y - cy) * (1 + d), bc);
                dst[0] = rc[0]; dst[1] = pc[1]; dst[2] = bc[2];
            } else {
                // fisheye bulges the center (src sampled inward),
                // wide pushes outward (edges clamped, mild by design).
                float k = (name == "fisheye" ? -0.35f : 0.15f) * s * r * r;
                float sx = cx + (x - cx) * (1 + k);
                float sy = cy + (y - cy) * (1 + k);
                sampleBilinearClamp(src, sx, sy, dst);
            }
        }
}

// Alpha-blend one overlay (image mark or text) into the frame at `r`. Both
// overlays go through here, so they honour transparency and opacity the same
// way and cannot drift apart.
void VideoProcessor::drawOverlay(Image& frame, const Image& src, float opacity,
                                 const RectI& r) {
    if (frame.empty() || src.empty() || r.w <= 0 || r.h <= 0) return;
    Image mark = resizeBilinear(src, r.w, r.h);
    if (mark.empty()) return;
    // PNG/GIF transparency: resize the alpha plane alongside (replicated to
    // 3 channels for the bilinear resampler, then read back channel 0).
    std::vector<uint8_t> ma;
    if (!src.alpha.empty() &&
            src.alpha.size() == (size_t)src.w * src.h) {
        Image atmp;
        atmp.w = src.w; atmp.h = src.h;
        atmp.px.resize((size_t)atmp.w * atmp.h * 3);
        for (size_t i = 0; i < (size_t)atmp.w * atmp.h; ++i)
            atmp.px[i * 3] = atmp.px[i * 3 + 1] = atmp.px[i * 3 + 2] =
                src.alpha[i];
        Image rs = resizeBilinear(atmp, r.w, r.h);
        if (!rs.empty()) {
            ma.assign((size_t)r.w * r.h, 0);
            for (size_t i = 0; i < ma.size(); ++i) ma[i] = rs.px[i * 3];
        }
    }
    float op = std::clamp(opacity, 0.f, 1.f);
    for (int y = 0; y < r.h; ++y)
        for (int x = 0; x < r.w; ++x) {
            float pa = ma.empty() ? 1.f : ma[(size_t)y * r.w + x] / 255.f;
            float a = op * pa;
            const uint8_t* s = mark.at(x, y);
            uint8_t* d = frame.at(r.x + x, r.y + y);
            for (int c = 0; c < 3; ++c)
                d[c] = (uint8_t)std::clamp(s[c] * a + d[c] * (1 - a), 0.f, 255.f);
        }
}

namespace {
// Overlay size in frame pixels for a mark scaled to `scale` of the frame
// width, aspect kept and never larger than the frame. Shared by the rect and
// the corner placement so both agree on how big the mark is.
void wmSizeFor(int fw, int fh, const Image& mark, float scale, int* ww, int* wh) {
    int w = std::max(8, (int)(fw * scale));
    int h = std::max(8, (int)(w * (double)mark.h / mark.w));
    if (w > fw) { w = fw; h = std::max(8, (int)(w * (double)mark.h / mark.w)); }
    if (h > fh) { h = fh; w = std::max(8, (int)(h * (double)mark.w / mark.h)); }
    *ww = w; *wh = h;
}
} // namespace

RectI wmRectFor(int fw, int fh, const VideoConfig& vc) {
    RectI r;
    if (fw <= 0 || fh <= 0 || vc.watermark.empty() ||
            vc.wmOpacity <= 0.f || vc.wmScale <= 0.f)
        return r;
    int ww = 0, wh = 0;
    wmSizeFor(fw, fh, vc.watermark, vc.wmScale, &ww, &wh);
    float cx = std::clamp(vc.wmX, 0.f, 1.f) * fw;
    float cy = std::clamp(vc.wmY, 0.f, 1.f) * fh;
    cx = std::clamp(cx, ww / 2.f, (float)std::max(ww / 2, fw - ww / 2));
    cy = std::clamp(cy, wh / 2.f, (float)std::max(wh / 2, fh - wh / 2));
    r.x = (int)(cx - ww / 2.f); r.y = (int)(cy - wh / 2.f);
    r.w = ww; r.h = wh;
    return r;
}

namespace {
// Centre of a ww x wh overlay placed in `corner` with a pixel margin m
// (corner 4 = centre). Shared by the image and text placement.
void cornerCentre(int ww, int wh, int corner, float m, int fw, int fh,
                  float* cx, float* cy) {
    *cx = fw / 2.f; *cy = fh / 2.f;
    if (corner == 0 || corner == 2) *cx = m + ww / 2.f;
    if (corner == 1 || corner == 3) *cx = fw - m - ww / 2.f;
    if (corner == 0 || corner == 1) *cy = m + wh / 2.f;
    if (corner == 2 || corner == 3) *cy = fh - m - wh / 2.f;
}
} // namespace

void wmCornerFractions(const Image& mark, float scale, int corner, int fw,
                       int fh, float margin, float* x, float* y) {
    if (x) *x = 0.5f;
    if (y) *y = 0.5f;
    if (fw <= 0 || fh <= 0 || mark.empty() || scale <= 0.f) return;
    int ww = 0, wh = 0;
    wmSizeFor(fw, fh, mark, scale, &ww, &wh);
    // Margin in pixels (same unit the clamp in wmRectFor uses), capped so a
    // silly value can never push the mark off the frame.
    float m = std::clamp(margin, 0.f, 0.25f) * fw;
    float cx = 0.f, cy = 0.f;
    cornerCentre(ww, wh, corner, m, fw, fh, &cx, &cy);
    if (x) *x = std::clamp(cx / fw, 0.f, 1.f);
    if (y) *y = std::clamp(cy / fh, 0.f, 1.f);
}

RectI wmTextRectFor(int fw, int fh, const VideoConfig& vc) {
    RectI r;
    if (fw <= 0 || fh <= 0 || vc.wmText.empty() ||
            vc.wmTextOpacity <= 0.f || vc.wmTextHeight <= 0.f)
        return r;
    // Height first: the glyph size is a property of the frame, not of how many
    // characters the user typed.
    int wh = std::max(8, (int)(fh * vc.wmTextHeight));
    int ww = std::max(8, (int)(wh * (double)vc.wmText.w / vc.wmText.h));
    if (ww > fw) { ww = fw; wh = std::max(8, (int)(ww * (double)vc.wmText.h / vc.wmText.w)); }
    if (wh > fh) { wh = fh; ww = std::max(8, (int)(wh * (double)vc.wmText.w / vc.wmText.h)); }
    float cx = std::clamp(vc.wmTextX, 0.f, 1.f) * fw;
    float cy = std::clamp(vc.wmTextY, 0.f, 1.f) * fh;
    cx = std::clamp(cx, ww / 2.f, (float)std::max(ww / 2, fw - ww / 2));
    cy = std::clamp(cy, wh / 2.f, (float)std::max(wh / 2, fh - wh / 2));
    r.x = (int)(cx - ww / 2.f); r.y = (int)(cy - wh / 2.f);
    r.w = ww; r.h = wh;
    return r;
}

void wmTextCornerFractions(const Image& text, float height, int corner, int fw,
                           int fh, float margin, float* x, float* y) {
    if (x) *x = 0.5f;
    if (y) *y = 0.5f;
    if (fw <= 0 || fh <= 0 || text.empty() || height <= 0.f) return;
    int wh = std::max(8, (int)(fh * std::clamp(height, 0.f, 0.25f)));
    int ww = std::max(8, (int)(wh * (double)text.w / text.h));
    if (ww > fw) { ww = fw; wh = std::max(8, (int)(ww * (double)text.h / text.w)); }
    float m = std::clamp(margin, 0.f, 0.25f) * fw;
    float cx = 0.f, cy = 0.f;
    cornerCentre(ww, wh, corner, m, fw, fh, &cx, &cy);
    if (x) *x = std::clamp(cx / fw, 0.f, 1.f);
    if (y) *y = std::clamp(cy / fh, 0.f, 1.f);
}

Image VideoProcessor::process(const Image& in) {
    if (in.empty()) return in;
    // Native-size fast path: the app processes at capture resolution, so the
    // resample is usually a no-op. Skipping it saves a full-frame pass and,
    // more importantly, avoids needlessly softening every frame.
    Image frame;
    if (in.w == cfg_.width && in.h == cfg_.height && cfg_.width > 0) frame = in;
    else frame = resizeBilinear(in, cfg_.width, cfg_.height);
    // Bad config dims (or a degenerate auto-frame crop) yield no pixels:
    // return the input rather than indexing an empty buffer below.
    if (frame.px.empty()) return in;
    int w = frame.w, h = frame.h;

    if (cfg_.denoise) frame = boxBlur(frame, 1);

    if (cfg_.keyLight) { // gamma lift + shadow lift via 256-entry LUT
        float s = std::clamp(cfg_.keyLightStrength, 0.f, 1.f);
        float gamma = 1.f - 0.15f * s;
        uint8_t lut[256];
        for (int i = 0; i < 256; ++i) {
            float v = i / 255.f;
            v = std::pow(v, gamma) * (1 + 0.08f * s) - 0.02f * s;
            lut[i] = (uint8_t)std::clamp(v * 255.f, 0.f, 255.f);
        }
        for (size_t i = 0; i < frame.px.size(); ++i) frame.px[i] = lut[frame.px[i]];
    }

    if (cfg_.backgroundMode != "off") {
        // A segmentation mask from the app takes precedence over the built-in
        // ellipse; it arrives at model resolution and is resampled here.
        if (!extMask_.empty() && extW_ > 0 && extH_ > 0 &&
                (extW_ != w || extH_ != h)) {
            maskBuf_.resize((size_t)w * h);
            for (int y = 0; y < h; ++y) {
                float fy = std::clamp((y + 0.5f) * extH_ / h - 0.5f, 0.f, (float)(extH_ - 1));
                int y0 = (int)fy, y1 = std::min(y0 + 1, extH_ - 1);
                float ay = fy - y0;
                for (int x = 0; x < w; ++x) {
                    float fx = std::clamp((x + 0.5f) * extW_ / w - 0.5f, 0.f, (float)(extW_ - 1));
                    int x0 = (int)fx, x1 = std::min(x0 + 1, extW_ - 1);
                    float ax = fx - x0;
                    float top = extMask_[(size_t)y0 * extW_ + x0] * (1 - ax) +
                                extMask_[(size_t)y0 * extW_ + x1] * ax;
                    float bot = extMask_[(size_t)y1 * extW_ + x0] * (1 - ax) +
                                extMask_[(size_t)y1 * extW_ + x1] * ax;
                    maskBuf_[(size_t)y * w + x] = top * (1 - ay) + bot * ay;
                }
            }
        } else if (!extMask_.empty() && extW_ == w && extH_ == h) {
            maskBuf_ = extMask_;
        } else {
            maskBuf_ = defaultMask(w, h);
        }
        const std::vector<float>& mask = maskBuf_;
        Image bg; bg.w = w; bg.h = h; bg.px.resize((size_t)w * h * 3);
        if (cfg_.backgroundMode == "blur") bg = blurFast(frame, std::max(3, cfg_.blurRadius));
        else if (cfg_.backgroundMode == "remove") { for (size_t i = 0; i < bg.px.size(); i += 3) { bg.px[i]=0; bg.px[i+1]=177; bg.px[i+2]=64; } }
        else bg = cfg_.background.empty() ? blurFast(frame, 10) : resizeBilinear(cfg_.background, w, h);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                float m = std::clamp((mask[(size_t)y * w + x] - 0.4f) / 0.3f, 0.f, 1.f);
                for (int c = 0; c < 3; ++c) {
                    float f = frame.at(x, y)[c], b = bg.at(x, y)[c];
                    frame.at(x, y)[c] = (uint8_t)(f * m + b * (1 - m));
                }
            }
    }

    if (cfg_.colorFilter != "none")
        applyColorFilter(frame, cfg_.colorFilter, cfg_.filterStrength);

    if (cfg_.lens != "none")
        applyLens(frame, cfg_.lens, cfg_.lensStrength);

    if (cfg_.eyeContactLite) { // gentle eye-band sharpen illusion
        int y0 = h / 5, y1 = h / 2;
        for (int y = y0; y < y1; ++y)
            for (int x = 0; x < w; ++x) {
                auto* p = frame.at(x, y);
                for (int c = 0; c < 3; ++c) {
                    int v = p[c] + ((p[c] > 128) ? 6 : -6);
                    p[c] = (uint8_t)std::clamp(v, 0, 255);
                }
            }
    }

    if (cfg_.autoFrame) { // smooth digital zoom toward the tracked subject
        // With a face from the tracker the crop follows it; with no target it
        // falls back to the old centred 0.78 zoom.
        float tzx = std::clamp(afHas_ ? afTz_ : 0.78f, 0.5f, 1.f), tzy = tzx;
        float ttx = std::clamp(afHas_ ? afTx_ : 0.5f, 0.f, 1.f);
        float tty = std::clamp(afHas_ ? afTy_ : 0.5f, 0.f, 1.f);
        if (!hasCrop_) { zw_ = tzx; zh_ = tzy; cx_ = ttx; cy_ = tty; hasCrop_ = true; }
        zw_ += (tzx - zw_) * 0.15f; zh_ += (tzy - zh_) * 0.15f;
        cx_ += (ttx - cx_) * 0.18f; cy_ += (tty - cy_) * 0.18f;
        int cw = std::max(1, std::min(w, (int)(w * zw_)));
        int ch = std::max(1, std::min(h, (int)(h * zh_)));
        int ox = std::clamp((int)(cx_ * w - cw * 0.5f), 0, w - cw);
        int oy = std::clamp((int)(cy_ * h - ch * 0.5f), 0, h - ch);
        Image crop; crop.w = cw; crop.h = ch; crop.px.resize((size_t)cw * ch * 3);
        for (int y = 0; y < ch; ++y)
            for (int x = 0; x < cw; ++x)
                for (int c = 0; c < 3; ++c) crop.at(x, y)[c] = frame.at(x + ox, y + oy)[c];
        frame = resizeBilinear(crop, w, h);
    }

    if (!cfg_.watermark.empty() && cfg_.wmOpacity > 0.f && cfg_.wmScale > 0.f) {
        RectI r = wmRectFor(w, h, cfg_);
        if (r.w > 0) drawOverlay(frame, cfg_.watermark, cfg_.wmOpacity, r);
    }
    // The text mark is drawn on top of the image mark, and either one works
    // without the other.
    if (!cfg_.wmText.empty() && cfg_.wmTextOpacity > 0.f && cfg_.wmTextHeight > 0.f) {
        RectI r = wmTextRectFor(w, h, cfg_);
        if (r.w > 0) drawOverlay(frame, cfg_.wmText, cfg_.wmTextOpacity, r);
    }

    if (cfg_.vignette) {
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                float dx = (x - w/2.f)/(w/2.f), dy = (y - h/2.f)/(h/2.f);
                float d = std::sqrt(dx*dx + dy*dy) / 1.41421356f;
                float m = 1 - std::clamp(d, 0.f, 1.f) * 0.35f;
                auto* p = frame.at(x, y);
                for (int c = 0; c < 3; ++c) p[c] = (uint8_t)(p[c] * m);
            }
    }
    return frame;
}

} // namespace gtx
