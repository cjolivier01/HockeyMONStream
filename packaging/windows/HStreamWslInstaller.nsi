Unicode True
RequestExecutionLevel user
SetCompressor /SOLID lzma
SetCompressorDictSize 32

!include "MUI2.nsh"
!include "FileFunc.nsh"
!include "LogicLib.nsh"
!include "nsDialogs.nsh"
!include "x64.nsh"

!define PRODUCT_NAME "HStream"
!define PRODUCT_PUBLISHER "HStream"
!define PRODUCT_WEB_SITE "https://github.com/${REPOSITORY}"
!define PRODUCT_UNINST_KEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\HStreamWSL"
; WSLg owns Programs\HStream for Linux .desktop entries and periodically
; reconciles that directory. Keep Windows-managed shortcuts elsewhere so its
; reconciliation cannot delete them after installation.
!define START_MENU_FOLDER "HStream Tools"
!define MUI_ICON "${ICON_FILE}"
!define MUI_UNICON "${ICON_FILE}"
!define MUI_ABORTWARNING

; Which DeepStream release to ask for is stated by the HStream package this
; installer downloads, in its Depends field. scripts/make_windows_installer.sh
; --hstream-deb reads it from that package with the bundled Linux helper and
; defines the four DEEPSTREAM_* symbols; built without the package, the texts
; name no release. No release is written in this file.
!ifdef DEEPSTREAM_RELEASE
  !ifndef DEEPSTREAM_PACKAGE
    !error "DEEPSTREAM_RELEASE needs DEEPSTREAM_PACKAGE, DEEPSTREAM_MIN_VERSION and DEEPSTREAM_MAX_VERSION."
  !endif
  !ifndef DEEPSTREAM_MIN_VERSION
    !error "DEEPSTREAM_RELEASE needs DEEPSTREAM_PACKAGE, DEEPSTREAM_MIN_VERSION and DEEPSTREAM_MAX_VERSION."
  !endif
  !ifndef DEEPSTREAM_MAX_VERSION
    !error "DEEPSTREAM_RELEASE needs DEEPSTREAM_PACKAGE, DEEPSTREAM_MIN_VERSION and DEEPSTREAM_MAX_VERSION."
  !endif
  !define DEEPSTREAM_SELECT_TEXT "Select NVIDIA DeepStream ${DEEPSTREAM_RELEASE} for AMD64: package ${DEEPSTREAM_PACKAGE}, version ${DEEPSTREAM_MIN_VERSION} or newer and below ${DEEPSTREAM_MAX_VERSION}. It remains local and is not embedded or uploaded."
  !define DEEPSTREAM_MISSING_TEXT "Select the DeepStream ${DEEPSTREAM_RELEASE} Debian package that HStream ${VERSION_TAG} requires."
  !define DEEPSTREAM_RELEASE_ARGUMENT ' -DeepStreamRelease "${DEEPSTREAM_RELEASE}"'
!else
  !define DEEPSTREAM_SELECT_TEXT "Select NVIDIA DeepStream for AMD64 in the release that HStream ${VERSION_TAG} requires. The HStream package of that release states which DeepStream release it needs. It remains local and is not embedded or uploaded."
  !define DEEPSTREAM_MISSING_TEXT "Select the DeepStream Debian package that HStream ${VERSION_TAG} requires."
  !define DEEPSTREAM_RELEASE_ARGUMENT ""
!endif

Name "${PRODUCT_NAME} ${VERSION_TAG}"
OutFile "${OUTPUT_FILE}"
Icon "${ICON_FILE}"
UninstallIcon "${ICON_FILE}"
InstallDir "$LOCALAPPDATA\Programs\HStream"
InstallDirRegKey HKCU "Software\HStream" "InstallDir"
BrandingText "HStream Windows/WSL Bootstrapper"
ShowInstDetails show
ShowUninstDetails show

VIProductVersion "${PACKAGE_VERSION}.0"
VIAddVersionKey /LANG=1033 "ProductName" "HStream Windows/WSL Bootstrapper"
VIAddVersionKey /LANG=1033 "CompanyName" "HStream"
VIAddVersionKey /LANG=1033 "FileDescription" "Installs HStream into a dedicated WSL 2 distribution"
VIAddVersionKey /LANG=1033 "FileVersion" "${PACKAGE_VERSION}.0"
VIAddVersionKey /LANG=1033 "ProductVersion" "${PACKAGE_VERSION}.0"
VIAddVersionKey /LANG=1033 "LegalCopyright" "HStream contributors"

