cmake_minimum_required(VERSION 3.20)
project(GTXBroadcastCXX VERSION 1.2.3 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Self-contained binaries. Without this the app and BOTH camera DLLs import
# libgcc_s_seh-1 / libstdc++-6 / libwinpthread-1. That is fatal for the
# camera: ZanpharVcamMF.dll is loaded by the Frame Server service, where those
# DLLs do not exist on a customer machine, so the camera would silently never
# appear. Static linking leaves only OS imports.
if(MINGW)
  set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} -static")
  set(CMAKE_SHARED_LINKER_FLAGS "${CMAKE_SHARED_LINKER_FLAGS} -static")
endif()

# Pure C++17, no Python. Win32 GUI + CLI. Third-party only where unavoidable:
# none required to build - audio DSP + image math + WAV/BMP are hand-rolled.
# Person segmentation + face tracking (src/ai_vision.cpp) load ONNX Runtime at
# run time, so nothing is linked in: without the DLL/models the engine keeps
# its procedural ellipse and centred zoom.

add_library(gtx_core STATIC
  src/audio_engine.cpp
  src/video_engine.cpp
  src/media_io.cpp
  src/ai_vision.cpp
)
target_include_directories(gtx_core PUBLIC include)
if(WIN32)
  # OS image codecs (WIC: PNG/GIF/BMP) used by media_io.cpp, header-only OS lib.
  target_link_libraries(gtx_core PUBLIC windowscodecs)
  # ONNX Runtime C API header only (the DLL is loaded dynamically, never linked).
  target_include_directories(gtx_core PRIVATE ${PROJECT_SOURCE_DIR}/third_party/onnxruntime)
endif()

