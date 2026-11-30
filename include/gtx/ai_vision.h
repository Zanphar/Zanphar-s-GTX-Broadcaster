#pragma once
// Person segmentation + face detection for the video chain.
//
// Runs two small ONNX models (MediaPipe selfie segmentation and BlazeFace)
// through ONNX Runtime, which is loaded at run time from the folder that holds
// the exe. When the runtime or a model is missing every call reports false and
// the caller keeps its procedural fallback (centre ellipse, centre zoom), so
// the app still starts and still works on a machine without the models.
//
// Not thread safe: call from the frame worker only.
#include <cstdint>
#include <string>
#include <vector>

namespace gtx {

class AiVision {
public:
    // The segmentation model is trained on 256x144 landscape frames.
    static constexpr int kMaskW = 256;
    static constexpr int kMaskH = 144;

    AiVision();
    ~AiVision();
    AiVision(const AiVision&) = delete;
    AiVision& operator=(const AiVision&) = delete;

    // Loads onnxruntime.dll and both models from `dir` (the exe folder) once.
    // Returns whether segmentation is usable; check faceReady() for the rest.
    bool load(const std::wstring& dir);
    bool ready() const;
    bool faceReady() const;
    // One line for the action log: what loaded, or what was missing.
    const std::wstring& note() const { return note_; }

    // Person mask (kMaskW x kMaskH, 0..1) for a packed RGB frame. Temporally
    // smoothed so edges do not crawl. False keeps the previous mask.
    bool segment(const uint8_t* rgb, int w, int h);
    const std::vector<float>& mask() const;

    // One detector hit, in frame fractions (0..1) of the processed frame.
    struct FaceCand { float cx = 0, cy = 0, w = 0, h = 0, score = 0; };

    // Post-processing for the face detector. BlazeFace fires several anchors per
    // face, so raw hits come in overlapping clusters: step one collapses each
    // cluster with non-maximum suppression (keeping the highest score), step two
    // picks the largest face that is near the middle, so a big central face
    // beats a small background one even when that one scores higher. `prev` is
    // the face tracked on the previous run (null when reacquiring) and gets a
    // small stickiness bonus so two similar faces do not alternate. On return
    // `cands` holds the surviving boxes (one per face). False when none.
    static bool pickFace(std::vector<FaceCand>& cands, const FaceCand* prev, FaceCand& out);

    // Surviving hits from the last detector run (diagnostics and tests).
    const std::vector<FaceCand>& faceCandidates() const;

    // Most prominent face of the frame: centre and box width as frame
    // fractions. Re-runs the detector every third call and keeps the last hit
    // for a couple of seconds, so a blink or a turn does not move the frame.
    bool face(const uint8_t* rgb, int w, int h, float& cx, float& cy, float& size);

    void reset();

private:
    struct State;
    State* st_ = nullptr;
    std::wstring note_;
};

} // namespace gtx
