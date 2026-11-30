; Zanphar's GTX Broadcaster - Inno Setup 6 script (Windows 10/11 x64, GTX + RTX)
#define MyAppName "Zanphar's GTX Broadcaster"
#define MyAppVersion "1.2.1"
#define MyAppPublisher "Zanphar"
#define MyAppExeName "GTXBroadcast.exe"

[Setup]
AppId={{3A9F4B2E-7C1A-4D5A-9E2B-GTXBROADCAST1}}
AppName={#MyAppName}
AppVersion={#MyAppVersion}
AppPublisher={#MyAppPublisher}
DefaultDirName={autopf}\GTXBroadcast
DefaultGroupName=Zanphar's GTX Broadcaster
OutputBaseFilename=Setup-GTXBroadcast-1.2.1
Compression=lzma2/max
SolidCompression=yes
ArchitecturesAllowed=x64compatible
PrivilegesRequired=lowest
WizardStyle=modern

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"

[Files]
Source: "..\dist\GTXBroadcast\GTXBroadcast.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\dist\GTXBroadcast\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{group}\Zanphar's GTX Broadcaster"; Filename: "{app}\{#MyAppExeName}"
Name: "{autodesktop}\Zanphar's GTX Broadcaster"; Filename: "{app}\{#MyAppExeName}"; Tasks: desktopicon

[Run]
Filename: "{app}\{#MyAppExeName}"; Description: "{cm:LaunchProgram,Zanphar's GTX Broadcaster}"; Flags: nowait postinstall skipifsilent

[Code]
function InitializeSetup(): Boolean;
begin
  Result := True;
end;