if(WIN32)
  # App icon: absolute icon path baked in so windres finds it out-of-source.
  # Custom windres command (no -I flags): windres+gcc preprocessing breaks
  # on include paths containing spaces (this project dir has one).
  configure_file(src/app.rc.in app.rc @ONLY)
  # windres -O coff output is a linkable COFF object; the .obj suffix makes
  # CMake pass it to the linker (a bare .res source gets silently dropped).
  add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/app_icon.obj
    COMMAND ${CMAKE_RC_COMPILER} -O coff
      -i ${CMAKE_CURRENT_BINARY_DIR}/app.rc
      -o ${CMAKE_CURRENT_BINARY_DIR}/app_icon.obj
    DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/app.rc ${PROJECT_SOURCE_DIR}/assets/gtxbroadcaster.ico
    VERBATIM)
  # Win32 desktop app (Broadcast layout: Sources | Preview | Effects tabs)
  add_executable(GTXBroadcast WIN32 src/app_win32.cpp src/mic_session.cpp ${CMAKE_CURRENT_BINARY_DIR}/app_icon.obj)
  # bcrypt: SHA-256 of the VB-CABLE download before its elevated setup runs.
  # wintrust/crypt32: that setup's Authenticode publisher when the hash is new.
  target_link_libraries(GTXBroadcast PRIVATE gtx_core comctl32 gdi32 vfw32 winmm ole32 oleaut32 uuid dxgi shell32 urlmon bcrypt wintrust crypt32 wbemuuid strmiids mfplat mfreadwrite mfuuid mf comdlg32 advapi32 cfgmgr32)
  # File Processor CLI (mirrors Broadcast File Processor)
  add_executable(GTXBroadcast-cli src/cli.cpp)
  target_link_libraries(GTXBroadcast-cli PRIVATE gtx_core winmm)
  # Virtual camera filter (DirectShow source: "Zanphar Broadcaster Camera"
  # for OBS / Streamlabs / Messenger / browsers; per-user registration).
  add_library(ZanpharVcam SHARED src/zanphar_vcam.cpp src/zanphar_vcam.def)
  # advapi32/user32: crash_report.h resolves the *user's* %APPDATA% through
  # ProfileList and formats its one-line report (runs inside host processes).
  target_link_libraries(ZanpharVcam PRIVATE ole32 oleaut32 uuid winmm strmiids advapi32 user32)
  set_target_properties(ZanpharVcam PROPERTIES PREFIX "" OUTPUT_NAME ZanpharVcam)
  # Headless smoke test (no camera/mic needed)
  add_executable(gtx_smoke tests/smoke.cpp)
  target_link_libraries(gtx_smoke PRIVATE gtx_core)
  # Microphone session state machine: drives every transition the button, the
  # timer, the dropdowns and the tray use. No window, no audio device.
  add_executable(mic_session_test tests/mic_session.cpp src/mic_session.cpp)
  enable_testing()
  add_test(NAME mic_session COMMAND mic_session_test)
  # Face post-processing: duplicate suppression + largest-central selection.
  add_executable(face_pick_test tests/face_pick.cpp)
  target_link_libraries(face_pick_test PRIVATE gtx_core)
  # Runs the real detector on an image (two-person scenes, no camera needed).
  add_executable(face_probe tools/face_probe.cpp)
  target_link_libraries(face_probe PRIVATE gtx_core)
  # Window screenshot helper (captures GTX Broadcast for docs)
  add_executable(gtx_shot tools/shot.cpp)
  target_link_libraries(gtx_shot PRIVATE gtx_core gdi32)
  add_executable(shotbytitle tools/shotbytitle.cpp)
  target_link_libraries(shotbytitle PRIVATE gdi32)
  # Virtual camera end-to-end check (registration + frame flow)
  add_executable(vcam_verify tools/vcam_verify.cpp)
  target_link_libraries(vcam_verify PRIVATE ole32 oleaut32 uuid strmiids)
  # Virtual camera orientation probe (proves delivered scanline order)
  add_executable(vcam_orient tools/vcam_orient.cpp)
  target_link_libraries(vcam_orient PRIVATE ole32 oleaut32 uuid strmiids)
  # Chrome-sequence reproduction (RenderStream open path, like Messenger)
  add_executable(vcam_chrome tools/vcam_chrome.cpp)
  target_link_libraries(vcam_chrome PRIVATE ole32 oleaut32 uuid strmiids)
  # Replays Chromium's DirectShow capture sequence step by step and prints the
  # HRESULT of each step, to name the step a browser dies on.
  add_executable(dshow_chromium_probe tools/dshow_chromium_probe.cpp)
  target_link_libraries(dshow_chromium_probe PRIVATE ole32 oleaut32 uuid strmiids quartz)
  # MediaFoundation enumeration probe (the browser device-list path)
  add_executable(mf_enum tools/mf_enum.cpp)
  target_link_libraries(mf_enum PRIVATE mf mfplat mfuuid ole32 uuid)
  # MF activator full-attribute dump (identify engine-required keys)
  add_executable(mf_dump tools/mf_dump.cpp)
  target_link_libraries(mf_dump PRIVATE mf mfplat mfuuid ole32 uuid)
  # MF virtual camera media source (the Messenger/Chrome path: NV12 IMFMediaSource)
  add_library(ZanpharVcamMF SHARED src/zanphar_vcammf.cpp src/zanphar_vcammf.def)
  # advapi32: the Frame Server *services* load this DLL, so the published copy
  # needs read/execute ACEs for Users + LOCAL SERVICE (ACL APIs live there).
  target_link_libraries(ZanpharVcamMF PRIVATE mf mfplat mfuuid ole32 oleaut32 uuid winmm advapi32 user32)
  # IMFMediaSourceEx lives behind WINVER >= Win8 in MinGW headers; target Win10+.
  target_compile_definitions(ZanpharVcamMF PRIVATE WINVER=0x0A00 _WIN32_WINNT=0x0A00)
  set_target_properties(ZanpharVcamMF PROPERTIES PREFIX "" OUTPUT_NAME ZanpharVcamMF)
  # MF virtual-camera register/remove helper
  add_executable(mf_register tools/mf_register.cpp)
  target_link_libraries(mf_register PRIVATE ole32 mfplat mfuuid shell32)
  # MF source end-to-end check (120 NV12 samples, timestamps, sizes)
  add_executable(mf_verify tools/mf_verify.cpp)
  target_link_libraries(mf_verify PRIVATE mf mfplat mfuuid ole32 oleaut32 uuid)
  # Opens the MF virtual camera the way a client does - device source through
  # the Frame Server - and reads frames; the handshake check recorded in
  # CHANGES.md (QPC sample times are the change the engine requires).
  add_executable(mf_vcam_smoke tools/mf_vcam_smoke.cpp)
  target_link_libraries(mf_vcam_smoke PRIVATE mf mfplat mfreadwrite mfuuid ole32)
  # Audio page walkthrough, no cursor and no screenshot (docs/VERIFY.md):
  # gtx_ui prints the status line, the dim note line and the mic button's
  # label, and presses that button through the app's own test hook; mic_busy
  # holds the capture endpoint exclusively so "device in use" can be walked
  # without a second audio application.
  add_executable(gtx_ui tools/gtx_ui.cpp)
  target_link_libraries(gtx_ui PRIVATE user32)
  add_executable(mic_busy tools/mic_busy.cpp)
  target_link_libraries(mic_busy PRIVATE ole32 oleaut32 winmm)
  # Dumps one NV12 frame at a requested size so the 4:3 letterbox can be
  # measured in pixels rather than inferred from the source.
  add_executable(mf_frame tools/mf_frame.cpp)
  target_link_libraries(mf_frame PRIVATE mf mfplat mfuuid ole32 oleaut32 uuid)
  # Camera capture probes, one per layer, for "the camera does not open":
  # mf_capture_probe activates a real device source and counts frames (the
  # path the app uses), ks_probe opens the KSCATEGORY_CAPTURE pin directly and
  # asks the driver for its pin counts - which still works when the Camera
  # Frame Server cannot start, so the two together say whether the fault is
  # the driver or the service.
  add_executable(mf_capture_probe tools/mf_capture_probe.cpp)
  target_link_libraries(mf_capture_probe PRIVATE mf mfplat mfreadwrite mfuuid ole32 oleaut32 uuid strmiids)
  add_executable(ks_probe tools/ks_probe.cpp)
  target_link_libraries(ks_probe PRIVATE cfgmgr32 ole32)
  # Reports and repairs the per-boot "enabled" state of the camera's device
  # interfaces, which a devnode disable/enable cycle can leave switched off.
  add_executable(cam_iface_state tools/cam_iface_state.cpp)
  target_link_libraries(cam_iface_state PRIVATE cfgmgr32 ole32)
  # AVICap (Video for Windows) goes through vfwwdm32 straight to the capture
  # pins, so it is the one capture path that does not need the Camera Frame
  # Server - which is how the app keeps working when that service cannot start.
  add_executable(vfw_capture_probe tools/vfw_capture_probe.cpp)
  target_link_libraries(vfw_capture_probe PRIVATE vfw32 user32 gdi32)
  # DirectShow binds the KS filter in-process, so it is the other layer that
  # still delivers frames when Frame Server activation fails - a per-second
  # watchdog names the step if a call blocks instead of returning.
  add_executable(ds_capture_probe tools/ds_capture_probe.cpp)
  target_link_libraries(ds_capture_probe PRIVATE strmiids ole32 oleaut32 uuid)
  # Raw KS: CreateFile on the camera's capture interface and KSP_PIN IOCTLs
  # straight to the driver's pin factory, with no DirectShow, no VfW and no
  # Frame Server in the path. Every call runs under a cancel-based watchdog,
  # so a hang is attributed to the device instead of to a client stack.
  add_executable(ks_pin_probe tools/ks_pin_probe.cpp)
  # ksguid supplies KSCATEGORY_CAPTURE / KSCATEGORY_VIDEO_CAMERA /
  # KSPROPSETID_Pin, which ks.h only declares extern.
  target_link_libraries(ks_pin_probe PRIVATE setupapi ksguid strmiids ole32 oleaut32 uuid)
  # Enumeration: times devenum against the PnP KS video-camera interface list
  # and checks the DirectShow device path reconstructed from an interface path
  # (what the app now enumerates from, so the list cannot stall on the driver).
  add_executable(ds_enum_fast tools/ds_enum_fast.cpp)
  target_link_libraries(ds_enum_fast PRIVATE strmiids cfgmgr32 ole32 oleaut32 uuid)
  # wmain (wide argv) needs the unicode entry point, or the linker wants WinMain.
  target_link_options(ds_enum_fast PRIVATE -municode)
  # Event-queue crash isolation probe
  add_executable(stest tools/stest.cpp)
  target_link_libraries(stest PRIVATE mfplat ole32 mfuuid)
  add_executable(mfprobe tools/mfprobe.cpp)
  add_executable(qtest tools/qtest.cpp)
  target_link_libraries(qtest PRIVATE mf mfplat mfuuid ole32 oleaut32 uuid)

  # ---- distribution: drivers embedded in the app + a real installer ----
  # The camera DLLs are in-proc COM servers, so Windows loads them into OTHER
  # processes (Frame Server, browsers) and they must exist as files on disk.
  # Embedding them as RCDATA and extracting next to the exe on first run is
  # what makes one downloaded .exe enough.
  set(GTX_DLL_DIR ${CMAKE_CURRENT_BINARY_DIR})
  configure_file(installer/embedded.rc.in ${CMAKE_CURRENT_BINARY_DIR}/embedded.rc @ONLY)
  add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/embedded_res.obj
    COMMAND ${CMAKE_RC_COMPILER} -O coff
      -i ${CMAKE_CURRENT_BINARY_DIR}/embedded.rc
      -o ${CMAKE_CURRENT_BINARY_DIR}/embedded_res.obj
    DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/embedded.rc ZanpharVcam ZanpharVcamMF
    VERBATIM)
  target_sources(GTXBroadcast PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/embedded_res.obj)
  add_dependencies(GTXBroadcast ZanpharVcam ZanpharVcamMF)

  # Payload for the one-exe installer: the ONNX runtime and the two models are
  # embedded next to the binaries so a single download still ships everything.
  set(GTX_ORT_DIR ${PROJECT_SOURCE_DIR}/third_party/onnxruntime)
  set(GTX_MODEL_DIR ${PROJECT_SOURCE_DIR}/models)
  # The runtime DLL and the two models are optional payload. The vendored
  # onnxruntime.dll is a 12 MB binary, so it is not part of the source package
  # (dist.bat ships the header gtx_core compiles against and the models, not the
  # DLL), which means a source-only tree has to build. Present -> the one-exe
  # installer embeds all three; absent -> setup.exe installs the app alone and
  # ai_vision keeps its procedural mask, exactly the fallback it has when the
  # DLL is missing next to the exe. setup.cpp marks 304-306 optional too.
  if(EXISTS ${GTX_ORT_DIR}/onnxruntime.dll
      AND EXISTS ${GTX_MODEL_DIR}/person.onnx
      AND EXISTS ${GTX_MODEL_DIR}/face.onnx)
    set(GTX_PAYLOAD_RC "304 RCDATA \"${GTX_ORT_DIR}/onnxruntime.dll\"\n305 RCDATA \"${GTX_MODEL_DIR}/person.onnx\"\n306 RCDATA \"${GTX_MODEL_DIR}/face.onnx\"")
  else()
    set(GTX_PAYLOAD_RC "// no ONNX payload in this build: third_party/onnxruntime/onnxruntime.dll or the two models were absent at configure time")
    message(STATUS "ONNX payload absent - ZanpharSetup installs without onnxruntime.dll and the models")
  endif()
  configure_file(installer/setup.rc.in ${CMAKE_CURRENT_BINARY_DIR}/setup.rc @ONLY)
  add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/setup_res.obj
    COMMAND ${CMAKE_RC_COMPILER} -O coff
      -i ${CMAKE_CURRENT_BINARY_DIR}/setup.rc
      -o ${CMAKE_CURRENT_BINARY_DIR}/setup_res.obj
    DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/setup.rc GTXBroadcast ZanpharVcam ZanpharVcamMF
    VERBATIM)
  add_executable(ZanpharSetup WIN32 installer/setup.cpp
    ${CMAKE_CURRENT_BINARY_DIR}/setup_res.obj)
  target_link_libraries(ZanpharSetup PRIVATE ole32 shell32 advapi32 uuid shlwapi)
  set_target_properties(ZanpharSetup PROPERTIES PREFIX "" OUTPUT_NAME ZanpharSetup)
  add_dependencies(ZanpharSetup GTXBroadcast ZanpharVcam ZanpharVcamMF)
else()
  add_executable(GTXBroadcast-cli src/cli.cpp)
  target_link_libraries(GTXBroadcast-cli PRIVATE gtx_core)
  add_executable(gtx_smoke tests/smoke.cpp)
  target_link_libraries(gtx_smoke PRIVATE gtx_core)
endif()
