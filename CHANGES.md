# Changelog

All notable changes to Zanphar's GTX Broadcaster are recorded here.
Version numbers match `project(... VERSION ...)` in `CMakeLists.txt` and the
installer's `MyAppVersion`.

## Unreleased

### Added

- **The tray failure switch is a documented test switch.**
  `GTX_TRAY_FORCE_FAIL=<n>` refuses the first n icon adds, so the retry (n
  small: the icon arrives late and the window stays hidden) and the 5-second
  fallback (n large: no icon, so the window appears) can be run whenever they
  are needed. Until now that path was only proven by a temporary edit that came
  out again, which left the next change to it untested. It is described in
  `docs\VERIFY.md` next to the audio and camera walks, with the exact lines to
  expect in `action.log`; unset, it does nothing.

- **GitHub Actions builds every push and pull request.** A clean Windows runner
  installs MinGW-w64 and Ninja, then runs the project's own checks: `build.bat`,
  the headless `gtx_smoke` (DSP and image chain, plus the real UI layout at 100,
  150 and 200% and two DPI moves), `ctest` and `GTXBroadcast.exe
  --vision-selftest` for ONNX Runtime and both models. A commit that does not
  compile, or that shifts a control out of place, now fails there instead of in
  a release.

### Changed

- **The version is edited in one file.** `CMakeLists.txt` is now the only place
  a person types it: `tools\set-version.ps1` writes that number into the Inno
  Setup script (both the version it installs and the setup's file name),
  `FILE_ID.DIZ`, the `README-PORTABLE.txt` header and the four pages, and
  `release.bat` calls it before it packages anything. The exe version resource
  comes from `@PROJECT_VERSION@` in `src/app.rc.in`, which CMake fills in at
  configure time, so every build carries the number and not only a release. A
  bump that used to need six files, and failed three release runs when they
  disagreed, is now one edit.

- **The VB-CABLE download is checked before it runs as administrator.** That
  button downloads the official driver pack from vb-audio.com and then starts
  its setup elevated, which until now trusted whatever the server sent. The
  SHA-256 of the ZIP is compared with the file this build was tested against
  (Pack45 `b950e39f…`, Pack43 `66fd0a4d…`). When the hash matches, that is the
  end of it. When it does not — vb-audio.com has published a new pack — the
  extracted setup's Authenticode signature is verified instead, and the button
  carries on if it is validly signed by VB-Audio (Vincent Burel); the hash and
  the signer go to `action.log` either way. A setup with neither the pinned
  hash nor a VB-Audio signature is never started, and the status line points at
  vb-audio.com/Cable so the user can install it by hand.

## 1.2.3 — 2026-12-11

### Added

- **Settings → "Start minimized in system tray" (on by default).** Ticked, the next launch
  builds the window but never shows it: no flash, no taskbar button, no focus
  taken from the app the user opened it for. The tray icon is up from the first
  second, so Show (single click), a second launch and the mute hotkeys all work
  exactly as they do after a hide to the tray. Unticked, the window opens on
  screen as before. The icon add is retried for about 5 seconds, because a
  sign-in launch often arrives before Explorer's notification area exists and
  the first refusal used to leave no icon at all. The retries run on a timer,
  not in a wait loop, so the message loop keeps running: the camera, the mute
  hotkeys and the timers are not delayed while a missing icon is retried. The
  window stays hidden until the icon is up or the retries run out; only then
  does it appear, because no icon means no way back. `action.log` records each
  outcome. Hovering the tray icon names the app and says to right-click for the
  menu. Stored in settings block v14, appended, so an older settings file loads
  with the option on and everything else intact (the default is on, for new
  installs and older settings files alike).

### Changed

- **The version is 1.2.3.** `CMakeLists.txt`, the exe version resource, the
  Inno Setup script and the packaging files (`FILE_ID.DIZ`,
  `README-PORTABLE.txt`) all say 1.2.3, and the website's download pages follow
  the files `release.bat` builds, so they change with the 1.2.3 files.

## 1.2.2 — 2026-11-30

### Added

- **Settings → "Keep mic & camera powered" (on by default).** The app no
  longer lets go of the microphone and the webcam when nothing needs them —
  letting go is what let Windows power the devices down. The mic capture used
  to close as soon as the Microphone page went off screen, and the physical
  camera was freed four seconds after the preview hid with no app pulling the
  virtual camera. With the switch on, the meter-only capture stays open for the
  whole session and the webcam is held, so neither has to wake up on the next
  call. Unticking it restores the release-on-idle behaviour (and camera sharing
  becomes useful again); ticking *Free the camera when it isn't in use* in the
  tray turns it off too, because that click asks for the opposite. Stored in
  settings block v12, appended, so an older settings file loads with it on and
  everything else intact.

- **Settings → "Start with Windows".** Ticked, the app registers itself under
  `HKCU\Software\Microsoft\Windows\CurrentVersion\Run`, so a reboot or a fresh
  sign-in brings it back instead of leaving it closed — nothing else started it
  at logon, which is why it stayed gone after a restart. Unticking deletes the
  entry again. No elevation and no new settings block: the checkbox reads the
  Run value itself, so it cannot disagree with what Windows will actually
  launch. It starts normally (window shown), like a manual launch; a crash while
  the app is running is covered by its own entry below.

- **A crash brings the app back, when "Start with Windows" is ticked.** The same
  tick registers the process with Windows Error Reporting
  (`RegisterApplicationRestart`), so an unhandled fault that leaves a
  `crash-*.dmp` is followed by a relaunch instead of an app that stays closed
  until someone notices. This needed the crash handler to change: it used to end
  the process itself, which is exactly how a process tells Windows there is
  nothing to restart, so with the option on it writes the dump and then hands
  the exception back to Windows. The relaunched copy logs
  `restarted by Windows after a crash`, writes a fresh `run.marker` and opens
  normally, in the same session. Windows only relaunches an app that has been
  running for at least 60 seconds, and never one that exited normally, was ended
  from Task Manager or was stopped by a shutdown/logoff (that is the Run entry's
  job) - so repeated crashes cannot spin: a fault in the first minute is not
  restarted at all, and a later one costs a full minute of running before the
  next relaunch. Hangs are excluded on purpose (`RESTART_NO_HANG`; the app
  handles a stalled device itself), and so are update reboots
  (`RESTART_NO_REBOOT`, which the Run entry already covers, so the two never
  race each other). Unticking the box unregisters the relaunch again. It is
  still Windows Error Reporting that does the relaunch, so on a machine where
  Error Reporting is turned off nothing comes back.

- **Settings → "Interface size" overrides the automatic 4K scale.** Automatic
  (the default) keeps the DPI/screen-height choice; 100%, 125%, 150% and 200%
  force that size, which is the only way to get, say, 200% on a 4K panel Windows
  itself runs at 100% - or a smaller UI than the heuristic picked. The choice is
  stored as settings block v13 (appended, so an older file loads as Automatic)
  and only the offered values are accepted on load, so a hand-edited file cannot
  ask for a 40% or 900% UI. An explicit choice that would not fit the screen is
  capped, with a line in `action.log` saying so instead of silently ignoring the
  setting. Settings now load *before* the scale is chosen - they used to load
  after it, which is why this could only have applied on the next launch - so
  the pick is in force for the first window, and the dropdown says "applies on
  restart" because the UI is laid out once at that size with no live re-scale.

- **Release signing is wired, and dormant until you set it.** `release.bat`
  signs the five binaries before the portable ZIP is packed and signs Setup,
  the uninstaller and Setup's temporary self-copies through Inno's `SignTool`,
  all from one `GTX_SIGN_CMD` signing command in the environment (`$f` is the
  file, `$q` is a quote). Unset, the release is byte-for-byte what it was. Set
  but not working, the release stops by name: an unsigned binary or an unsigned
  setup fails the run before anything is hashed or published. How to set the
  profile is in the README.

### Changed

- **This release is 1.2.2, and everything says so.** The 24 November
  downloads and the rebuilt 30 November ones both called themselves 1.2.1
  while carrying different bytes - different UI, different layout, a
  different package - so a checksum mismatch was the only way to tell them
  apart and a bug report could not name its build. `CMakeLists.txt` (where
  `dist.bat` and the zips take their names from), the exe version resource,
  the Inno Setup script and the installer's Add/Remove entry are all 1.2.2,
  the download page names the files 1.2.2, and
  `website\downloads\SHA256SUMS.txt` carries the checksums so they are not
  only typed into the HTML. The code is 1.2.1 plus everything below.

- **Every page sits on one grid.** The four pages used to invent their own
  spacing: 18/20/22/24/26/28/30/32/34/38/40 px steps between rows, labels at 13
  or 15 px, two-column pairs 130, 135 and 145 px wide, and three different
  heights for the same kind of button. They now share one vocabulary (18 px
  section header + 8, 16 px label + 2, 26 px combo, 30 px slider, 22 px toggle,
  28 px button, 6 px between rows, pairs on 135 + 10 + 135), so both halves of a
  row end on the column's edges and every control keeps the same distance from
  its label.

- **What moved, page by page.** Microphone gained a MICROPHONE header with the
  source above an EFFECTS header, and its two secondary actions (Mute in
  Windows, Rescan) share the last row instead of stacking, which is what pays
  for the extra header. Speakers' explanation box was 84 px of box around 54 px
  of text - a hole in the column - and now ends with the same 6 px gap as any
  other row; Install and Rescan share a row too. Camera puts Retry beside the
  source field at the same height (it used to sit on the label line and its box
  overlapped the combo by a pixel) and its six toggles are a two-column grid
  instead of three full-width rows, which is what keeps Opacity/Size and the
  watermark field above the status bar. Settings got DEVICES / MUTE HOTKEYS /
  MAINTENANCE headers, one rhythm for its rows, and lost two captions
  ("Graphics driver - flickers the screen", "System specs & diagnostics") that
  only repeated what their buttons say and pushed its last row onto the status
  bar; the flicker warning now rides the MAINTENANCE header as a subtitle.

- **Gold means section header, not "text we happen to match".** Labels were
  coloured by looking for "strength", "blur", "key light", "source" or an
  all-caps string in their caption, so "Studio Voice", "Strength" and "Echo
  strength" came out gold while "Noise Removal" did not, in the same list. The
  builder now records the intent (`label(..., gold=true)`) and the paint handler
  reads that.

- **Labels keep their ampersands.** A static control treats `&` as a mnemonic,
  so "Keep mic & camera powered" was painted as "Keep mic _camera powered" (and
  "calls & streaming", "System specs & diagnostics" the same way). Labels are
  created with SS_NOPREFIX now, and the three captions say "and" anyway.

- **Second-column controls stay in their column.** The reflow lists that place
  page controls after a resize only knew about the left column, so a control
  built at 957 (the right half) snapped back to 812 on the first reflow and
  landed on top of its neighbour - the microphone's Rescan button and the
  speaker's monitor toggle did exactly that. Both lists now name their columns.

- **One text size for page labels, on all four pages.** The camera page had
  drifted to 13 px labels and toggle text while the microphone, speakers and
  settings pages used 15 px. 13 is what the camera actually needs - its six
  toggles only fit above the status bar by pairing inside 135 px cells, and at
  15 px "Video Noise Removal" and "Side-by-side compare" need more than the
  ~93 px a cell leaves beside the pill, while un-pairing them costs 84 px the
  page does not have - so the size is now decided in one place (`kHeadSz` /
  `kTextSz` with the `pageLabel` / `pageCheck` helpers) and every page uses it:
  15 px gold section headers, 13 px for field labels, toggle text and notes.

- **The three popups are measured now - and the first dump found them
  clipped.** System specs, Diagnostics and Virtual device drivers are WS_POPUP
  owned windows: `PrintWindow` returns a blank image for them, so nobody had
  ever looked at one off-screen. `--dialog-dump=<file>` records each dialog's
  client size and every control in the layout dump's own row format (tagged
  `specs` / `diag` / `drv`), and `--dialog-shot=<dir>` writes one BMP per dialog
  through `WM_PRINT`, which does paint a popup where `PrintWindow` cannot. That
  dump immediately showed all three placing their bottom row against the window
  height instead of the client, so the caption cut ~11 px off the buttons at
  every scale. They now lay out in client space. The dump switches are also
  outside the single-instance gate and the autostart registration, so a check
  run never collides with (or reconfigures) the copy you are using.