Var DeepStreamDeb
Var DeepStreamInput
Var Dialog
Var ElevatedPowerShellExe
Var ExitCode
Var PowerShellExe
Var RemoveLegacyShortcuts

!insertmacro MUI_PAGE_WELCOME
Page custom DeepStreamPage DeepStreamPageLeave
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES
!define MUI_FINISHPAGE_LINK "Open the HStream release page"
!define MUI_FINISHPAGE_LINK_LOCATION "https://github.com/${REPOSITORY}/releases/tag/${VERSION_TAG}"
!insertmacro MUI_PAGE_FINISH

!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES

!insertmacro MUI_LANGUAGE "English"

Function .onInit
  SetRegView 64
  StrCpy $PowerShellExe "$WINDIR\Sysnative\WindowsPowerShell\v1.0\powershell.exe"
  IfFileExists "$PowerShellExe" +2 0
    StrCpy $PowerShellExe "$WINDIR\System32\WindowsPowerShell\v1.0\powershell.exe"
  ; ShellExecute's 64-bit UAC broker cannot resolve the Sysnative alias that
  ; the 32-bit installer uses for direct child processes.
  StrCpy $ElevatedPowerShellExe "$WINDIR\System32\WindowsPowerShell\v1.0\powershell.exe"
  ReadRegStr $0 HKCU "${PRODUCT_UNINST_KEY}" "ShortcutFolder"
  ${If} $0 == ""
    ReadRegStr $0 HKCU "${PRODUCT_UNINST_KEY}" "UninstallString"
    ${If} $0 != ""
      StrCpy $RemoveLegacyShortcuts "1"
    ${EndIf}
  ${EndIf}
  ${GetParameters} $0
  ${GetOptions} $0 "/DEEPSTREAM_DEB=" $DeepStreamDeb
FunctionEnd

Function un.onInit
  SetRegView 64
  StrCpy $PowerShellExe "$WINDIR\Sysnative\WindowsPowerShell\v1.0\powershell.exe"
  IfFileExists "$PowerShellExe" +2 0
    StrCpy $PowerShellExe "$WINDIR\System32\WindowsPowerShell\v1.0\powershell.exe"
  ReadRegStr $0 HKCU "${PRODUCT_UNINST_KEY}" "ShortcutFolder"
  ${If} $0 == ""
    StrCpy $RemoveLegacyShortcuts "1"
  ${EndIf}
FunctionEnd

Function DeepStreamPage
  nsDialogs::Create 1018
  Pop $Dialog
  ${If} $Dialog == error
    Abort
  ${EndIf}

  ; Tall enough for four lines: the text without a release is the longer one.
  ${NSD_CreateLabel} 0 0 100% 38u "${DEEPSTREAM_SELECT_TEXT}"
  Pop $0
  ${NSD_CreateFileRequest} 0 42u 77% 13u "$DeepStreamDeb"
  Pop $DeepStreamInput
  ${NSD_CreateBrowseButton} 80% 41u 20% 15u "Browse..."
  Pop $0
  ${NSD_OnClick} $0 SelectDeepStreamDeb
  ${NSD_CreateLabel} 0 67u 100% 52u "The bootstrapper downloads and verifies Canonical Ubuntu 24.04 and HStream ${VERSION_TAG}, creates a dedicated HStream WSL 2 distribution, and then installs this local NVIDIA package. Expect several gigabytes of downloads and installed dependencies."
  Pop $0
  nsDialogs::Show
FunctionEnd

Function SelectDeepStreamDeb
  nsDialogs::SelectFileDialog open "$DeepStreamDeb" "Debian packages (*.deb)|*.deb|All files (*.*)|*.*"
  Pop $0
  ${If} $0 != error
    StrCpy $DeepStreamDeb $0
    ${NSD_SetText} $DeepStreamInput $DeepStreamDeb
  ${EndIf}
FunctionEnd

Function DeepStreamPageLeave
  ${NSD_GetText} $DeepStreamInput $DeepStreamDeb
  ${If} $DeepStreamDeb == ""
    MessageBox MB_ICONEXCLAMATION|MB_OK "${DEEPSTREAM_MISSING_TEXT}"
    Abort
  ${EndIf}
  IfFileExists "$DeepStreamDeb" +3 0
    MessageBox MB_ICONEXCLAMATION|MB_OK "The selected DeepStream package does not exist."
    Abort
FunctionEnd

