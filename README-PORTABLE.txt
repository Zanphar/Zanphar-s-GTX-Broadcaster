Zanphar's GTX Broadcaster 1.2.3 - portable build
================================================

Extract this folder anywhere on a local disk and run GTXBroadcast.exe.
Nothing to install: no Python, no runtime, no Visual C++ redistributable.
Settings, logs and the action trail live in %APPDATA%\GTXBroadcast.

WINDOWS DEFENDER
  On 11 December 2026 Microsoft Defender, with signatures 1.465.48.0,
  scanned the 1.2.3 setup here and reported no threat, and its detection
  history has no entry for it. That is one scan, not a guarantee: an
  earlier build was once flagged by Defender's cloud engine, which also
  looks at how a file was downloaded. This portable folder was not part
  of that scan. If a scanner blocks the setup:
    - compare its size and SHA-256 with SHA256SUMS.txt beside the download;
    - or open Windows Security -> Virus & threat protection -> Protection
      history, select the item and choose "Allow on device";
    - or just use this portable folder, which needs no installer.

FILES
  GTXBroadcast.exe        the app (Win32 GUI)
  GTXBroadcast-cli.exe    File Processor for .mp4 / .wav / .mp3
  ZanpharVcam.dll         DirectShow virtual camera ("Zanphar Broadcaster Camera")
  ZanpharVcamMF.dll       Media Foundation virtual camera ("... (Windows Virtual Camera)")
  mf_register.exe         publishes / removes the machine-wide MF camera
  onnxruntime.dll         ONNX Runtime (MIT) - person segmentation + face tracking
  models\person.onnx      MediaPipe selfie segmentation (Apache-2.0)
  models\face.onnx        MediaPipe BlazeFace (Apache-2.0)
  docs\                   the guides: connecting apps, virtual devices, verification
  README.md, CHANGES.md, LICENSE.md

VIRTUAL CAMERA
  DirectShow camera ("Zanphar Broadcaster Camera") is registered for the current
  user when the app starts. 64-bit apps only (OBS, Streamlabs, browsers).
  The Media Foundation camera is what Chrome/Edge, Camera, WhatsApp, Messenger
  and Teams open. Frame Server loads that class from a machine-readable folder,
  so publish it once from an elevated prompt:

      mf_register.exe            (as administrator)

  That copies the DLL to C:\ProgramData\Zanphar\GTXBroadcaster and registers it
  for every user. Remove it with:  mf_register.exe --remove   (as administrator)

  If you move this folder later, run mf_register.exe again: the registrations
  point at the DLLs next to the executable.

VIRTUAL MICROPHONE
  Windows needs a driver for a virtual microphone, so this app routes the
  processed mic through VB-CABLE (free, donationware, not open source):
  https://vb-audio.com/Cable/   (the Speakers page has an "Install VB-CABLE..."
  button that downloads and starts it for you).
  Then: Speakers page -> output device -> CABLE Input (VB-CABLE),
  and in OBS/Discord/Zoom/your browser pick CABLE Output as the microphone.

REMOVING THE PORTABLE COPY
  1. mf_register.exe --remove      (as administrator)
  2. regsvr32 /u ZanpharVcam.dll   (unregisters the DirectShow filter)
  3. delete this folder
  4. optional: delete %APPDATA%\GTXBroadcast to drop settings and logs too

Third-party notices: onnxruntime.dll (MIT), models\*.onnx (Apache-2.0),
VB-CABLE (VB-Audio, free/donationware). The app itself is BSD 3-Clause,
Copyright (c) 2026 Charles McDonald.