- **The dialogs use the page text sizes.** Their titles were 14 px and the
  report/status body 15 px; both now go through the same `kHeadSz` / `kTextSz`
  as the pages - 15 px gold headers, 13 px body - so the specs report and the
  diagnostics log match everything else.

- **The smoke test holds the dialogs to it.** Per dialog and per forced scale
  (100/150/200%): the client must grow by exactly the scale, every control must
  sit inside the client, no two controls may overlap, and statics/edits must be
  15 px headers and 13 px body. Deliberately placing Close from the window
  height fails with "'Close' at 484,254 150x28 vs client 654x269"; a 14 px
  header fails the text-size check at all three scales.

- **The four pages are rebalanced.** The Speakers page ended ~300 px above the
  status bar while the Camera page had 12 px left. Two things moved to the page
  that owns them: the **live feed and its level meter** went from Microphone to
  Speakers (the feed is what reaches those speakers and the cable others hear,
  and the meter now has a "Feed level" caption), and the **speaker mute hotkey**
  went from Settings to Speakers, laid out on the page grid - chord at 812,
  Change/Reset stacked at 957, "Reset" shortened to fit the 135 px column. What
  stays put: the microphone keeps its input side (Windows input, mute, rescan),
  Settings keeps the microphone chord and the 2x2 device switches (moving
  "Speakers enabled" left a lone toggle on that grid, which read worse than the
  height it bought). Fill above the status bar is now 72% / 73% / 97% / 83%
  (microphone / speakers / camera / settings), up from 72% / 40% / 97% / 95%.

