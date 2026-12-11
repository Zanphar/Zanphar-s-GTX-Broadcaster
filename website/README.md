# Zanphar's GTX Broadcaster — NVIDIA Broadcast replica for GTX + RTX

Built as a personal hobby that grew into something more—and I’m not asking for anything except a like and a share. People said this wasn’t possible without an RTX GPU, but here’s proof you don’t need one. It splits the workload between the CPU and GPU.

Exact-function replica of NVIDIA Broadcast that runs on **GTX (no Tensor cores) as well as RTX**, using open third-party components.

NVIDIA Broadcast itself requires RTX 2060+ (RTX 3060+ for Studio Voice / Key Light / Super-Res, RTX 40xx for Frame Gen). This project replicates the **same workflow and same effects** with GTX/CPU-safe models:

| Broadcast feature | This replica | Tech used |
|---|---|---|
| Mic Noise Removal | ✅ Noise Removal (strength slider) | RNNoise-equivalent: `noisereduce` spectral gating + WebRTC VAD, optional DeepFilterNet |
| Speaker Noise Removal | ❌ not implemented — the Speakers page is output routing only; incoming audio is never captured | — (mic-side cleanup only) |
| Room Echo Removal | ✅ dereverb + echo suppress | spectral + NLMS fallback |
| Studio Voice | ✅ Studio Voice (Default/Bright/Full/Warm) | EQ + exciter + compressor (CPU) |
| Virtual Background (remove/blur/replace) | ✅ replace uses 3 built-in backdrops (Emerald Studio, Midnight Office, Warm Sunset), your own PNG/GIF/BMP, or blur fallback | MediaPipe selfie segmentation (ONNX Runtime, CPU) with edge-preserving temporal smoothing; falls back to the centre ellipse when the models are absent |
| Watermark overlay | ✅ an image mark and/or a **text mark**: the image starts in the lower-right corner (drag in the preview, double-click snaps back, Opacity + Size sliders, PNG/GIF/BMP with transparency); the text is typed in the Camera page field, draws on its own or over the image, starts in the lower-left corner and is dragged/double-clicked the same way. Both persist across restarts | CPU alpha-blend in the video chain (also served to the virtual camera) |
| Auto Frame | ✅ face-track crop (smooth follow, zoom from face size) | MediaPipe BlazeFace face detection (ONNX Runtime, CPU); falls back to the centred zoom when no face is found |
| Video Noise Removal | ✅ low-light denoise | OpenCV fastNlMeans / bilateral |
| Eye Contact | ⚠️ Eye-Contact-Lite (gaze shift illusion) | eye-region warp — true gaze-GAN needs RTX, documented |
| Vignette | ✅ | OpenCV |
| Color Filters | ✅ Warm / Cool / Vivid / Mono / Sepia / Cinematic / Fade, each with a strength slider | CPU grade on the composited frame (person + background) |
| Lens Effects | ✅ Fisheye / Wide / Tilt-Shift / Prism / Mirror, each with a strength slider | CPU geometric remaps, GTX-safe at 720p |
| Virtual Key Light | ✅ relight + shadow lift | CLAHE + face-relight |
| Super-Res / Frame Gen | ⚠️ CPU upscale (Real-ESRGAN-ONNX optional) | OpenCV dnn_superres fallback |
| Virtual Camera/Mic/Speaker | ✅ | `ZanpharVcam` DirectShow filter (video) + VB-CABLE routing (audio); left rail shows `Output:` / `Mic out:` / `Spk out:` live states side by side |
| System tray | ✅ always-on icon: hovering it names the app and says to right-click for the menu; right-click toggles Mic/Speakers/Camera on-off + Show + Quit; single-click reopens; double-click toggles (reopen ↔ back to tray); X hides to the tray only when Settings → Close to system tray is selected (default: X quits, with the optional confirm; Minimize to system tray hides on minimize only); Settings → **Start minimized in system tray** (on by default) makes every launch begin hidden, with no window and no taskbar button; survives Explorer restarts; first-hide balloon points to the icon; icon blinks ~3s on every hide so it is easy to find | Win32 tray icon |
| Mute hotkeys | ✅ global Ctrl+Alt+F9 toggles the microphone, Ctrl+Alt+F2 toggles the speakers — both work even when hidden in the tray (shown next to the tray menu items); each remappable in Settings → Microphone/Speaker mute hotkey (Change…, Esc cancels, duplicates and Alt+F4 refused, a busy chord moves to the next free F-key and is saved), with Reset to default; persists across restarts | Win32 RegisterHotKey |
| Quit confirmation | ✅ "Are you sure you want to quit? You'll lose video camera in supported applications." — disable via Settings → Confirm before quitting | Win32 dialog, persisted in settings |
| Persisted on/off switches | ✅ microphone, speaker, and camera master switches survive restarts (saved on every toggle, so even a hard kill keeps them); mirrored as Microphone/Speakers/Camera checkboxes in a side-by-side Devices row on the Settings page, synced with tray-menu and hotkey toggles | settings.bin tail block |
| Keep devices powered | ✅ Settings → **Keep mic & camera powered** (on by default): the mic capture stays open and the physical webcam is held instead of being freed when idle, so Windows never powers either down between calls; untick to restore the release-on-idle behaviour (ticking tray → Free the camera when it isn't in use also turns it off) | settings.bin tail block v12 |
| Start with Windows | ✅ Settings → **Start with Windows** writes `HKCU\…\Run\GTXBroadcast`, so a reboot or sign-in brings the app back instead of leaving it closed; unticking deletes the entry. The checkbox reads the Run value itself, so it shows what Windows will actually launch; no elevation, no settings.bin change. The same tick also registers the app for Windows' crash relaunch, so an unhandled fault and its `crash-*.dmp` are followed by a restart; a normal quit, a Task Manager kill or a shutdown never reopens it, and Windows only relaunches an app that ran for 60 s | HKCU Run key |
| File Processor (.mp4/.wav/.mp3) | ✅ | offline batch mode |
| Action log (silent-exit pin-down) | ✅ `%APPDATA%\GTXBroadcast\action.log` records every tray/menu/hotkey/close/quit action plus a ~10s heartbeat — if the app ever vanishes, the tail shows exactly what it was doing (rotates at 96 KB *or* 7 days old (whichever hits first), `.bak` keeps the previous generation); Settings → Show diagnostics… lists the last 40 lines of `status.log` (date and time on every line, previous runs included), then the last ~40 action lines, with Refresh + Copy (copies both sections to the clipboard for bug reports) | UTF-8 append, flushed per line |

> ⚠️ "Exact replica" = same UI, same device-routing workflow, same effect names/controls. Underlying AI models are third-party CPU/GTX-safe equivalents, not NVIDIA's proprietary Tensor-core models. RTX users get GPU acceleration automatically via ONNX DirectML/CUDA where available.

## Quick start (Windows 10/11, GTX 1050+ / any RTX)

```bat
pip install -r requirements.txt
python -m gtx_broadcast.app
```

1. In app: pick real Mic/Speakers/Camera on left.
2. Toggle effects in center.
3. In Zoom/Discord/OBS/Streamlabs/Messenger: select `Zanphar Broadcaster Camera` / `CABLE Output` as device — same as Broadcast workflow. Per-app steps: [docs/CONNECT_APPS.md](docs/CONNECT_APPS.md).

For system-wide virtual mic (outside OBS), install [VB-CABLE](https://vb-audio.com/Cable/) (free/donationware, not open-source) and set output to `CABLE Input`. Full guide in [docs/VIRTUAL_DEVICES.md](docs/VIRTUAL_DEVICES.md).

## File Processor

```bat
python -m gtx_broadcast.file_processor --input in.mp4 --output out.mp4 --blur 21 --denoise --studio-voice warm
```

Slow machine? Drop Resolution to 360p and turn off Video Noise Removal / Lens
effects on the Camera page. Device setup is in
[docs/VIRTUAL_DEVICES.md](docs/VIRTUAL_DEVICES.md); per-app steps are in
[docs/CONNECT_APPS.md](docs/CONNECT_APPS.md).
