; Zanphar's GTX Broadcaster C++ - Inno Setup 7 (native, no Python runtime)
#define MyAppName "Zanphar's GTX Broadcaster"
#define MyAppVersion "1.2.3"
#define MyAppPublisher "Zanphar"

; Signing is opt-in from the environment. release.bat sets GTX_SIGN_CMD to a
; signtool command ending in $f (quotes written as $q) and passes
; --signtool=gtxsign=$p, so this script only has to name the tool and hand it
; the command; the command itself never appears in a file in this project.
; Unset, the block below disappears and the build is unsigned, as before.
#define GtxSign GetEnv("GTX_SIGN_CMD")

[Setup]
AppId={{3A9F4B2E-7C1A-4D5A-9E2B-GTXBROADCASTCXX}}
AppName={#MyAppName}
AppVersion={#MyAppVersion}
AppPublisher={#MyAppPublisher}
DefaultDirName={autopf}\GTXBroadcast
; The payload is x64 (the camera DLLs are loaded by the 64-bit Frame Server),
; so a 64-bit install mode is the correct one: {autopf} then means Program
; Files, and the uninstall entry is written to the 64-bit registry view instead
; of WOW6432Node. 1.2.0 and 1.2.1 shipped without this and landed in Program
; Files (x86); the [Code] section below removes that old copy on upgrade.
ArchitecturesInstallIn64BitMode=x64compatible
; An upgrade must not reuse the previous directory: with the mode above the
; previous 32-bit-directory install is not visible as "previous data" anyway,
; and pinning this makes sure a future move of DefaultDirName is honoured.
UsePreviousAppDir=no
DefaultGroupName=Zanphar's GTX Broadcaster
OutputBaseFilename=Setup-GTXBroadcast-CXX-1.2.3
Compression=lzma2/max
SolidCompression=yes
ArchitecturesAllowed=x64compatible
PrivilegesRequired=admin
WizardStyle=modern
; Unattended upgrades must not abort because some other process has our DLLs
; mapped - a browser's video_capture helper maps ZanpharVcam.dll the moment it
; enumerates cameras, and it refuses RestartManager's close request. With
; CloseApplications=no Setup never runs RestartManager and never reaches the
; "could not close all applications" prompt, whose default answer under
; /SUPPRESSMSGBOXES is Abort (that abort is what rolled a silent install back).
; Files still in use are handled per-file by the restartreplace flag below.
CloseApplications=no

; Only emitted when GTX_SIGN_CMD is set: a SignTool directive naming an
; undefined tool is a compile error, so the unsigned path must not carry one.
; Signing Setup here (rather than after compilation) is what also signs the
; uninstaller and the temporary self-copies Setup makes at runtime; those are
; unsigned when only the finished Setup.exe is signed by hand, and security
; software can then block them.
#if GtxSign != ""
SignTool=gtxsign {#GtxSign}
SignedUninstaller=yes
#endif

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"

[Files]
; restartreplace: if a file cannot be replaced now because a process still has
; it mapped, Windows renames the old copy out of the way, installs the new one
; immediately, and deletes the old copy at the next reboot. That keeps silent
; upgrades working without either a prompt or a hard dependency on a reboot.
Source: "..\build-cpp\GTXBroadcast.exe"; DestDir: "{app}"; Flags: ignoreversion restartreplace signonce
Source: "..\build-cpp\GTXBroadcast-cli.exe"; DestDir: "{app}"; Flags: ignoreversion restartreplace signonce
; Virtual camera for OBS / Streamlabs / Messenger / browsers. regserver runs
; the filter's per-user (HKCU) registration, so no admin rights are needed;
; uninstall unregisters automatically.
Source: "..\build-cpp\ZanpharVcam.dll"; DestDir: "{app}"; Flags: ignoreversion regserver sharedfile restartreplace signonce
; MF virtual camera (Messenger/Chrome path): Frame Server resolves the COM
; server via HKLM, so this DLL must be admin-registered (regserver) and the
; virtual camera Started once via mf_register (System lifetime persists).
Source: "..\build-cpp\ZanpharVcamMF.dll"; DestDir: "{app}"; Flags: ignoreversion regserver sharedfile restartreplace signonce
Source: "..\build-cpp\mf_register.exe"; DestDir: "{app}"; Flags: ignoreversion restartreplace signonce
; Person segmentation + face tracking: the ONNX runtime and its two models are
; loaded only when a background effect or Auto Frame is on. Without them the
; app keeps its built-in centre ellipse and centred zoom.
Source: "..\third_party\onnxruntime\onnxruntime.dll"; DestDir: "{app}"; Flags: ignoreversion restartreplace
Source: "..\models\person.onnx"; DestDir: "{app}\models"; Flags: ignoreversion
Source: "..\models\face.onnx"; DestDir: "{app}\models"; Flags: ignoreversion
; docs\nv-ref is scraped NVIDIA reference material written by tools/asardump.py;
; nothing at runtime or in the docs reads it, and it is 19 MB of woff2 fonts and
; wav clips. Keep it out of the payload (it stays in the source tree).
Source: "..\docs\*"; DestDir: "{app}\docs"; Flags: ignoreversion recursesubdirs; Excludes: "nv-ref\*,nv-ref"

[Icons]
Name: "{group}\Zanphar's GTX Broadcaster"; Filename: "{app}\GTXBroadcast.exe"
Name: "{group}\Zanphar's GTX Broadcaster File Processor"; Filename: "{app}\GTXBroadcast-cli.exe"
Name: "{autodesktop}\Zanphar's GTX Broadcaster"; Filename: "{app}\GTXBroadcast.exe"; Tasks: desktopicon

[Code]
// Close the app before copying: it keeps the virtual camera DLLs mapped, and an
// upgrade should never depend on the user closing it first. RestartManager no
// longer does this for us (CloseApplications=no), so do it explicitly.
procedure StopOwnApp();
var
  ExitCode: Integer;
begin
  Exec(ExpandConstant('{sys}\taskkill.exe'), '/F /IM GTXBroadcast.exe', '',
    SW_HIDE, ewWaitUntilTerminated, ExitCode);
end;

function PrepareToInstall(var NeedsRestart: Boolean): String;
begin
  Result := '';
  StopOwnApp();
end;

// ---- upgrade from the pre-64-bit-directory layout -----------------------
// Inno only looks for a previous installation in the registry view it is
// installing into, so the 1.2.0/1.2.1 entry in WOW6432Node (and the files in
// Program Files (x86)) are invisible to this 64-bit-mode install. Left alone,
// an upgrade would produce two copies on disk and two Programs-and-Features
// rows - one of them pointing at a folder nothing manages any more. The
// previous directory and its entry are therefore removed after the new copy is
// in place.
const
  // Inno's uninstall key for the AppId above, as it appears in the registry:
  // the leading "{{" of the AppId collapses to "{", the trailing "}}" stays,
  // and "_is1" is appended.
  LegacyUninstallKey =
    'SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\{3A9F4B2E-7C1A-4D5A-9E2B-GTXBROADCASTCXX}}_is1';
  LegacyExeName = 'GTXBroadcast.exe';

function TrimTrailingSlash(S: String): String;
begin
  Result := S;
  while (Length(Result) > 3) and (Result[Length(Result)] = '\') do
    Delete(Result, Length(Result), 1);
end;

function SameDir(const A, B: String): Boolean;
begin
  Result := CompareText(TrimTrailingSlash(A), TrimTrailingSlash(B)) = 0;
end;

// Where the pre-64-bit install put its files, or '' when there is none.
function LegacyInstallDir: String;
var
  Dir: String;
begin
  Result := '';
  if RegQueryStringValue(HKLM32, LegacyUninstallKey, 'InstallLocation', Dir) and (Dir <> '') then
    Result := Dir
  else if RegQueryStringValue(HKLM32, LegacyUninstallKey, 'Inno Setup: App Path', Dir) and (Dir <> '') then
    Result := Dir
  else if RegQueryStringValue(HKCU32, LegacyUninstallKey, 'InstallLocation', Dir) and (Dir <> '') then
    Result := Dir
  else if RegQueryStringValue(HKCU32, LegacyUninstallKey, 'Inno Setup: App Path', Dir) and (Dir <> '') then
    Result := Dir;
end;

procedure RemoveLegacyInstall;
var
  OldDir: String;
begin
  OldDir := LegacyInstallDir;
  if (OldDir <> '') and (not SameDir(OldDir, ExpandConstant('{app}'))) then begin
    // Only a tree that is unmistakably this app's previous installation.
    if FileExists(AddBackslash(OldDir) + LegacyExeName) then begin
      Log('removing the pre-64-bit install at ' + OldDir);
      if DelTree(OldDir, True, True, True) then
        Log('removed ' + OldDir)
      else
        Log('could not remove every file in ' + OldDir + ' (one may still be in use)');
    end else
      Log('previous install folder has no ' + LegacyExeName + ', leaving it: ' + OldDir);
  end;
  if RegDeleteKeyIncludingSubkeys(HKLM32, LegacyUninstallKey) then
    Log('deleted the 32-bit-view uninstall entry');
  if RegDeleteKeyIncludingSubkeys(HKCU32, LegacyUninstallKey) then
    Log('deleted the per-user 32-bit-view uninstall entry');
end;

procedure CurStepChanged(CurStep: TSetupStep);
begin
  if CurStep = ssPostInstall then
    RemoveLegacyInstall;
end;

[Run]
; Register and start the MF virtual camera: browsers enumerate MF devices
; before DirectShow ones, so this is the camera a site opens by default. Setup
; runs elevated, so the camera is published for every user.
Filename: "{app}\mf_register.exe"; Description: "Register MF virtual camera"; Flags: runhidden waituntilterminated
Filename: "{app}\GTXBroadcast.exe"; Description: "{cm:LaunchProgram,Zanphar's GTX Broadcaster}"; Flags: nowait postinstall skipifsilent
