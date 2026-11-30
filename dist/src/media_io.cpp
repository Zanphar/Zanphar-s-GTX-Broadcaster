#include "gtx/media_io.h"
#include "gtx/video_engine.h"
#include <cstdio>
#include <cstring>
#ifdef _WIN32
#include <windows.h>
#include <wincodec.h> // OS image codecs: PNG / GIF / BMP (no extra dependency)
#endif

namespace gtx {

#pragma pack(push, 1)
struct WavHead { char riff[4]; uint32_t sz; char wave[4]; char fmt[4]; uint32_t fmtSz;
    uint16_t audioFmt; uint16_t ch; uint32_t sr; uint32_t byteRate; uint16_t align; uint16_t bits; };
struct WavChunk { char id[4]; uint32_t sz; };
struct BmpFile { uint16_t bfType; uint32_t bfSize; uint16_t r1, r2; uint32_t off; };
struct BmpInfo { uint32_t sz; int32_t w, h; uint16_t planes, bpp; uint32_t comp, imgSz;
    int32_t xppm, yppm; uint32_t clrUsed, clrImp; };
#pragma pack(pop)

WavData loadWavMono(const std::string& path) {
    WavData o;
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return o;
    WavHead h{};
    if (fread(&h, sizeof h, 1, f) != 1) { fclose(f); return o; }
    if (memcmp(h.riff, "RIFF", 4) || memcmp(h.wave, "WAVE", 4)) { fclose(f); return o; }
    // PCM (1) plus WAVEFORMATEXTENSIBLE (0xFFFE, what most modern apps
    // write) carrying PCM; anything else (float/ADPCM/MP3) is unsupported.
    if (h.audioFmt != 1 && h.audioFmt != 0xFFFE) { fclose(f); return o; }
    // Only 16-bit PCM is decoded; other depths would otherwise load as
    // silence with ok=true. Reject them honestly.
    if (h.bits != 16 || h.ch < 1 || h.ch > 32 || h.sr < 8000 || h.sr > 384000) { fclose(f); return o; }
    // skip extra fmt bytes
    if (h.fmtSz > 16) fseek(f, (long)(h.fmtSz - 16), SEEK_CUR);
    // find data chunk (skip fact/list)
    WavChunk c{};
    for (;;) {
        if (fread(&c, sizeof c, 1, f) != 1) { fclose(f); return o; }
        if (!memcmp(c.id, "data", 4)) break;
        if (c.sz > 1024 * 1024 * 1024) { fclose(f); return o; }
        fseek(f, (long)c.sz, SEEK_CUR);
    }
    size_t bytesPer = 2, frames = c.sz / (bytesPer * (size_t)h.ch);
    if (frames == 0 || frames > (size_t)200 * 384000) { fclose(f); return o; } // >200s cap
    std::vector<int16_t> raw(frames * h.ch);
    size_t got = fread(raw.data(), bytesPer, frames * h.ch, f);
    fclose(f);
    o.sampleRate = (int)h.sr;
    o.samples.resize(frames);
    for (size_t i = 0; i < frames; ++i) {
        double s = 0;
        for (int ch = 0; ch < h.ch; ++ch) {
            size_t idx = i * (size_t)h.ch + ch;
            int16_t v = (idx < got) ? raw[idx] : 0; // short read: pad silence
            s += v / 32768.0;
        }
        o.samples[i] = (float)(s / h.ch);
    }
    o.ok = true;
    return o;
}

bool saveWavMono(const std::string& path, const float* s, size_t n, int sr) {
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) return false;
    WavHead h{};
    memcpy(h.riff, "RIFF", 4); memcpy(h.wave, "WAVE", 4); memcpy(h.fmt, "fmt ", 4);
    h.fmtSz = 16; h.audioFmt = 1; h.ch = 1; h.sr = sr; h.bits = 16;
    h.byteRate = sr * 2; h.align = 2;
    uint32_t dataSz = (uint32_t)(n * 2);
    h.sz = 36 + dataSz;
    fwrite(&h, sizeof h, 1, f);
    fwrite("data", 1, 4, f);
    fwrite(&dataSz, 4, 1, f);
    for (size_t i = 0; i < n; ++i) {
        float v = s[i] < -1 ? -1 : (s[i] > 1 ? 1 : s[i]);
        int16_t p = (int16_t)(v * 32767);
        fwrite(&p, 2, 1, f);
    }
    fclose(f);
    return true;
}

Image loadBmp(const std::string& path) {
    Image o;
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return o;
    BmpFile bf{}; BmpInfo bi{};
    if (fread(&bf, sizeof bf, 1, f) != 1) { fclose(f); return o; }
    if (bf.bfType != 0x4D42) { fclose(f); return o; }
    if (fread(&bi, sizeof bi, 1, f) != 1) { fclose(f); return o; }
    if (bi.bpp != 24 || bi.comp != 0 || bi.w <= 0 || bi.h == 0) { fclose(f); return o; }
    int w = bi.w, h = bi.h < 0 ? -bi.h : bi.h;
    bool topDown = bi.h < 0;
    if (w > 8192 || h > 8192) { fclose(f); return o; } // sanity cap (~200MB)
    o.w = w; o.h = h; o.px.resize((size_t)w * h * 3);
    int rowPad = (4 - (w * 3) % 4) % 4;
    fseek(f, (long)bf.off, SEEK_SET);
    std::vector<uint8_t> row((size_t)w * 3 + rowPad);
    for (int y = 0; y < h; ++y) {
        // Short/truncated file: fail honestly instead of returning a
        // half-garbage image.
        if (fread(row.data(), 1, row.size(), f) != row.size()) { fclose(f); return Image{}; }
        int dstY = topDown ? y : (h - 1 - y);
        for (int x = 0; x < w; ++x) {
            uint8_t b = row[(size_t)x*3], g = row[(size_t)x*3+1], r = row[(size_t)x*3+2];
            auto* p = o.at(x, dstY);
            p[0]=r; p[1]=g; p[2]=b;
        }
    }
    fclose(f);
    return o;
}

