; Makes the setup program for Windows. tools/package/package.sh calls it with
;   /DAppVersion=0.1.0  /DSource=<the folder with PicAnnotate.exe and its libraries>
#ifndef AppVersion
  #error AppVersion is missing
#endif
#ifndef Source
  #error Source is missing
#endif

[Setup]
; Never change this: Windows knows an earlier version of the program by it.
AppId={{6B0B5C1E-6C0C-4A55-9B5C-7E1F0D3E9A41}
AppName=PicAnnotate
AppVersion={#AppVersion}
AppPublisher=ShutterSpeed Labs
AppPublisherURL=https://github.com/ShutterSpeedLabs/PicAnnotate
DefaultDirName={autopf}\PicAnnotate
DefaultGroupName=PicAnnotate
DisableProgramGroupPage=yes
; For the user alone, without an administrator, unless they choose otherwise.
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0.17763
OutputBaseFilename=PicAnnotate-{#AppVersion}-windows-x64-setup
SetupIconFile=..\..\resources\brand\picannotate.ico
UninstallDisplayIcon={app}\PicAnnotate.exe
WizardStyle=modern
Compression=lzma2/normal
SolidCompression=yes
CloseApplications=yes

[Tasks]
Name: desktopicon; Description: "{cm:CreateDesktopIcon}"; Flags: unchecked

[Files]
Source: "{#Source}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[InstallDelete]
; Libraries of an earlier version would be found first.
Type: filesandordirs; Name: "{app}\gpu"

[UninstallDelete]
; What "Get CUDA" fetched: 2 GB that nothing else uses.
Type: filesandordirs; Name: "{localappdata}\ShutterSpeedLabs\PicAnnotate\gpu-????????"

[Icons]
Name: "{group}\PicAnnotate"; Filename: "{app}\PicAnnotate.exe"
Name: "{autodesktop}\PicAnnotate"; Filename: "{app}\PicAnnotate.exe"; Tasks: desktopicon

[Run]
Filename: "{app}\PicAnnotate.exe"; Description: "{cm:LaunchProgram,PicAnnotate}"; Flags: nowait postinstall skipifsilent
