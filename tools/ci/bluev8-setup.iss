; BlueV8 SavvyCAN Windows x64 installer (issue #2, maintainer decision 2026-12-07). Built by Inno Setup 6
; from the same verified folder as the portable package; see run_d2_windows.ps1 -Stage Installer.
; Per-user install: no admin rights, installed under %LOCALAPPDATA%\Programs so the default capture folder
; (captures\ next to SavvyCAN.exe) stays writable. Upgrades reuse AppId and the same folder.
; Uninstall removes only the files installed here: captures\, settings, credentials and upload state are
; never touched (Inno Setup only deletes what it installed; nothing is listed under [UninstallDelete]).
; Never contains PCANBasic.dll or any PEAK driver: the app's System Readiness check points to PEAK's setup.
;
; Defines passed by ISCC /D: SrcDir (package folder), OutDir, AppVer (e.g. 0.0.0.0), Commit (short SHA).

#ifndef SrcDir
  #error SrcDir is required
#endif
#ifndef OutDir
  #error OutDir is required
#endif
#ifndef AppVer
  #define AppVer "0.0.0.0"
#endif
#ifndef Commit
  #define Commit "local"
#endif

[Setup]
AppId={{AD22A42A-045C-4182-81B4-AEB661744EB4}
AppName=BlueV8 SavvyCAN
AppVersion={#AppVer} ({#Commit})
VersionInfoVersion={#AppVer}
AppPublisher=BlueV8
DefaultDirName={localappdata}\Programs\BlueV8 SavvyCAN
DefaultGroupName=BlueV8 SavvyCAN
DisableProgramGroupPage=yes
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
OutputDir={#OutDir}
OutputBaseFilename=BlueV8-Setup-x64
Compression=lzma2
SolidCompression=yes
WizardStyle=modern
UninstallDisplayIcon={app}\SavvyCAN.exe
UninstallDisplayName=BlueV8 SavvyCAN
CloseApplications=yes
InfoBeforeFile={#SrcDir}\README.txt

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"

[Files]
Source: "{#SrcDir}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{group}\BlueV8 SavvyCAN"; Filename: "{app}\SavvyCAN.exe"; WorkingDir: "{app}"
Name: "{group}\Uninstall BlueV8 SavvyCAN"; Filename: "{uninstallexe}"
Name: "{userdesktop}\BlueV8 SavvyCAN"; Filename: "{app}\SavvyCAN.exe"; WorkingDir: "{app}"; Tasks: desktopicon

[Run]
Filename: "{app}\SavvyCAN.exe"; WorkingDir: "{app}"; Description: "{cm:LaunchProgram,BlueV8 SavvyCAN}"; Flags: nowait postinstall skipifsilent
