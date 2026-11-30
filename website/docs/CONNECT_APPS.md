# Connecting Zanphar's GTX Broadcaster to OBS, Streamlabs, Messenger & more

The app exposes its **processed** output as two ordinary system devices, the
same way NVIDIA Broadcast does. Any app that can pick a webcam/microphone can
use the cleaned-up feed — no per-app plugin needed.

| Output | Device name to pick | Requires |
|---|---|---|
| Processed camera | **Zanphar Broadcaster Camera** | Install via Setup (registers automatically); keep the app running |
| Processed mic | **CABLE Output** (VB-CABLE) | Free [VB-CABLE](https://vb-audio.com/Cable/) + pick CABLE Input in the app |

Notes:

- The virtual camera is 64-bit. 64-bit OBS/Streamlabs/browsers see it;
  a 32-bit-only app will not list it.
- Keep a single app instance while streaming (Settings → single instance).
  The camera holds its last frame if you open Settings; it never dies while
  the app runs. If the app is closed, consumers see black — same as
  Broadcast with its engine off.
- Camera formats offered: 1920×1080 / 1280×720 / 640×480 / 640×360 @ 30fps
  in both **YUY2** and RGB24 (1080p first, YUY2 before RGB24). YUY2 is what
  Chromium/WebRTC clients such as Messenger in the browser require — an
  RGB24-only camera appears in their list but never starts. The consumer
  picks; the feed is whatever is on the Camera page (effects included).
  Point it at the **Test pattern** source to verify routing. This DirectShow
  camera is the only one the app publishes: it is what browsers and meeting
  apps see, and it is the default camera they pick.

## Several apps at once

The camera is a shareable frame-server source: its stream carries
`MF_DEVICESTREAM_FRAMESERVER_SHARED`, which Windows documents as letting apps
open the stream in shared mode *even when another app is using it*. OBS, the
Windows Camera app, a browser call (Messenger/WhatsApp Web) and Teams can all
hold **Zanphar Broadcaster Camera** open simultaneously and each receives the
same live feed — no configuration needed.

If one specific app still says the camera is being used by another
application, Windows itself is arbitrating. On build 26100.8524+ (24H2/25H2)
turn on **Settings → Bluetooth & devices → Cameras → Zanphar Broadcaster
Camera → Advanced camera options → Allow multiple apps to use camera at the
same time**. For every camera at once, an administrator can set the
machine-wide policy `HKLM\SOFTWARE\Policies\Microsoft\Camera` →
`ConfigureCameraOptions = 1` (AutoShare); that greys out the per-camera switch.

## Camera permission in Settings

Zanphar lists itself under **Settings → Privacy & security → Camera → Let
desktop apps access your camera**, with a normal Allow/Deny switch. Windows
only fills that list from the Capability Access Manager, which the broadcaster
does not go through (it captures via DirectShow/VFW), so the app registers the
same per-user consent entry Windows would — `HKCU\Software\Microsoft\Windows\
CurrentVersion\CapabilityAccessManager\ConsentStore\webcam\NonPackaged\<exe path
with `#` separators>`, stamped with the same values Windows writes for a row it
lists: `LastUsedTimeStart`/`LastUsedTimeStop` plus `PersistedInDatabase = 1` and
`LastUserAnnotatedLabel = 2`. That `PersistedInDatabase` flag is the one the
page renders from — an entry carrying only timestamps or only a `Value` string
never appears. Your own Allow/Deny choice is never overwritten.

Note the virtual camera *device* itself is not a permission entry: Windows
publishes it as the software device `Windows Virtual Camera Device`
(`SWD\VCAMDEVAPI\…`), which is why it appears in the Camera app's picker while
the Cameras settings page shows it only through Frame Server.

The app writes that AutoShare policy whenever it runs with the rights to, so
nothing is normally left to do: `action.log` shows `multi-app camera: enabled`
the first time and `multi-app camera: on` after that. A normal launch is not
elevated and cannot write a machine policy, so if a second app is still
refused, accept the **Enable camera in all apps** offer the app shows at launch
(one UAC prompt), or run it once with `--admin`, to arm it.

## Video: OBS Studio

1. Sources → **+** → **Video Capture Device** → Create new.
2. Device: **Zanphar Broadcaster Camera** → OK. (If missing: restart OBS —
   it enumerates cameras at startup — or re-run Setup.)
3. Use **Deactivate when not showing** off if you want the feed always live.

## Video: Streamlabs Desktop

Same as OBS: Sources → **+** → **Video Capture Device** →
**Zanphar Broadcaster Camera**. If it doesn't appear, restart Streamlabs
(cameras enumerate at launch).

## Video: Messenger

Meta discontinued the Messenger desktop app — use **messenger.com** in
Chrome/Edge:

1. Join/start a call — the browser asks for camera permission.
2. Pick **Zanphar Broadcaster Camera** in the call's camera picker
   (Chrome ⋮ → Settings → Privacy and security → Camera to set a default).
   Your calls now send the processed feed (background blur/removal
   included).
3. Camera in the list but the call stays black? Reload the tab — browsers
   enumerate cameras per page load, and an old enumeration from before the
   YUY2 update can't start.

## Video: Discord / Zoom / Teams / browsers

Settings → Voice & Video (or Camera/Microphone) → pick **Zanphar Broadcaster
Camera** as camera. They enumerate the same system device list, so no
special steps. (Zoom: uncheck "HD" if your machine is slow; the filter
serves whatever the app publishes.)

## Audio: virtual mic via VB-CABLE (all apps)

Broadcast's virtual mic is a driver; on GTX we route through the free
VB-CABLE virtual cable instead — one install, system-wide:

1. In this app: **Speakers page → Install VB-CABLE…** — one click
   downloads the official driver pack from
   [vb-audio.com](https://vb-audio.com/Cable/) (free/donationware),
   extracts it, and launches its setup (admin approval needed).
   Click **Install Driver** in their setup and reboot if asked.
   (Prefer manual? Answer No and the download page opens instead.)
2. In this app: **Speakers page → output device → CABLE Input (VB-CABLE)**.
   The left rail flips to `Mic out: CABLE live` and the processed mic flows
   continuously — no Test button needed. (While it runs the feed button reads
   `Stop live feed`; pressing it stops the feed and leaves the button on
   `Resume live feed`, so one more click brings the feed back. A microphone test
   is a separate button under it — the feed button never starts one.)
3. In OBS/Streamlabs/Messenger/Discord/Zoom: pick **CABLE Output** as the
   microphone. Done — they hear the denoised mic.
4. No CABLE installed? The app says `VB-CABLE not found` in the status
   line and nothing breaks; hit **Install VB-CABLE…** and reselect the
   output after the reboot.

Tips:

- Pressing **Test microphone** (its own button, under the feed control) plays
  the processed mic through the selected output so you can hear it — wear headphones, or an open mic + speakers can
  howl (same as Broadcast's test). That monitoring only runs during the test:
  **Stop test** (or leaving the page) silences the speakers, and so does the
  speaker switch. Untick **Hear myself while testing** for a silent meter.
  **Stop test** also releases the microphone: the capture ends, a Windows mute
  the test cleared is put back, the button turns into **Resume live feed**, and
  the CABLE feed stays quiet until you press it (reselecting the speaker output
  does it too, and the feed re-arms by itself on the next app start).
  If Windows had the microphone muted, the test clears the mute so there is
  something to hear, and **Stop test** (or leaving the page) mutes it again;
  a microphone you had unmuted yourself is left as it is. The put-back is
  reported on its own dim line under the status message
  (`— muted Microphone (ME6S) again`), so the message itself stays whole.
- The level meter under the two microphone buttons follows the selected microphone
  whenever the Microphone page is on screen, with or without a test, and with
  the feed stopped: it is the quickest way to check the input without pressing
  anything. It only *shows* levels — it feeds no output (CABLE stays quiet),
  it never posts a status message, and it never changes the Windows mute, so a
  muted endpoint reads flat until you unmute it.
- Keep Windows' default playback on your real headphones/speakers — route
  only this app's output to CABLE, otherwise game/music audio leaks into
  calls (same warning Broadcast gives).
- `Mic out: testing` (Test button, default speakers) is just a local
  monitor check; it is NOT the call feed. The call feed is the CABLE path.
- Echo: when the far end hears itself, enable Room Echo Removal and keep
  call audio out of your open mic (headphones).

## Troubleshooting

- **Camera never appears in the Windows Camera app, WhatsApp, Messenger or
  Teams** (but OBS and test tools list it): those apps read the camera through
  **Frame Server**, which loads the camera's COM DLL inside its own service
  processes (Local Service / Local System). That is why the app publishes a
  copy under `%ProgramData%\Zanphar\GTXBroadcaster` and registers the class
  from there — a folder under your user profile (a build dir or an unzipped
  portable copy) is unreadable to those accounts. Start the app as
  administrator once (it asks at launch) and check `action.log` for
  `camera link:` — a real `\\?\…` link ending in the camera's device path
  means Windows published it. The app publishes two entries: `Zanphar
  Broadcaster Camera` (DirectShow) and `Zanphar Broadcaster Camera (Windows
  Virtual Camera)` (Media Foundation — the one Chromium-based browsers and
  the Frame Server apps open).
- **Camera missing from a list**: restart that app (most enumerate cameras
  once at startup; browsers enumerate per tab — reload the tab). Then
  check the device exists at all: run `build-cpp\vcam_verify.exe` — it
  prints every camera, `registered: YES`, all eight format caps
  (YUY2 + RGB24 × 1080p/720p/480p/360p, 1080p first), and `FRAME FLOW: OK`.
  For the Frame Server apps (Camera, WhatsApp, Messenger, Teams): the filter
  must exist machine-wide in HKLM, which is what **Enable camera in all
  apps** writes; a per-user (HKCU) registration is invisible to that service.
- **"Zanphar Broadcaster Camera (Windows Virtual Camera)" opens but shows
  black**: that is the Media Foundation camera, and black means no frames are
  arriving on the shared bus — the app is closed, its Camera page has no
  input, or it opened the camera moments ago and has not attached to the bus
  yet (it probes every 2 s). To record the handshake, create the empty file
  `C:\ProgramData\ZanpharGTXBroadcast\trace.on` (the flag the DirectShow
  filter's trace already uses) and delete it when finished; with the flag
  absent nothing is written. The log is
  `%ProgramData%\Zanphar\GTXBroadcaster\vcam-host.log`, and a working open
  shows `src#N Start called`, `queue MESourceStarted` and `deliver … live=1`.
  *Repair* re-publishes the DLL to `%ProgramData%` and rebuilds the camera, so
  Frame Server never loads a stale copy.
- **A site's bare `getUserMedia({video:true})` still fails**: Windows lists
  the physical webcam before the virtual camera and browsers take the first
  entry. While this app runs it holds that webcam (it is the source of the
  processed picture), so the browser gets `NotReadableError`. Pick `Zanphar
  Broadcaster Camera (Windows Virtual Camera)` in the site's camera picker —
  the same one-time choice Broadcast's own camera needs.
- **Camera listed in Messenger/browser but the call never starts**: that
  is the RGB24-only symptom — Chromium/WebRTC clients can't consume
  RGB24. This build serves YUY2 first, so re-register the DLL (re-run
  Setup, or `regsvr32 ZanpharVcam.dll`), reload the tab, and reselect
  the camera.
- **Black camera in calls**: the app isn't running, or its Camera page has no
  input (privacy shutter closed shows black — correct). Put Test pattern on
  to test routing without a webcam. Test pattern in a call when you did NOT
  select it means the chosen camera isn't delivering frames — the app shows
  black plus a `No signal from ...` status instead; free the camera in other
  apps or pick another source.
- **Mic silent in calls**: CABLE Output selected in the call app? App shows
  `Mic out: CABLE live`? CABLE installed + rebooted after install?
- **CABLE Output is silent even though the app says it's live**: check the
  app's status line first. If it says your Windows default microphone **is**
  CABLE Output, the app has been listening to its own cable instead of
  your voice — a silent closed loop. Fix: Windows Settings → Sound → set
  your real mic as the default recording device, **or** just pick your real
  mic in the app's Microphone box (the warning clears as soon as a real
  mic is selected). The app also refuses a CABLE-mic + CABLE-output
  combination outright, since that loop can only feed back on itself.
- **No system sounds / everything goes quiet**: you (or another app) set
  CABLE Input as the *Windows* default output, so all sound pours into the
  cable. The app detects this at startup and on every rescan and says so
  in the status line. Fix: Windows Settings → Sound → pick your real
  speakers/headphones as the default output. The app feeds CABLE itself —
  only its own output selector should ever point at CABLE Input.
- **Wrong mic opens / selection seems ignored**: the app captures the exact
  device you pick (by endpoint ID at its native format). If the named
  device is unplugged it says `"..." not found — using the Windows
  default microphone` instead of failing silently; if a device has no
  usable driver twin it says `"..." has no MME twin — using the Windows
  default ...` when it falls back. Re-plug / rescan and reselect.
- **Mic capture stalls**: after 2 s with zero input packets the status line
  reports `No audio from the mic input`. Unmute the mic (or pick another
  input) and press Test again.
- **Mic delivers silence even though it's selected**: some USB mics return
  digital zeros over WASAPI. The app notices (a live room never reads
  exactly zero), automatically retries over the compatible capture path,
  and tells you when it switches. If *both* paths stay at zero while you
  test, it names the device and asks you to check mute/connection — a
  hardware-muted mic looks exactly like this, and no software can hear
  through a muted capsule. Your picked devices are remembered across
  restarts; a missing device falls back to index 0 and the session follows
  the new list after any rescan.
- **Choppy video**: the app processes at up to 1080p on CPU, and a 1080p
  preset is ~2.25× the pixels of 720p. Turn off
  Video Noise Removal / blur / lens effects, or pick the 360p resolution
  on the Camera page. (Color filters are cheap; fisheye/prism cost most.)