// Still-image loader for backgrounds + watermarks (PNG / GIF / BMP).
// Decodes through WIC to 32-bit BGRA, then splits RGB + alpha. GIF gives
// its first frame (animation is not played); fully-opaque results keep
// alpha empty so downstream code can skip per-pixel math.
Image loadImageFileW(const std::wstring& path) {
    Image o;
#ifdef _WIN32
    if (path.empty()) return o;
    IWICImagingFactory* fac = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr,
        CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&fac));
    if (FAILED(hr) || !fac) return o;
    IWICBitmapDecoder* dec = nullptr;
    hr = fac->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
        WICDecodeMetadataCacheOnDemand, &dec);
    if (FAILED(hr) || !dec) { fac->Release(); return o; }
    IWICBitmapFrameDecode* fr = nullptr;
    hr = dec->GetFrame(0, &fr); // first frame (covers static GIF too)
    if (FAILED(hr) || !fr) { dec->Release(); fac->Release(); return o; }
    IWICFormatConverter* cv = nullptr;
    hr = fac->CreateFormatConverter(&cv);
    if (FAILED(hr) || !cv) { fr->Release(); dec->Release(); fac->Release(); return o; }
    hr = cv->Initialize(fr, GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone,
        nullptr, 0.0, WICBitmapPaletteTypeCustom);
    if (FAILED(hr)) { cv->Release(); fr->Release(); dec->Release(); fac->Release(); return o; }
    UINT w = 0, h = 0;
    if (FAILED(cv->GetSize(&w, &h))) { cv->Release(); fr->Release(); dec->Release(); fac->Release(); return o; }
    // Sanity cap: refuse absurd dimensions before allocating (~270MP max).
    if (w == 0 || h == 0 || w > 8192 || h > 8192 ||
            (uint64_t)w * h > (uint64_t)7680 * 4320) {
        cv->Release(); fr->Release(); dec->Release(); fac->Release(); return o;
    }
    std::vector<uint8_t> bgra((size_t)w * h * 4);
    hr = cv->CopyPixels(nullptr, w * 4, (UINT)bgra.size(), bgra.data());
    cv->Release(); fr->Release(); dec->Release(); fac->Release();
    if (FAILED(hr)) return Image{};
    o.w = (int)w; o.h = (int)h;
    o.px.resize((size_t)w * h * 3);
    o.alpha.assign((size_t)w * h, 255);
    bool anyTransparent = false;
    for (size_t i = 0; i < (size_t)w * h; ++i) {
        o.px[i * 3]     = bgra[i * 4 + 2]; // R
        o.px[i * 3 + 1] = bgra[i * 4 + 1]; // G
        o.px[i * 3 + 2] = bgra[i * 4];     // B
        uint8_t a = bgra[i * 4 + 3];
        o.alpha[i] = a;
        if (a != 255) anyTransparent = true;
    }
    // Fully opaque (typical BMP/photo): drop the plane so blends skip it.
    if (!anyTransparent) o.alpha.clear();
#else
    (void)path;
    return Image{}; // no WIC here: use the narrow loadImageFile() (BMP only)
#endif
    return o;
}

Image loadImageFile(const std::string& path) {
#ifdef _WIN32
    // Narrow entry: BMP/JPEG-style ASCII paths convert 1:1; anything else
    // should use the wide overload so Unicode paths survive.
    std::wstring w(path.begin(), path.end());
    Image o = loadImageFileW(w);
    if (!o.empty()) return o;
#endif
    return loadBmp(path);
}

bool saveBmp(const std::string& path, const Image& img) {
    if (img.empty()) return false;
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) return false;
    int w = img.w, h = img.h;
    int rowPad = (4 - (w * 3) % 4) % 4;
    uint32_t rowSz = (uint32_t)(w * 3 + rowPad);
    BmpFile bf{}; BmpInfo bi{};
    bf.bfType = 0x4D42; bf.off = sizeof bf + sizeof bi;
    bf.bfSize = bf.off + rowSz * h;
    bi.sz = sizeof bi; bi.w = w; bi.h = h; bi.planes = 1; bi.bpp = 24;
    fwrite(&bf, sizeof bf, 1, f);
    fwrite(&bi, sizeof bi, 1, f);
    std::vector<uint8_t> pad(rowPad, 0);
    for (int y = h - 1; y >= 0; --y) {
        for (int x = 0; x < w; ++x) {
            const uint8_t* p = img.at(x, y);
            uint8_t bgr[3] = {p[2], p[1], p[0]};
            fwrite(bgr, 1, 3, f);
        }
        if (rowPad) fwrite(pad.data(), 1, rowPad, f);
    }
    fclose(f);
    return true;
}

} // namespace gtx
