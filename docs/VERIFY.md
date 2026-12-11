# Walking the audio and camera paths

Both paths are drivable without a mouse, a screenshot or a fresh throwaway
program. Build the helpers once (`cmake --build build-cpp --target gtx_ui
mic_busy mf_vcam_smoke`), start the app as usual, then work down the list.

The tools live in `build-cpp\` and are console programs, so they run from any
shell and print one fact per line. None of them needs the recorder
(`trace.on`), and none of them leaves state behind: `gtx_ui` only presses the
button the app itself exposes, `mic_busy` releases the endpoint it claimed.

## Audio

`gtx_ui` reads the four things the audio page reports — the status line (the
bullet line under the preview, `● Error: …` when red), the dim note line under
it, the feed control's label (`button:`) and the test control's label (`test:`).
The two controls are separate on purpose: `gtx_ui mic` presses the feed button
and `gtx_ui test` presses the test button, and the feed button never starts a
test.

1. **Resting state**

       build-cpp\gtx_ui.exe status

   The feed is armed from launch, so expect `button: Stop live feed` and
   `test: Test microphone` (both enabled). A red line here is a real failure and
   the app is already telling you what it is — fix that before walking further.
   A stopped feed shows `button: Resume live feed`, a running test greys the feed
   control out and reads `test: Stop test`. Check the labels before pressing: a
   disabled control is reported as such and refuses the click.

2. **Start a test** (only the test control does this)

       build-cpp\gtx_ui.exe test --expect "Testing mic"

   Exit 0 means the status said it. `Testing mic — speak now` when the monitor
   is on, `Testing mic — metering only (microphone monitor is off)` when it is
   not. `test:` now reads `Stop test`, `button:` is `Live feed off` and disabled
   (the test owns the capture), the meter follows your voice, and the note line
   stays hidden. Pressing `mic` here must not start anything: it reports
   `A microphone test is running — press Stop test first` and nothing else.

3. **Stop it**

       build-cpp\gtx_ui.exe test --expect "Test stopped"

   Expect `Test stopped — CABLE Output is quiet; press Resume live feed to
   restart it` and `button: Resume live feed`. If the test had to unmute the
   endpoint in Windows, the mute it put back shows up as `note: — …` on the dim
   line — that line is the whole reason it exists, so check it here.

4. **Resume**

       build-cpp\gtx_ui.exe mic
       build-cpp\gtx_ui.exe status

   `button:` offers `Resume live feed` after a test stop, after `Stop live feed`
   and after a stopped feed of any other kind — a click always re-arms it and
   never starts a test. The click leaves the status line to the app's tick, so
   check the label instead: it returns to `Stop live feed` once the feed is
   armed again, and the app's action log gets its usual feed line. Pressing it
   twice is harmless.

5. **Microphone busy** (the path that has no second app in it)

       build-cpp\mic_busy.exe 8

   In another shell, press Test microphone while it holds the endpoint. It
   negotiates an exclusive format first (`format: 1 ch, 48000 Hz, 16 bit`),
   claims the endpoint (`exclusive open: hr=00000000 (endpoint claimed)`) and
   prints what the hold costs everyone else: `shared client while held: …
   DEVICE_IN_USE` and `mme (waveInOpen, the app's path): 0 (opened - the app
   sees the endpoint, likely silent)`. Expect the app to either name the device
   it could not capture from or to show a flat meter, then to recover by itself
   (`Reopening the microphone…`, then `Microphone input resumed`) once
   `released` is printed. It exits 3 if something else already holds the mic
   (stop the live feed first) and 2 if the endpoint offers no exclusive format
   or forbids exclusive mode.

6. **The red line** is the failure channel: `error: yes` whenever the status
   starts with `● Error:`. Any checklist step that ends there is a finding, not
   a tooling problem.

## Camera

1. **The shipped camera, through the capture engine**

       build-cpp\mf_vcam_smoke.exe

   Expect exactly one `Zanphar Broadcaster Camera (Windows Virtual Camera)`,
   `ActivateObject hr=00000000`, and 100+ samples in 8 s at the selected size.
   This is the Frame Server path a browser or Teams takes.

2. **The DirectShow source** (browsers, OBS, older apps)

       build-cpp\vcam_verify.exe

3. **The real camera the app captures from**

       build-cpp\mf_capture_probe.exe "USB Webcam" 5

   One probe per layer: if this one works and (1) does not, the fault is in the
   virtual camera; if neither works, it is the device or the Frame Server.

4. **Duplicate camera in a picker** — usually an old registration next to a new
   one:

       mf_register.exe --remove
       mf_register.exe

   Run both elevated (Program Files copy), then relaunch the app; it re-ensures
   exactly one camera at launch.

5. **In the app**: the status line names the camera it opened, and the preview
   matches the preset. A `flat green frame` note is the picture guard, not a
   camera fault.

## Tray and start-up

Settings → **Start minimized in system tray** makes the next launch build the
window but never show it, with the icon in the tray. The icon add is retried on
a timer for up to 5 seconds, because a sign-in launch can arrive before
Explorer's notification area exists. Two outcomes need checking, and neither
needs a real late Explorer: the switch `GTX_TRAY_FORCE_FAIL=<n>` refuses the
first n icon adds before the app tries Windows at all.

1. **The icon arrives late, the window stays hidden** (the retry)

       set GTX_TRAY_FORCE_FAIL=5
       GTXBroadcast.exe

   Set the variable for one launch only, in the shell that starts the app.
   Within about 1.5 s the app logs `tray icon: added after a retry`, the window
   stays hidden, and the tray icon is there. `action.log` starts with
   `tray icon: GTX_TRAY_FORCE_FAIL=5 - refusing the first 5 add(s) (test switch)`
   and `tray icon: not registered yet - retrying for 5 s, window stays hidden`.

2. **No icon at all, the window appears** (the 5-second fallback)

       set GTX_TRAY_FORCE_FAIL=999
       GTXBroadcast.exe

   The window stays hidden for about 5 seconds, then shows itself without a
   click, and `action.log` ends that stretch with `startup: no tray icon after
   5 s of retries - the window stays visible`. The camera starts during the
   retries, not after them: `camera open begin` is logged in the same second as
   the first attempt.

3. **A normal launch is untouched**

       set GTX_TRAY_FORCE_FAIL=
       GTXBroadcast.exe

   No retry line, no forced-failure line, the icon on the first try. If the
   switch is left set in a shell, every launch from that shell retries or falls
   back on purpose - that is the only way it can surprise you.

## What not to do

- Do not rebuild a helper into a temp file for one check — if a check is
  missing, add it to these tools (they are the project's tooling now).
- Do not leave `trace.on` behind: with the flag absent the camera DLL writes
  nothing at all.
- Do not leave `GTX_TRAY_FORCE_FAIL` set: it is a test switch, and a shell that
  keeps it makes the next launch look broken.
