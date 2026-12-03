; TangiStream for OBS: Windows installer (Inno Setup 6).
; Installs to %ProgramData%\obs-studio\plugins\tangistream-obs, where OBS 28+ loads
; third-party plugins from, so it doesn't need to know where OBS itself is installed.
; Built by CI: ISCC /DAppVersion=<buildspec version> /DSourceDir=<unpacked plugin folder>

#ifndef AppVersion
  #define AppVersion "0.0.0"
#endif
#ifndef SourceDir
  #define SourceDir "..\..\release\staging\tangistream-obs"
#endif

[Setup]
; never change AppId: upgrades and uninstall find the old install by it
AppId={{ADE75DF6-2098-401F-90E8-9B80098DADD3}
AppName=TangiStream for OBS
AppVersion={#AppVersion}
AppPublisher=TangiSoft
AppPublisherURL=https://tangistream.com
AppSupportURL=https://tangistream.com
DefaultDirName={commonappdata}\obs-studio\plugins\tangistream-obs
DisableDirPage=yes
DisableProgramGroupPage=yes
PrivilegesRequired=admin
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
OutputBaseFilename=tangistream-obs-{#AppVersion}-windows-x64-installer
Compression=lzma2
SolidCompression=yes
WizardStyle=modern
LicenseFile=..\..\LICENSE
UninstallDisplayName=TangiStream for OBS

[Files]
Source: "{#SourceDir}\bin\64bit\tangistream-obs.dll"; DestDir: "{app}\bin\64bit"; Flags: ignoreversion
Source: "{#SourceDir}\data\*"; DestDir: "{app}\data"; Flags: ignoreversion recursesubdirs createallsubdirs

[Messages]
FinishedLabel=TangiStream for OBS is installed.%n%nOpen OBS (restart it if it was open): the TangiStream dock shows up on the right. Press Sign in.
