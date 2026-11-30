# Virtual devices — Broadcast-identical routing on GTX

Same 3-device workflow as NVIDIA Broadcast, implemented natively in C++
(no Python, no pyvirtualcam):

1. **Video — `Zanphar Broadcaster Camera`** (DirectShow source filter,
   `ZanpharVcam.dll`, per-user HKCU registration — no admin needed).
   - The app publishes every processed output frame to shared memory;
     the filter serves it at 1920×1080 / 1280×720 / 640×480 / 640×360
     @ 30fps in YUY2 + RGB24 (1080p is offered first, YUY2 before RGB24 —
     the format Messenger/browsers require; RGB24-only sources are listed
     but never start there). Smaller requests are scaled down and a 4:3
     request is letterboxed, not stretched.
   - The same frames are also published as a **Media Foundation virtual
     camera**, `Zanphar Broadcaster Camera (Windows Virtual Camera)`
     (`ZanpharVcamMF.dll`, NV12 at 1920×1080 / 1280×720 / 640×480 @30fps,
     1080p first). Frame Server starts that one for Chromium-based browsers
     and for the store apps (Camera, WhatsApp, Messenger, Teams); it is
     registered at app launch, by Install/Repair and by Setup.
   - Pick it as the camera in OBS / Streamlabs / Messenger / Discord /
     Zoom / browsers. Installer registers it (`regserver`); uninstalling
     unregisters it.
   - Verify any time: `build-cpp\vcam_verify.exe` prints the camera list,
     connects source → grabber → null renderer, and must report
     `FRAME FLOW: OK` (~85+ frames / 4s).
   - No app running (or stale frame) = black frames at 30fps, so consumers
     never hang — same as Broadcast with its engine off.
2. **Microphone — VB-CABLE routing** (Windows needs a driver for a virtual
   mic, so we use the free VB-CABLE virtual cable).
   - App outputs the processed mic → `CABLE Input` (pick it on the
     Speakers page; left rail shows `Mic out: CABLE live`).
   - In calls/streaming apps select `CABLE Output` as the mic — same as
     Broadcast's virtual mic.
   - Without VB-CABLE installed the app reports it in the status line and
     keeps working locally — press **Install VB-CABLE…** on the Speakers
     page for a one-click download + guided setup; full steps in
     [CONNECT_APPS.md](CONNECT_APPS.md).
3. **Speakers — output routing only.** This replica processes the
   microphone; it never captures what your speakers play, so incoming audio
   is not cleaned (the page says so rather than offering dead toggles). It
   picks where the processed mic is monitored while a mic test runs (nothing
   plays into the room otherwise) and holds the VB-CABLE installer. Keep Windows' default output on real headphones so music/games
   don't leak into calls (same warning Broadcast gives).

## Install, remove and repair the drivers

Settings → **Virtual device drivers…** manages both drivers in one dialog:

- **Audio driver — VB-CABLE.** *Install* downloads VB-Audio's driver pack and
  runs its setup (admin rights + reboot). *Remove* deletes the VB-Audio driver
  package and its CABLE devices. *Repair* re-adds the signed package and
  restarts the CABLE devices, which fixes a cable that stopped passing audio
  without a full reinstall.
- **Video driver — `Zanphar Broadcaster Camera`.** *Install* registers the
  DirectShow filter (per-user, no admin) and the Media Foundation camera (one
  admin prompt) and starts it. *Remove* unregisters both and drops the camera
  from the device list. *Repair* re-registers both and starts the camera again —
  use it after moving the app folder, because the registrations point at the
  DLLs next to the executable.

  The Media Foundation class is served from a copy at
  `%ProgramData%\Zanphar\GTXBroadcaster`, with read/execute granted to Users and
  LOCAL SERVICE. Frame Server — the service behind the Windows Camera app,
  WhatsApp, Messenger and Teams — loads that class inside its own processes and
  cannot read a folder under your user profile, which is why a camera that
  showed up in OBS never appeared in those apps.

Both rows show live status (installed / partly installed / broken / not
installed), and one operation runs at a time because both drivers are
machine-wide and share the administrator prompt.

The app does **not** start elevated: it launches as the current user with no
UAC prompt, and each of those administrator operations asks for admin on its
own when you trigger it. If the machine-wide registration is still missing,
the app offers it once at launch: **Enable camera in all apps** runs it behind
a single UAC prompt and needs no restart. Declining is remembered, so the
question is not repeated; `--admin` gives you one elevated run without a
prompt in the window.

Why third-party for audio? NVIDIA's virtual mic/cam are proprietary RTX
drivers. On GTX the camera is our own user-mode filter and the mic rides
the free VB-CABLE cable — same functions, GTX-safe.
