#pragma once
// GTX-safe video chain in pure C++17 (no OpenCV required to build).
// Image = packed RGB24. Segmentation defaults to center-weighted mask
// (GTX 1050-safe); an ONNX/MediaPipe mask can be injected via setMask()
// later without changing the pipeline.
#include <cstdint>
#include <string>
#include <vector>

namespace gtx {

struct Image {
    int w = 0, h = 0;
    std::vector<uint8_t> px; // RGBRGB...
    // Optional per-pixel alpha (PNG/GIF transparency); empty = fully opaque.
    // Same w*h entries when present; the watermark honors it, the
    // background ignores it.
    std::vector<uint8_t> alpha;
    bool empty() const { return w <= 0 || h <= 0 || px.empty(); }
    uint8_t* at(int x, int y) { return &px[(size_t)(y * w + x) * 3]; }
    const uint8_t* at(int x, int y) const { return &px[(size_t)(y * w + x) * 3]; }
};

struct VideoConfig {
    int width = 1280, height = 720;
    std::string backgroundMode = "off"; // off/blur/remove/replace
    int blurRadius = 7;                  // box-blur radius (GTX-safe)
    Image background;                    // used when replace
    bool autoFrame = false;
    bool denoise = false;
    bool eyeContactLite = false;
    bool vignette = false;
    bool keyLight = false;
    float keyLightStrength = 0.5f;
    // Color filter: none/warm/cool/vivid/mono/sepia/cinematic/fade.
    // Applied to the composited frame (person + background) like a camera
    // picture style. Strength blends filtered with original (0..1).
    std::string colorFilter = "none";
    float filterStrength = 0.8f;
    // Lens effect: none/fisheye/wide/tilt-shift/prism/mirror. Geometric
    // remaps or focus tricks run after the color grade. Strength 0..1.
    std::string lens = "none";
    float lensStrength = 0.6f;
    // Movable watermark overlay (BMP, no alpha channel: uniform opacity).
    // Position is the overlay CENTER as frame fractions (0..1); it is
    // clamped so the mark always stays fully on-frame. Scale is overlay
    // width as a frame-width fraction. Opacity 0 hides the mark.
    Image watermark;
    float wmOpacity = 0.85f;
    float wmScale = 0.18f;
    float wmX = 0.85f, wmY = 0.85f; // bottom-right default
    // Text watermark: the app renders the user's string (GDI) into an RGB image
    // with an alpha plane and hands it over here. It is a second overlay with
    // its own spot, drawn on top of the image mark, so text and image work
    // together or one at a time. Size is a HEIGHT fraction, not a width one:
    // a longer string then gets a wider mark instead of bigger glyphs.
    Image wmText;
    float wmTextOpacity = 0.85f;
    float wmTextHeight = 0.04f;    // text height as a frame-height fraction
    float wmTextX = 0.15f, wmTextY = 0.90f; // centre; bottom-left default
};

struct RectI { int x = 0, y = 0, w = 0, h = 0; };
// Overlay rect in frame pixels for the given config (shared by the engine
// and the preview drag hit-test so both agree on where the mark is).
// Returns w == 0 when the mark is disabled (no image / opacity 0).
RectI wmRectFor(int fw, int fh, const VideoConfig& vc);
// Center fractions (VideoConfig::wmX/wmY) that put a mark of the given scale
// flush into one corner of an fw x fh frame, leaving `margin` - a fraction of
// the frame width - between the mark and the two edges. corner: 0 top-left,
// 1 top-right, 2 bottom-left, 3 bottom-right, 4 centre. Sizing follows
// wmRectFor(), so the result is exactly where a drag into that corner leaves
// the mark (used for the lower-right default and the double-click reset).
void wmCornerFractions(const Image& mark, float scale, int corner, int fw,
                       int fh, float margin, float* x, float* y);
// The text overlay's rect and corner placement. Sizing follows wmTextHeight
// (a frame-height fraction) instead of the image mark's width fraction.
// Like wmRectFor(), w == 0 means the overlay is disabled (no text).
RectI wmTextRectFor(int fw, int fh, const VideoConfig& vc);
void wmTextCornerFractions(const Image& text, float height, int corner, int fw,
                           int fh, float margin, float* x, float* y);

class VideoProcessor {
public:
    explicit VideoProcessor(const VideoConfig& cfg = {});
    void configure(const VideoConfig& cfg) { cfg_ = cfg; }
    void setBackground(const Image& bg) { cfg_.background = bg; cfg_.backgroundMode = "replace"; }
    // Optional external person mask (0..1 float per pixel, w*h, any resolution:
    // it is resampled to the frame). Overrides the default centre ellipse; the
    // app feeds the segmentation model's mask here.
    void setMask(const std::vector<float>& m, int w, int h) { extMask_ = m; extW_ = w; extH_ = h; }
    void clearMask() { extMask_.clear(); }
    // Tracked subject for auto-frame: centre as frame fractions plus the crop
    // width/height fraction. Without a target the crop stays centred.
    void setAutoFrameTarget(float cx, float cy, float zoom) {
        afTx_ = cx; afTy_ = cy; afTz_ = zoom; afHas_ = true;
    }
    void clearAutoFrameTarget() { afHas_ = false; }
    Image process(const Image& in);
private:
    VideoConfig cfg_;
    std::vector<float> extMask_;
    int extW_ = 0, extH_ = 0;
    // smoothed auto-frame rect; cx_/cy_ are the tracked centre as fractions
    float cx_ = 0.5f, cy_ = 0.5f, zw_ = 1.f, zh_ = 1.f;
    bool hasCrop_ = false;
    float afTx_ = 0.5f, afTy_ = 0.5f, afTz_ = 0.78f;
    bool afHas_ = false;
    std::vector<float> maskBuf_; // external mask resampled to the frame
    std::vector<float> defaultMask(int w, int h);
    void drawOverlay(Image& frame, const Image& src, float opacity, const RectI& r);
};

Image resizeBilinear(const Image& in, int w, int h);
Image boxBlur(const Image& in, int radius);
Image loadBmp(const std::string& path);          // implemented in media_io.cpp
bool saveBmp(const std::string& path, const Image& img);
// PNG / GIF / BMP background + watermark loader (implemented in media_io.cpp).
// Win32: Windows Imaging Component, no extra dependency (GIF = first frame).
// Elsewhere: falls back to the BMP reader.
Image loadImageFile(const std::string& path);
#ifdef _WIN32
Image loadImageFileW(const std::wstring& path); // exact-Unicode entry point
#endif

} // namespace gtx
