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

## Release build and signing

`release.bat` assembles the installer, the portable ZIP and the source ZIP from
`build-cpp\`, then rewrites the download page's sizes, the checksum table and
`SHA256SUMS.txt` from the finished files. Signing is opt-in and comes from the
environment, so no key material or command line lives in this repository. Set
`GTX_SIGN_CMD` to a signing command and run it again:

```bat
set "GTX_SIGN_CMD=signtool.exe sign /fd sha256 /tr http://timestamp.acs.microsoft.com /td sha256 /sha1 <thumbprint> /d $qZanphar's GTX Broadcaster$q $f"
release.bat
```

- **`$f` and `$q` are Inno Setup's placeholders**: `$f` is the file being
  signed, `$q` is a double quote, so a path with spaces needs no quoting of its
  own. `tools\sign-payload.ps1` expands them the same way the compiler does,
  which is why one profile drives both halves of the build.
- **The payload is signed before it is packed.** Step 3 signs the five binaries
  in `build-cpp\`; staging the portable folder and zipping it happen afterwards,
  so the ZIP and the installer carry the same signed files instead of the ZIP
  shipping unsigned copies.
- **Signing happens in place, so close what has the files open.** Step 3
  rewrites the binaries in `build-cpp\` where they are, so a running copy of
  `GTXBroadcast.exe` or any app that enumerated the virtual camera (Edge maps
  `ZanpharVcam.dll` for its camera picker) makes signtool answer `The file is
  being used by another process`, and the release stops at step 3 with that file
  named. Close the app and restart those browsers before a signed release;
  nothing reaches the downloads until every file signs.
- **The installer signs itself.** With `GTX_SIGN_CMD` set, the `.iss` emits its
  `SignTool`/`SignedUninstaller` block and ISCC is called with
  `--signtool=gtxsign=$p`. That covers Setup, the uninstaller and the temporary
  self-copies Setup makes at runtime — signing a finished `Setup.exe` by hand
  leaves those unsigned, which is what security software blocks.
- **The setup is verified before anything is hashed.** Step 8 requires
  `Get-AuthenticodeSignature` to report `Valid` and fails the release otherwise,
  so an unsigned installer never reaches `website\downloads` or the page. With
  `GTX_SIGN_CMD` unset every step still runs and logs that the release is
  unsigned.

### Reproducible output

Two things make a rebuild hash the same as the last one, and both are there
because their absence was observed, not imagined:

- **`release.bat` pins source timestamps before ISCC.** Inno records every
  source file's last-write time in its file table, so a Setup compiled from
  files that had been copied rather than built came out different at an almost
  identical size. `tools\stamp-files.ps1` sets those times to one constant
  first, which leaves content as the only input.
- **`tools\make-zip.ps1` writes the archives instead of `Compress-Archive`.**
  `Compress-Archive` copies each file's last-write time into its ZIP entry, so
  the same tree, copied, produced a different archive at an identical size. The
  writer emits entries in sorted order with one fixed stamp.

What still varies: that fixed ZIP stamp is DOS *local* time, so a build on a
machine in another timezone has the same content with different entry times; and
a Setup compiled by hand outside `release.bat` (straight ISCC, without the pinning
step) is not reproducible at all.

Each run also writes `release-submission.txt` beside the script: the size,
SHA-256 and SHA-1 of the setup and the portable ZIP, hashed from the files that
just landed. A submission form or a forum post can paste that block instead of
someone copying a hash by hand and letting it drift.