- **The fill check is a floor, not a gap.** "At least 70% of the column above
  the status bar" replaced the 64 px rule: the pages hold different amounts - 
  the camera carries the whole effect stack - so equality was never reachable
  without inventing content. Two pages at 40% and 97% fail it; today's 72-97%
  passes everywhere.

- **The dump states each page's geometry, and the check reads the grid from
  it.** One `page` row per page carries the box the page has to fill (its
  column, from the section top down to the status bar), the height its controls
  actually use, and the columns its builder declared - `x` or `x:width` pairs,
  so the half-column widths travel with it. The smoke test takes its columns
  from that row instead of carrying its own copy of 812/957/1056 and 232/520/648.
  Doing that exposed a second copy inside the app: `layoutWindow` re-anchored
  controls by its own literals, so a column moved in the builder was snapped
  back to the old x by the first resize or DPI move. The page column is now
  declared once (`kPageX`, `kPageW`, `kPageCol2`, `kPageToggle`) and both the
  builders and the reflow use it.

- **No page may end in mid-air.** The check fails any page whose controls stop
  more than 64 px above the status bar - the one thing column membership and
  overlap cannot see. The speakers page was 308 px short: it is a short page in
  a full-height column, so its four groups now share the spare height between
  them (the rows inside a group keep the shared rhythm) and the column ends with
  the same margin as the microphone page, instead of trailing off into a void.

- **The layout check holds each page to its grid.** The dump tags every control
  with the page that built it (`mic`/`spk`/`cam`/`set`/`chrome`, ninth field),
  and the smoke test asserts per page that every control starts on one of its
  columns (812/957/1056, and 232/520/648 on Settings), that half-column controls
  keep the shared widths, and that no two controls on a page share a pixel - at
  100/150/200% and at each DPI step. Nudging one control 10 px off the grid
  fails with "'Rescan audio devices' starts at design x=967, off the mic grid";
  collapsing it into the left column fails with the overlapping pair named, at
  every scale.

- **A DPI move rebuilds from design values, not from rounded pixels.** The
  rescale used to multiply each control's current rect by the ratio, so a
  150% -> 200% move widened every half-column control by a pixel and repeated
  moves would have accumulated error. It now recovers each control's design
  rect (position from the corner, size from the width) and recomputes it at the
  new scale, the same way the fonts were already handled. The new grid check is
  what exposed it as a 136 px half-column.

### Fixed