Function RunHStreamProvisioning
  nsExec::ExecToLog '"$PowerShellExe" -NoLogo -NoProfile -ExecutionPolicy Bypass -File "$INSTDIR\hstream-wsl.ps1" -Action Install -VersionTag "${VERSION_TAG}" -Repository "${REPOSITORY}" -DistroName "HStream" -DeepStreamDeb "$DeepStreamDeb"${DEEPSTREAM_RELEASE_ARGUMENT}'
  Pop $ExitCode
FunctionEnd

Section "HStream WSL environment" SEC_MAIN
  ; LICENSING.md, installed below, names these three licence texts by their
  ; paths in the repository.  Each is installed under that path beside it.
  SetOutPath "$INSTDIR\third_party"
  File "${PROJECT_ROOT}/third_party/DeepStream-Yolo-LICENSE.txt"
  File "${PROJECT_ROOT}/third_party/DeepStream-samples-MIT.txt"
  SetOutPath "$INSTDIR\third_party\deepstream"
  File "${PROJECT_ROOT}/third_party/deepstream/LICENSE"
  SetOutPath "$INSTDIR"
  File "${PROJECT_ROOT}/LICENSE.md"
  File "${PROJECT_ROOT}/LICENSING.md"
  File /oname=hstream-wsl.ps1 "${POWERSHELL_SOURCE}"
  File /oname=install-hstream-deb "${LINUX_INSTALLER_SOURCE}"
  File /oname=hstream.ico "${ICON_FILE}"
  WriteUninstaller "$INSTDIR\Uninstall.exe"

  DetailPrint "Provisioning the dedicated HStream WSL 2 distribution..."
  Call RunHStreamProvisioning
  ${If} $ExitCode == "1701"
    DetailPrint "Requesting administrator approval for Windows WSL prerequisites..."
    StrCpy $ExitCode "elevation-launch-failed"
    ClearErrors
    ${DisableX64FSRedirection}
    ExecShellWait "runas" "$ElevatedPowerShellExe" `-NoLogo -NoProfile -ExecutionPolicy Bypass -Command "& { param([string]$$p); $$b=[IO.File]::ReadAllBytes($$p); $$a=[Security.Cryptography.SHA256]::Create(); try { $$h=([BitConverter]::ToString($$a.ComputeHash($$b))).Replace('-','') } finally { $$a.Dispose() }; if ($$h -cne '${POWERSHELL_SHA256}') { exit 86 }; & ([ScriptBlock]::Create([Text.Encoding]::UTF8.GetString($$b))) -Action EnsureWslMachine }" "$INSTDIR\hstream-wsl.ps1"` SW_SHOW $ExitCode
    ${EnableX64FSRedirection}
    ${If} ${Errors}
      StrCpy $ExitCode "elevation-launch-failed"
    ${EndIf}
    ${If} $ExitCode == "0"
      Call RunHStreamProvisioning
    ${EndIf}
  ${EndIf}
  ${If} $ExitCode == "3010"
    SetRebootFlag true
    MessageBox MB_ICONINFORMATION|MB_OK "Windows enabled WSL components. Restart Windows, then run this installer again to finish installing HStream."
  ${ElseIf} $ExitCode != "0"
    SetErrorLevel 1
    MessageBox MB_ICONSTOP|MB_OK "HStream provisioning failed with exit code $ExitCode. Review the installation details above and %LOCALAPPDATA%\HStream\installer.log."
    Abort
  ${Else}
    ${If} $RemoveLegacyShortcuts == "1"
      ; Delete only the links owned by older installers. WSLg owns this folder.
      Delete "$SMPROGRAMS\HStream\HStream UI.lnk"
      Delete "$SMPROGRAMS\HStream\HStream Shell.lnk"
      Delete "$SMPROGRAMS\HStream\Games.lnk"
      Delete "$SMPROGRAMS\HStream\Output.lnk"
    ${EndIf}
    CreateDirectory "$SMPROGRAMS\${START_MENU_FOLDER}"
    CreateShortcut "$SMPROGRAMS\${START_MENU_FOLDER}\HStream UI.lnk" "$WINDIR\System32\WindowsPowerShell\v1.0\powershell.exe" '-NoLogo -NoProfile -ExecutionPolicy Bypass -File "$INSTDIR\hstream-wsl.ps1" -Action Launch -DistroName "HStream"' "$INSTDIR\hstream.ico"
    CreateShortcut "$SMPROGRAMS\${START_MENU_FOLDER}\HStream Shell.lnk" "$WINDIR\System32\wsl.exe" '-d HStream --cd /home/hstream' "$INSTDIR\hstream.ico"
    CreateShortcut "$SMPROGRAMS\${START_MENU_FOLDER}\Games.lnk" "$WINDIR\explorer.exe" '"\\wsl.localhost\HStream\home\hstream\Videos"' "$INSTDIR\hstream.ico"
    CreateShortcut "$SMPROGRAMS\${START_MENU_FOLDER}\Output.lnk" "$WINDIR\explorer.exe" '"\\wsl.localhost\HStream\home\hstream\hstream_output"' "$INSTDIR\hstream.ico"
  ${EndIf}

  WriteRegStr HKCU "Software\HStream" "InstallDir" "$INSTDIR"
  WriteRegStr HKCU "${PRODUCT_UNINST_KEY}" "DisplayName" "HStream ${VERSION_TAG} (WSL)"
  WriteRegStr HKCU "${PRODUCT_UNINST_KEY}" "DisplayIcon" "$INSTDIR\hstream.ico"
  WriteRegStr HKCU "${PRODUCT_UNINST_KEY}" "DisplayVersion" "${PACKAGE_VERSION}"
  WriteRegStr HKCU "${PRODUCT_UNINST_KEY}" "Publisher" "${PRODUCT_PUBLISHER}"
  WriteRegStr HKCU "${PRODUCT_UNINST_KEY}" "URLInfoAbout" "${PRODUCT_WEB_SITE}"
  WriteRegStr HKCU "${PRODUCT_UNINST_KEY}" "UninstallString" '"$INSTDIR\Uninstall.exe"'
  WriteRegStr HKCU "${PRODUCT_UNINST_KEY}" "ShortcutFolder" "${START_MENU_FOLDER}"
  WriteRegDWORD HKCU "${PRODUCT_UNINST_KEY}" "NoModify" 1
  WriteRegDWORD HKCU "${PRODUCT_UNINST_KEY}" "NoRepair" 1
