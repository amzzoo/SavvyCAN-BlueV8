; BlueV8 SavvyCAN Windows x64 installer (issue #2). NSIS 3 (zlib/libpng license; LZMA module under CPL 1.0
; with the special exception that permits linking it into installers), maintainer decision 2026-12-07: NSIS
; instead of Inno Setup. Built by run_d2_windows.ps1 -Stage Installer from the same verified folder as the
; portable package; only the MUI2 pages bundled with NSIS are used, no extra plug-ins.
;
; Per-user install: no admin rights, %LOCALAPPDATA%\Programs\BlueV8 SavvyCAN, so the default capture folder
; (captures\ next to SavvyCAN.exe) stays writable. Upgrades install into the recorded folder.
; Uninstall deletes only the files this installer put there (the list is generated from SHA256SUMS.txt) and
; then removes folders only if empty: captures\, settings, saved R2 key and upload records are never touched.
; Never contains PCANBasic.dll or any PEAK driver: the app's System Readiness check points to PEAK's setup.
;
; Defines (makensis /D): SrcDir (package folder), OutDir, AppVer (x.x.x.x), AppLabel (V242.<build number>, the
; version shown everywhere, issue #22), Commit (short SHA),
; InfoFile (README with UTF-8 BOM), UninstallList (generated .nsh of Delete/RMDir lines).

!ifndef SrcDir
  !error "SrcDir is required"
!endif
!ifndef OutDir
  !error "OutDir is required"
!endif
!ifndef InfoFile
  !error "InfoFile is required"
!endif
!ifndef UninstallList
  !error "UninstallList is required"
!endif
!ifndef AppVer
  !define AppVer "0.0.0.0"
!endif
!ifndef AppLabel
  !define AppLabel "V${AppVer}"
!endif
!ifndef Commit
  !define Commit "local"
!endif

!define AppName "BlueV8 SavvyCAN"
!define UninstKey "Software\Microsoft\Windows\CurrentVersion\Uninstall\BlueV8 SavvyCAN"
!define AppKey "Software\BlueV8\SavvyCAN Installer"

Unicode true
ManifestDPIAware true
SetCompressor /SOLID lzma
RequestExecutionLevel user
Name "${AppName}"
OutFile "${OutDir}\BlueV8-Setup-x64.exe"
InstallDir "$LOCALAPPDATA\Programs\BlueV8 SavvyCAN"
InstallDirRegKey HKCU "${AppKey}" "InstallDir"
BrandingText "${AppName} ${AppLabel} (${Commit})"

VIProductVersion "${AppVer}"
VIAddVersionKey "ProductName" "${AppName}"
VIAddVersionKey "ProductVersion" "${AppLabel} (${Commit})"
VIAddVersionKey "FileVersion" "${AppVer}"
VIAddVersionKey "FileDescription" "${AppName} setup"
VIAddVersionKey "CompanyName" "BlueV8"
VIAddVersionKey "LegalCopyright" "BlueV8"

!include "MUI2.nsh"
!include "x64.nsh"

!define MUI_ABORTWARNING
; The README is shown for information, not as a license to accept.
!define MUI_LICENSEPAGE_BUTTON "$(^NextBtn)"
!define MUI_LICENSEPAGE_TEXT_TOP "Please read before installing."
!define MUI_LICENSEPAGE_TEXT_BOTTOM "Press Next to continue."
!insertmacro MUI_PAGE_LICENSE "${InfoFile}"
!insertmacro MUI_PAGE_COMPONENTS
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES
!define MUI_FINISHPAGE_RUN "$INSTDIR\SavvyCAN.exe"
!define MUI_FINISHPAGE_RUN_TEXT "Start ${AppName}"
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_LANGUAGE "English"

Function .onInit
  ${IfNot} ${RunningX64}
    MessageBox MB_ICONSTOP "${AppName} needs 64-bit Windows." /SD IDOK
    Abort
  ${EndIf}
  SetShellVarContext current
FunctionEnd

Function un.onInit
  SetShellVarContext current
FunctionEnd

Section "${AppName}" SecApp
  SectionIn RO
  SetOutPath "$INSTDIR"
  SetOverwrite on
  AllowSkipFiles off
  File /r "${SrcDir}\*.*"
  WriteUninstaller "$INSTDIR\uninstall.exe"
  CreateDirectory "$SMPROGRAMS\${AppName}"
  CreateShortcut "$SMPROGRAMS\${AppName}\${AppName}.lnk" "$INSTDIR\SavvyCAN.exe" "" "$INSTDIR\SavvyCAN.exe" 0
  CreateShortcut "$SMPROGRAMS\${AppName}\Uninstall ${AppName}.lnk" "$INSTDIR\uninstall.exe"
  WriteRegStr HKCU "${AppKey}" "InstallDir" "$INSTDIR"
  WriteRegStr HKCU "${UninstKey}" "DisplayName" "${AppName}"
  WriteRegStr HKCU "${UninstKey}" "DisplayVersion" "${AppLabel} (${Commit})"
  WriteRegStr HKCU "${UninstKey}" "Publisher" "BlueV8"
  WriteRegStr HKCU "${UninstKey}" "InstallLocation" "$INSTDIR"
  WriteRegStr HKCU "${UninstKey}" "DisplayIcon" "$INSTDIR\SavvyCAN.exe"
  WriteRegStr HKCU "${UninstKey}" "UninstallString" '"$INSTDIR\uninstall.exe"'
  WriteRegStr HKCU "${UninstKey}" "QuietUninstallString" '"$INSTDIR\uninstall.exe" /S'
  WriteRegDWORD HKCU "${UninstKey}" "NoModify" 1
  WriteRegDWORD HKCU "${UninstKey}" "NoRepair" 1
SectionEnd

Section "Desktop shortcut" SecDesktop
  CreateShortcut "$DESKTOP\${AppName}.lnk" "$INSTDIR\SavvyCAN.exe" "" "$INSTDIR\SavvyCAN.exe" 0
SectionEnd

Section "Uninstall"
  ; Only what this installer shipped; RMDir without /r leaves any folder that still holds user files.
  !include "${UninstallList}"
  Delete "$INSTDIR\uninstall.exe"
  RMDir "$INSTDIR"
  Delete "$DESKTOP\${AppName}.lnk"
  Delete "$SMPROGRAMS\${AppName}\${AppName}.lnk"
  Delete "$SMPROGRAMS\${AppName}\Uninstall ${AppName}.lnk"
  RMDir "$SMPROGRAMS\${AppName}"
  DeleteRegKey HKCU "${UninstKey}"
  DeleteRegKey HKCU "${AppKey}"
SectionEnd