- **The source package is buildable, and it ships no 12 MB binary.** `dist.bat`
  copied `src\`, `include\`, `tests\`, `tools\`, `installer\`, the docs and the
  icon, but nothing CMake needs beyond them: `gtx_core` includes
  `onnxruntime_c_api.h` to compile `ai_vision.cpp`, so a fresh `dist\` configured
  and then died with `fatal error: onnxruntime_c_api.h: No such file or
  directory`. The package now also carries that header (276 KB, with its MIT
  LICENSE) and the two Apache-2.0 models (868 KB). The vendored
  `onnxruntime.dll` stays out: it is a prebuilt 12 MB binary that nothing needs
  at compile time, and putting it in a source zip was the wrong trade. To make
  that safe the ONNX payload is now optional everywhere - `CMakeLists.txt` puts
  resources 304-306 in `ZanpharSetup` only when the DLL and both models are
  present (and otherwise says so at configure time), and `setup.cpp` marks those
  three optional, so a missing one is skipped instead of failing the install or
  a `/SELFTEST=` run. With the DLL in the tree nothing changes: the setup exe is
  21 MB and extracts six payload files. Built from a package without it, the
  same 76/76 targets build, the setup exe is 7.8 MB and extracts the three
  binaries; the app keeps its procedural mask until `onnxruntime.dll` sits next
  to the exe - or in `third_party\onnxruntime\`, where the next build picks it
  up and embeds it again. Package: 3.7 MB, zip 1.0 MB.

- **The side-by-side compare hint no longer reaches into the status bar.** It was
  a 20 px box at y 566, so its last 2 px overlapped the status bar at 584 - and 3
  px after a reflow, because `layoutWindow` still placed it 20 tall. It is 18 px
  in both places now, ending exactly where the status bar begins.
- **The window follows the monitor it is on.** The app now claims
  per-monitor-v2 DPI awareness instead of system awareness, and rescales the
  whole UI when it is dragged to a monitor with another DPI (`WM_DPICHANGED`):
  every child rect is multiplied by the ratio, each control's font is recreated
  from the design size it was built with, the window is resized to the scaled
  design size, and the reflow baseline is re-read so `layoutWindow` starts from
  dx/dy = 0. The first scale comes from the primary display's DPI - the same
  monitor the window is centred in, as it always has been, so a second 4K panel
  no longer forces its scale on a window that opens on the primary. Following
  the cursor was tried and dropped: it opened the window on a display nobody was
  looking for it on when a shortcut was launched from the other screen. Settings
  > Interface size still wins over the DPI, so an explicit choice survives a
  move. Measured: 192 DPI -> 2240x1360 with a 30 px title font, a move to 144
  DPI -> 1680x1020 / 23 px, a move to 96 DPI on a 4K panel -> 1680x1020 (the
  documented 100%-on-4K rule) / 23 px, and with Interface size at 100% ->
  1120x680 / 15 px; the nav tab, preview and combo rows track with them.

- **The layout check drives a DPI move too.** `--dpi-step=96,144,192` sends
  `WM_DPICHANGED` on the dump run and writes one dump per step (with the DPI it
  handled, the monitor and work area it measured, the scale it chose and its
  client size), so the smoke test asserts the whole UI at each step instead of
  somebody posting the message by hand: window frame, title, nav tab, preview,
  status line, dropdown row height and minimum tracking size, plus every font
  height. It recomputes the automatic rule from the dump's own monitor numbers,
  so it holds on a 1080p laptop as well as here (96 DPI -> 1680x1020, 144 ->
  1680x1020, 192 -> 2240x1360 on this 4K panel). Writing it found a real miss:
  the dropdown lists cache the row height they measured at startup, so the popup
  kept 22 px rows at the old scale after a move; the rescale now re-sets their
  item height, and the check fails without it (title font 30 px where 23 px was
  expected when the font re-point was disabled, for instance).

- **A forced-scale layout check runs with the smoke test.**
  `GTXBroadcast.exe --ui-scale=1.5 --layout-dump=<file>` builds the whole UI at
  that scale, writes every control's class, text, client rect and font height,
  plus the two metrics the child-scaling pass cannot touch (the dropdown row
  height and the minimum tracking size), then exits before the tray, hotkeys or
  camera start. `gtx_smoke` drives it at 100%, 150% and 200% and compares named
  controls against the design literals they were built from, so a design-pixel
  value that skipped `S()` fails a check instead of needing a manual 200%
  inspection - reintroducing the old unscaled 22 px dropdown row makes the 150%
  and 200% checks fail while 100% still passes. A layout run takes no
  single-instance lock and does not re-arm the crash relaunch, so it can run
  with the app open, and it skips itself when the GUI exe is not built next to
  the test.

- **The window is the right size on a 4K display.** The UI is drawn in fixed
  96-DPI design pixels, but the process declared itself *system* DPI-aware,
  which tells Windows not to scale it: on a 4K screen at 200% the window came up
  1120x680 physical instead of 2240x1360, so every label, toggle and glyph
  rendered at half the intended size. One UI scale is now chosen at startup and
  applied by a single helper (`S`) wherever design units become real pixels: the
  window and dialog sizes, every child rect (one scaling pass, so the hundred
  CreateWindow calls did not change), every font, the reflow constants, the
  minimum window size, the owner-drawn glyph geometry, the dropdown popup's row
  height (the listbox measures rows itself, so it is scaled where it is
  measured), the level meter's track and peak tick, and the preview's LIVE
  badge. At 200% the window is
  2240x1360 with 30 px text; at 100% on a normal display the scale is 1.0 and
  nothing moves at all; at 100% on a 4K panel it follows the screen height (1.5x)
  because Windows has no DPI change to scale for there. The UI never grows past
  the work area, and a move to a monitor with a different DPI rescales it in
  place (see the per-monitor entry below).

### Diagnostics

- **`check-package.bat` proves the source package builds.** `dist.bat` has to be
  kept in step with `CMakeLists.txt` by hand, and nothing noticed when it was
  not: the package shipped without
  `third_party\onnxruntime\onnxruntime_c_api.h`, so every source zip it made
  configured and then died with `fatal error: onnxruntime_c_api.h: No such file
  or directory` - only found when somebody finally unzipped one. The new check
  packages into `%TEMP%\gtx-pkgcheck` (via the new `dist.bat --out=<dir>` and
  `--log=<file>`, so the tree's own `dist\` and `dist.log` are untouched),
  byte-compares the packaged `CMakeLists.txt`, `src\app_win32.cpp`,
  `tests\smoke.cpp`, `installer\setup.cpp` and the three ONNX files with the
  working tree, configures and builds the scratch copy on its own, and runs the
  installer it just produced with `/SELFTEST=`. `--quick` stops after
  `GTXBroadcast` and `ZanpharSetup`; `--keep` leaves the scratch folder. Proven
  both ways: drop the header from `dist.bat` and it fails with that message,
  drop `assets\` from the copy list and it fails on `ninja: error: ...
  gt xbroadcaster.ico missing and no known rule to make it`, and with everything
  in place it passes (76 targets, installer selftest ok, exit 0). It also
  surfaced that `dist.bat` inherited a `FAILED` variable from its caller and
  failed every run that way; it now clears it itself.

- **The smoke test covers the chrome - nav, preview, status bar, gear - too.**
  Those controls were tagged `chrome` and no check looked at them, so a nav
  button could sit on the title, or the gear off the window, and nothing failed.
  The dump now carries a visibility flag (the window's own `WS_VISIBLE` bit,
  since the parent is still hidden during a dump run) and `checkChrome` asserts,
  at every forced scale and every DPI step, that each visible chrome control is
  inside the client and that no two of them share pixels. Hidden controls are
  skipped on purpose: the dropdown popups sit at their creation rect until
  opened, and the Windows-mute note exists only when a status carries one. 249
  checks now. Both defects above were found by it, and it was proved to bite by
  planting them: "chrome control 'Settings' at 1150,10 32x32 is outside the client
  1120x680" and "chrome 'ZANPHAR'S GTX BROADCASTE' (12,8 600x26) overlaps 'Camera'
  (12,20 200x30)".
- **`action.log` now records how a run ended.** Windows restart, shutdown and
  logoff (`WM_QUERYENDSESSION` / `WM_ENDSESSION`) are written as `session end: …`,
  so a run the system stopped no longer looks exactly like a crash or a kill. A
  `run.marker` written at startup and removed by a normal quit also makes the
  next start say `previous run ended without exit (started …)` whenever the
  previous process never got to write `exit` — killed from Task Manager, ended
  by Windows, power loss, or a fault the crash handler could not report.
  Single-instance mode only: with multiple instances allowed the marker may
  belong to a copy that is still running.
- **Three log generations are kept** (`action.log.bak`, `.2`, `.3` instead of a
  single `.bak`), so a disappearance noticed a few launches later can still be
  read back.

## 1.2.1 — 2026-11-24

### Added

- **The watermark can be a text mark, with a position of its own.** The Camera
  page now has a text field: type a caption (up to 120 characters) and it is
  drawn on the stream as white glyphs with a black drop shadow, sized by
  *height* (4 % of the frame) so a longer string gets wider instead of taller.
  It is a second overlay drawn over the image mark, so the two work together or
  one at a time: the text draws with no image selected, and an image mark is
  unaffected by the text. The string is rendered once per edit by GDI (alpha
  taken from glyph coverage) and the engine only ever sees an image, so
  nothing runs per frame for it.
- **Either mark can be put anywhere on the frame.** Drag a mark in the preview
  to move it — the cursor turns into a hand over whichever one is under it,
  and the text takes priority where the two overlap — and double-click it to
  snap it home: the image to the lower-right, the text to the lower-left, both
  flush to the edge with a 3 % margin. A first mark lands in its corner by
  itself rather than in the middle, and both positions survive a restart
  (settings block v11, appended, so an older settings file loads with no text
  and everything else as before).

### Fixed

- **The preview threw away every mouse message, so nothing could be dragged at
  all.** The preview `STATIC` was created without `SS_NOTIFY`, and a static
  without it answers `WM_NCHITTEST` with `HTTRANSPARENT` (-1): hover, the hand
  cursor, the drag and the double-click all went to the window behind it, which
  is why the mark could be moved from the settings file but never with the
  mouse. It is now created with `SS_NOTIFY` (and still owner-drawn) so its
  `WM_NCHITTEST` answers `HTCLIENT`.

### Notes

- `gtx_smoke` covers the placement math instead of eyeballing it: five checks
  for the image mark (default corner flush to the lower-right edge, size and
  aspect kept when cornered) and six for the text (a rect exists with no image
  set, flush left, flush bottom, height follows the frame fraction, a longer
  string is wider and not taller, and the overlay is composited into the
  frame).
- The two marks are independent overlays in `VideoConfig` (`wm*` for the
  image, `wmText*` for the text), each with its own opacity and corner helper
  (`wmCornerFractions`, `wmTextCornerFractions`), so a future size or opacity
  control for the text has somewhere to live.

## 1.2.0 — 2026-11-24

### Added

- **The session-only verification helpers are project tooling.** `gtx_ui`
  (`tools/gtx_ui.cpp`) prints the status line, the dim note line and the mic
  button's label and presses that button through the app's own `testBtnHwnd`
  hook, with `--expect` so a script can assert the state instead of eyeballing
  it; `mic_busy` (`tools/mic_busy.cpp`) holds the capture endpoint exclusively
  to walk the "device in use" path and reports what a shared client and the
  app's own MME path see while it does; `mf_vcam_smoke` opens the published
  virtual camera through the Frame Server and counts frames. `docs/VERIFY.md`
  is the checklist that walks the audio and camera paths with these, so the
  checks are re-run instead of re-implemented each session.
- **Status messages are logged to `status.log`, so a missed one survives the
  next message, a restart and a silent exit.** The status line shows one message
  and the next replaces it, so guidance that arrived while nobody was watching —
  the CABLE-default warning, a capture failure — was gone within seconds, and a
  history that only lived in memory died with the process. Every distinct
  message (with the dim mute note when one was attached) is now appended to
  `status.log` beside `action.log`, in the action log's format
  (`MM/DD HH:MM:SS`) and under the same rotation (98 KB or 7 days, one `.bak`).
  **Show diagnostics…** lists the last 40 lines of it above the action tail,
  date and time on every line and previous runs included, so a message can
  still be read after the app was restarted or vanished; `Copy` takes both
  sections. Repeated posts of the same line (the idle tick) collapse into one
  entry, and a message that arrives while the dialog is open rebuilds it in
  place (Refresh re-reads both sections on demand).

### Changed

- **The microphone test has its own control, and the feed button no longer arms
  one.** One button used to mean three things in a row: `Stop live feed` stopped
  the feed, the resulting `Test microphone` started a test on the next click,
  and `Resume live feed` (only after a test) brought the feed back. A user who
  stopped the feed and clicked again to get it back started a microphone test
  instead — the one action that opens the device, can play your voice through
  the speakers and may clear a Windows mute. The button now stops and resumes
  the virtual mic and nothing else: any stopped feed (by the user or by a test)
  leaves `Resume live feed` behind, and `Test microphone` is a second button
  directly under it, which is the only thing that starts a test. Both controls
  take their label and their enabled state from `gtx::MicSession`
  (`micButtonLabel`/`micButtonEnabled`, `micTestLabel`/`micTestEnabled`), draw
  dim while they cannot be used (mic switched off, no CABLE, or a test holding
  the capture) and ignore clicks in that state; the feed control shows
  `Live feed off` while a test owns the microphone. `gtx_ui` gained a `test`
  subcommand for the new control and reports both labels, so the audio path in
  `docs/VERIFY.md` still walks every state without a mouse.

### Fixed

- **The source package now proves its own documentation links resolve.**
  `dist.bat` copies markdown into `dist\docs` and no screenshots, so a guide
  that starts linking a screenshot would ship a dead link in the zip — silently,
  because nothing looked. The run now has a `(5b/6) doc image links` step that
  runs the new `tools\check_doc_images.ps1` over the finished package and fails
  it (exit 1, and `dist.log` names the doc and the path) if any packaged `.md`
  links an image file the package does not contain. No packaged doc links one
  today: the PNGs in `docs\` are unreferenced screenshots, so the decision is to
  keep them out of the package rather than carry ~11 MB of files no guide opens
  — the check keeps that decision honest from now on.

## 1.1.0 — 2026-11-23

### Added

- **Real person segmentation** for Virtual Background (blur / remove / replace):
  MediaPipe selfie segmentation (256×144) run through ONNX Runtime on the CPU,
  with temporally smoothed edges. Replaces the centre ellipse whenever the
  models are present; without them the app falls back to the ellipse and says so
  in the action log.
- **Face-tracked Auto Frame**: MediaPipe BlazeFace detection drives the crop
  centre and zoom. Detection runs every third processed frame and holds the last
  hit for ~2 s, so a blink or a head turn does not throw the frame.
- **Resolution / frame-rate presets** — 1080p60, 1080p30, 720p60, 720p30,
  480p30, 360p30. The choice drives the capture format (DirectShow stream caps,
  Media Foundation frame size + rate, VFW DIB size and preview rate), the DSP
  frame size and the worker cadence, and is persisted in settings (block v10).
- **Tests for face selection**: `tests/face_pick.cpp` (duplicate suppression and
  the pick itself) and `tools/face_probe.cpp` (runs the real detector on an image
  file, so multi-person scenes can be checked without a camera).
- Models and runtime are bundled: `models/`, `third_party/onnxruntime/`, and the
  installer payload that carries both.
- `tools/dshow_chromium_probe.cpp` (`dshow_chromium_probe` target) replays the
  sequence a browser performs — moniker bind, graph build, capture-pin lookup,
  cap enumeration, `SetFormat`, graph build, connected-type check, `Run`,
  first sample — and prints the HRESULT of each step, so a client that refuses
  the camera can be located to one call.

### Changed

- **The microphone session is one explicit state machine.** The mic flags
  (`testing`, `cableLive`, `cableHoldoff`, `pausedByTest`, `meterOnly`, the
  reopen guard and the Windows-mute latch) were separate globals written from
  the button handler, the UI timer, the source dropdowns and the tray — which
  is where the recent mic regressions came from. They are now a single
  `gtx::MicSession` (`src/mic_session.h`) with named transitions and one place
  that decides the button label, plus a headless test (`tests/mic_session.cpp`,
  target `mic_session_test`) that drives every transition with no window and no
  audio device. Behaviour is unchanged; the app just reaches the same states
  through one object instead of seven flags.
- Segmentation now refreshes on every other processed frame and blends into the
  previous mask (blend weight 0.65) instead of running on every frame: the blur
  and replace paths went from ~55–57 % to ~24–28 % of one core in an A/B run,
  with the mask settling in about the same wall-clock time. Build with
  `-DGTX_MASK_EVERY=1` for the old every-frame cadence. An in-app A/B at 720p
  (interleaved 20 s samples, effect confirmed by the frame counter and edge
  energy) puts the blur chain's **own** cost at 1.79 → 1.17 cores, about 0.62
  fewer and ~35 % less, with an identical published frame rate. Those are
  incremental figures: total process CPU with blur on read 2.46 → 1.86 cores,
  against a ~0.68 core background-off baseline in the same runs. The saving is
  larger than the module-harness figure because the app also skips the
  downstream work on the in-between frames, not just the segmentation itself.
- Virtual camera delivers a 4:3 pin by **letterboxing** the 16:9 frame instead
  of stretching it (video-black bars, Y=16/U=V=128), so faces are no longer
  squashed in clients that ask for 640×480.
- Virtual camera honours the format a client selected with
  `IAMStreamConfig::SetFormat`, including during graph negotiation, instead of
  always serving 1280×720, and accepts a **top-down** RGB24 request (negative
  `biHeight`, the form Chromium builds) by writing its rows in that order.
  Refusing that header was what made Chromium-based browsers fail at format
  selection.
- **The Media Foundation virtual camera starts again and is published by
  default.** Browsers listed `Zanphar Broadcaster Camera (Windows Virtual
  Camera)` and then timed out (`AbortError: Timeout starting video source`),
  so the previous build removed it. The failure was in the capture-engine
  handshake: Frame Server configured the source
  (`IMFMediaSource2::SetMediaType`) and never reached
  `IMFMediaSource::Start`. A handshake recorder captured every call the
  engine makes — event queue, Start/Stop/SetStreamState, each queued event,
  every KS operation, with source/stream instance ids — and the camera now
  starts. Two changes are in the build: `IMFActivate`
  and `IMFMediaSourceEx::GetSourceAttributes` return the *same* attribute
  store, so keys the pipeline sets while activating are visible at Start; and
  sample times are QPC-based (`MFGetSystemTime`) rather than starting at 0, so
  no sample predates `MESourceStarted`.

  **The one-at-a-time A/B settled which of them the engine needs: only the QPC
  sample times.** Reverting just that - samples counting from 0 on an otherwise
  fixed handshake - brought the original failure back: the source started, every
  sample predated `MESourceStarted`, and the client discarded all of them, so no
  frame ever arrived (the same `Timeout starting video source` symptom). With
  the sample times QPC-based, the camera started and streamed with either the
  shared store or the KS answer reverted, so neither of those is what the engine
  was failing on.

  The third candidate - answering unsupported KS sets with
  `HRESULT_FROM_WIN32(ERROR_SET_NOT_FOUND)` instead of `STATUS_NOT_SUPPORTED` -
  is **not in the build**: it was reverted during the A/B and never restored.
  The source answers `0xC00000BB` again, exactly as before the investigation,
  and the engine still starts and streams it (re-checked below), so there is
  nothing to drop there; the misleading comments that claimed the new code was
  in place were corrected instead.

  The shared store is kept although the A/B showed the current engine does not
  need it: returning a different store from `IMFActivate` than from
  `GetSourceAttributes` is out of contract for an activation-based source, that
  store is exactly where the pipeline's activation keys (symbolic link, sensor
  group) are supposed to land, and serving one store instead of two costs
  nothing - no copy, no second object. It stays as contract conformance, not as
  a load-bearing fix.

  Re-checked on the shipped DLL (the camera DLL in ProgramData is byte-identical
  to the build tree - md5 0060d2ca - and is the module both COM registrations
  point at; an orphaned pre-A/B copy sits next to it, unreferenced and only
  deletable as admin): `MFEnumDeviceSources` lists exactly one `Zanphar Broadcaster Camera
  (Windows Virtual Camera)`, `ActivateObject` returns `S_OK` through the Frame
  Server, and a SourceReader on the device source kept receiving 1920x1080
  samples (294 in the first 8 s run, 167 in a repeat - the count follows the
  RateControl requests) with the first sample timestamp at 671793083955 - 100 ns
  QPC ticks counted from boot, i.e. not 0-based. `tools/mf_vcam_smoke.cpp` is that check,
  built as target `mf_vcam_smoke`.

  The recorder is opt-in: create
  `C:\ProgramData\ZanpharGTXBroadcast\trace.on`, reproduce, read
  `%ProgramData%\Zanphar\GTXBroadcaster\vcam-host.log`, delete the flag. A
  normal camera open writes nothing, and the DLL prints nothing to stderr
  either: the recorder is its only diagnostic, and only with the flag.
  Verified in Edge: the camera opens at 1920×1080 @30fps through the capture
  engine and delivers live frames (`deliver … live=1`, mean ≈ 120), and a
  SourceReader read 511 frames in 6 s. The app registers it at launch,
  Install/Repair re-publishes it, and Setup runs `mf_register.exe` (was
  `--remove`).
- **Browser capture works**: Edge/Chrome could not open the camera at all
  (`NotReadableError: Could not start video source`). The pin required the
  renderer to hand over a memory allocator and gave up with
  `VFW_E_NO_ALLOCATOR` when it did not; Chromium's sink filter supplies none,
  so the graph died before a single frame. The pin now creates its own
  read-only allocator for such renderers, which is what a live source is
  expected to do. Verified with two fresh-profile Edge runs (640×480, frames
  flowing) and re-verified for the existing DirectShow clients.

### Fixed

- **The Windows-mute note is reported on its own line, not glued to the status
  message.** The note used to ride the end of the message that closes a session
  (`… press Resume live feed to restart it — muted Microphone (ME6S) again`),
  where it read as part of that message, and the layout placed the status
  control 40 px tall - past the 32 px it was created with, and 8 px into the row
  where the note line now sits - so a second line could only sit on top of it.
  The note now has its own dim control (`g_statusNote`, 1080×16, `— ` prefix,
  hidden unless a note is armed) and `layoutWindow()` passes the real heights
  (32 for the message, 16 for the note) instead of the fixed 40, so nothing
  overlaps and neither line has to be abbreviated. Measured with the app's own
  fonts (`CreateFont(16, …, FW_BOLD, "Segoe UI")` for the message, 15 normal
  for the note, `GetTextExtentPoint32W` at the 1080 px control width): the
  longest message is 1078 px (the "default microphone IS CABLE Output"
  warning), the stop message is 422 px, and the old glued stop-plus-note line
  was 621 px; the note itself is 190 px (`— muted Microphone (ME6S) again`) and
  431 px for the longer unmute note. Every one of those strings already fit on
  a single 15 px line inside the control (the 32 px box has room for a second),
  so nothing was ever clipped and this was not a single-line overflow: the two
  lines are readable whole because the note stopped being part of the message,
  not because the box grew. The note still belongs to the message that ends the
  session: posting the next status clears it.
- **The virtual mic could only be restarted by re-selecting the speaker
  output.** Ending a test held the CABLE feed off with no way back from the app
  itself, so a deliberate stop looked like a dead device until the speaker
  source was re-selected or the app was restarted. Ending a test now leaves the
  mic button on `Resume live feed`, and one click re-arms the feed with the
  usual `Virtual microphone live on CABLE Output` status. An explicit
  `Stop live feed` still leaves the button on `Test microphone`, so the manual
  test can never be locked out behind a resume-only state.
- **The mic meter only moved during a test or the live feed.** The bar was fed
  by whichever capture session owned the microphone, so checking whether the
  input picked anything up meant pressing **Test microphone**, and once
  **Stop test** released the capture the bar froze at zero until the feed was
  armed again. The meter now follows the selected microphone whenever the
  Microphone page is on screen, with or without a test: a meter-only capture
  drives the bar, feeds no output (CABLE Output stays quiet), posts no status
  message and leaves the Windows mute exactly as it is, so a muted endpoint
  reads flat instead of being unmuted for the meter.
- **Stop test left the microphone open when the virtual-mic feed was armed.**
  The stop branch only closed the monitor stream and kept the capture (the
  feed) running, so a Windows mute the test had cleared was never put back and
  the muted note never appeared. Stop test now ends the capture, restores that
  mute, and holds the feed off (the button then offers `Resume live feed`), so
  the status line reads `Test stopped — CABLE Output is quiet; press Resume
  live feed to restart it` followed by `— muted <device> again` when a mute was
  restored.
- **The mic button said "Stop live feed" but clicking it started a test.**
  With the CABLE feed armed the button promised to stop the feed and instead
  opened a manual test (and then left "Stop test" on screen while the feed
  kept running). The label and the click now come from one state helper:
  `Test microphone` starts a test, `Stop test` ends it, `Stop live feed` stops
  the feed, and `Resume live feed` brings the feed back after either stop.
- **The microphone monitor played your voice into the room continuously.**
  Ticking *Hear myself while testing* made the processed mic follow the whole
  capture session, so anyone at the machine heard the microphone for as long as
  the app (and the mic) stayed on — not just while a test was running.
  Monitoring is now scoped to the test: it starts with **Test microphone** and
  stops with it, turning the checkbox or the speaker switch off closes the
  stream immediately, and with the box unticked the speakers stay silent.
- **Ending a mic test left the microphone unmuted.** Opening the microphone
  for a test clears a Windows mute on the endpoint (otherwise there is nothing
  to hear), and nothing put it back, so "Stop test" finished with the mic live.
  The capture now remembers that it cleared the mute and restores it when
  capture stops — Stop test, leaving the mic page, changing or disabling the
  mic, quitting — while a microphone the user had already unmuted is left
  alone, and the CABLE feed's reopen keeps it cleared as before.
- Face detector read the box **height from a keypoint slot** (`rr[4]` instead of
  `rr[3]`), so every box had zero height, overlap suppression never triggered,
  and a single face came back as several overlapping boxes.
- Face detector took the highest-scoring box with no overlap suppression, which
  could flip between faces or latch onto a background face. It now collapses
  overlapping hits (IoU 0.30) and frames the **largest central** face, with a
  stickiness bonus for the face already being tracked so two similar faces do
  not alternate frame to frame.
- Virtual camera ignored the resolution a client asked for and stretched 16:9
  frames into 4:3 pins, which showed up as a cropped or distorted picture in
  meeting apps.

### Notes

- The 60 fps presets do not reach 60 fps on every machine: with the test webcam
  the pipeline publishes at roughly 20 fps at any preset (publish interval
  48 ms median, occasional 70–100 ms gaps). The presets set what is requested
  and processed, not what the camera or CPU can deliver.
- The DirectShow filter keeps an opt-in trace for client bugs: while
  `C:\ProgramData\ZanpharGTXBroadcast\trace.on` exists, every pin and filter
  call is appended to `vcam-ds.log` (absent flag = no file I/O). Delete the
  flag file to switch it off.
- The virtual-camera DLLs advertise **1920×1080** as the default client format:
  the DirectShow filter offers 1920×1080, 1280×720, 640×480 and 640×360 in
  both YUY2 and RGB24. The MF source DLL still implements NV12 1920×1080,
  1280×720 and 640×480, but its virtual camera is no longer registered (see
  above). A client that takes the default gets the
  1080p pin instead of a 720p-only camera; smaller requests are scaled down,
  and a 4:3 request is letterboxed rather than stretched. The pixels are the
  Camera page preset — 720p30 unless a higher preset is picked — so a 1080p
  pin is an upscale of that preset until 1080p is selected.

## 1.0.0 — before this changelog

Feature set the app already shipped with: the NVIDIA Broadcast workflow
replicated for GTX and RTX
(microphone and speaker noise removal, room echo removal, Studio Voice,
virtual background, watermark overlay, auto frame, colour filters, lens effects,
virtual key light, virtual camera, virtual microphone via VB-CABLE, tray
behaviour, global mute hotkeys and the action log).