SectionEnd

Section "Uninstall"
  MessageBox MB_ICONQUESTION|MB_YESNO|MB_DEFBUTTON2 "Also unregister the HStream WSL distribution? This permanently deletes its Linux filesystem, games, configuration, and output. Choose No to preserve all WSL data." IDNO PreserveDistro
  nsExec::ExecToLog '"$PowerShellExe" -NoLogo -NoProfile -ExecutionPolicy Bypass -File "$INSTDIR\hstream-wsl.ps1" -Action Unregister -DistroName "HStream"'
  Pop $ExitCode
  ${If} $ExitCode != "0"
    SetErrorLevel 1
    MessageBox MB_ICONSTOP|MB_OK "Unregistering the HStream WSL distribution failed with exit code $ExitCode. HStream was not removed; retry uninstall after resolving the WSL error."
    Abort
  ${EndIf}

PreserveDistro:
  ${If} $RemoveLegacyShortcuts == "1"
    Delete "$SMPROGRAMS\HStream\HStream UI.lnk"
    Delete "$SMPROGRAMS\HStream\HStream Shell.lnk"
    Delete "$SMPROGRAMS\HStream\Games.lnk"
    Delete "$SMPROGRAMS\HStream\Output.lnk"
  ${EndIf}
  Delete "$SMPROGRAMS\${START_MENU_FOLDER}\HStream UI.lnk"
  Delete "$SMPROGRAMS\${START_MENU_FOLDER}\HStream Shell.lnk"
  Delete "$SMPROGRAMS\${START_MENU_FOLDER}\Games.lnk"
  Delete "$SMPROGRAMS\${START_MENU_FOLDER}\Output.lnk"
  RMDir "$SMPROGRAMS\${START_MENU_FOLDER}"
  DeleteRegKey HKCU "${PRODUCT_UNINST_KEY}"
  DeleteRegKey HKCU "Software\HStream"
  Delete "$INSTDIR\hstream-wsl.ps1"
  Delete "$INSTDIR\install-hstream-deb"
  Delete "$INSTDIR\third_party\DeepStream-Yolo-LICENSE.txt"
  Delete "$INSTDIR\third_party\DeepStream-samples-MIT.txt"
  Delete "$INSTDIR\third_party\deepstream\LICENSE"
  RMDir "$INSTDIR\third_party\deepstream"
  RMDir "$INSTDIR\third_party"
  Delete "$INSTDIR\LICENSE.md"
  Delete "$INSTDIR\LICENSING.md"
  Delete "$INSTDIR\hstream.ico"
  Delete "$INSTDIR\Uninstall.exe"
  RMDir "$INSTDIR"
SectionEnd
