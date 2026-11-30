# Bundled models

Both models are Apache-2.0 and run through ONNX Runtime (CPU). `src/ai_vision.cpp`
loads them from `models\` next to the exe; missing files simply leave the
feature off.

| File | What it does | Input | Output | Source |
|---|---|---|---|---|
| `person.onnx` | Person segmentation for remove/blur/replace | `pixel_values` 1x3x144x256, RGB 0..1 | `alphas` 1x1x144x256, 0..1 | [MediaPipe Selfie Segmentation (landscape)](https://huggingface.co/onnx-community/mediapipe_selfie_segmentation_landscape), ONNX conversion of the Apache-2.0 MediaPipe model |
| `face.onnx` | BlazeFace short-range face detection for Auto Frame | `input` 1x128x128x3, RGB -1..1, letterboxed | `regressors` 1x896x16, `classificators` 1x896x1 | [MediaPipe BlazeFace short range](https://huggingface.co/fernandotonon/QtMeshEditor-blazeface-onnx), Apache-2.0 ONNX conversion |

Measured on the 8-core GTX 1080 machine (CPU, 4 threads): segmentation ~4-7 ms,
face ~4 ms per 128x128 frame. Auto Frame runs the detector every third frame.
