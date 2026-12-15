; LazyCoder Windows installer (10/11) — branded dark-glass NSIS/MUI2 UI.
; Build (CI): makensis /DDISTDIR=<windeployqt output dir> /DVERSION=<x.y.z> packaging\windows\LazyCoder.nsi
Unicode true

!include MUI2.nsh
!include nsDialogs.nsh
!include LogicLib.nsh
!include WinVer.nsh
!include x64.nsh

!ifndef VERSION
  !define VERSION "0.10.1"
!endif
!ifndef DISTDIR
  !define DISTDIR "..\..\build\Release"
!endif
!ifndef OUTFILE
  !define OUTFILE "LazyCoder-${VERSION}-windows-x64-setup.exe"
!endif

Name "LazyCoder"
OutFile "${OUTFILE}"
InstallDir "$LOCALAPPDATA\Programs\LazyCoder"
InstallDirRegKey HKCU "Software\LazyCoder" "InstallDir"
RequestExecutionLevel user
SetCompressor /SOLID lzma
BrandingText "LazyChat — your AI, your workflow, without limits"

; --- Glass-dark MUI theme (matches the app: #17181C surfaces, violet accents) ---
!define MUI_ABORTWARNING
!define MUI_ICON "${__FILEDIR__}\lazycoder.ico"
!define MUI_UNICON "${__FILEDIR__}\lazycoder.ico"
!define MUI_HEADERIMAGE
!define MUI_HEADERIMAGE_BITMAP "${__FILEDIR__}\header.bmp"
!define MUI_HEADERIMAGE_BITMAP_NOSTRETCH
!define MUI_BGCOLOR "17181C"
!define MUI_TEXTCOLOR "F4F4F6"
!define MUI_FINISHPAGE_TITLE "LazyCoder is installed"
!define MUI_WELCOMEPAGE_TITLE "Welcome to LazyCoder"
!define MUI_WELCOMEPAGE_TEXT "LazyCoder is a local-first AI coding workspace for Windows 10 and 11.$\r$\n$\r$\nFree unlimited models (Muse Ember 1.1, SubQ Savant 1.4) are built in — no account or API key needed to start.$\r$\n$\r$\nClick Next to continue."

Var TermsCheckBox
Var TermsNextEnabled

Function TermsPageCreate
  nsDialogs::Create 1018
  Pop $0
  ${If} $0 == error
    Abort
  ${EndIf}

  ${NSD_CreateLabel} 0 0 100% 26u "Before you install, please review and accept our legal terms."
  Pop $0
  ${NSD_CreateLabel} 0 14u 100% 52u "In short: do not abuse the Service, and we do not store your prompts or train models on your data. Your code stays on your machine except for requests you send to the model provider you choose."
  Pop $0
  ${NSD_CreateButton} 0 34u 48% 12u "Read Terms && Conditions"
  Pop $0
  ${NSD_OnClick} $0 TermsOpenTerms
  ${NSD_CreateButton} 52% 34u 48% 12u "Read Privacy Policy"
  Pop $0
  ${NSD_OnClick} $0 TermsOpenPrivacy
  ${NSD_CreateCheckBox} 0 54u 100% 12u "I have read and agree to the Terms && Conditions and the Privacy Policy."
  Pop $TermsCheckBox
  ${NSD_OnChange} $TermsCheckBox TermsToggleNext

  ${NSD_CreateLabel} 0 72u 100% 20u "You must accept to continue with the installation."
  Pop $0
  ; Next stays disabled until the box is checked.
  GetDlgItem $0 $HWNDPARENT 1
  ${If} $0 <> 0
    EnableWindow $0 0
  ${EndIf}
  nsDialogs::Show
FunctionEnd

Function TermsToggleNext
  Pop $0
  ${NSD_GetState} $TermsCheckBox $1
  ; MUI primary button (IDOK=1) lives on the outer MUI dialog.
  GetDlgItem $2 $HWNDPARENT 1
  ${If} $2 <> 0
    ${If} $1 == ${BST_CHECKED}
      EnableWindow $2 1
    ${Else}
      EnableWindow $2 0
    ${EndIf}
  ${EndIf}
FunctionEnd

Function TermsPageLeave
  ${NSD_GetState} $TermsCheckBox $0
  ${If} $0 != ${BST_CHECKED}
    MessageBox MB_ICONEXCLAMATION|MB_OK "Please tick the box to accept the Terms & Conditions and the Privacy Policy before continuing."
    Abort
  ${EndIf}
FunctionEnd

Function TermsOpenTerms
  ExecShell "open" "https://lazychat.lazyconverter.space/terms"
FunctionEnd

Function TermsOpenPrivacy
  ExecShell "open" "https://lazychat.lazyconverter.space/privacy"
FunctionEnd

Function .onInit
  ${IfNot} ${AtLeastWin10}
    MessageBox MB_ICONSTOP "LazyCoder requires Windows 10 (1809+) or Windows 11.$\r$\nWindows XP, Vista, 7, 8 and 8.1 are not supported."
    Abort
  ${EndIf}
  ${If} ${RunningX64}
    SetRegView 64
  ${EndIf}
FunctionEnd

!insertmacro MUI_PAGE_WELCOME
Page custom TermsPageCreate TermsPageLeave
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES
!define MUI_FINISHPAGE_RUN "$INSTDIR\lazycoder.exe"
!define MUI_FINISHPAGE_RUN_TEXT "Launch LazyCoder"
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES

; --- Installer section ---
Section "LazyCoder" SEC_MAIN
  SetOutPath "$INSTDIR"
  File /r "${DISTDIR}\*.*"

  CreateDirectory "$SMPROGRAMS\LazyCoder"
  CreateShortcut "$SMPROGRAMS\LazyCoder\LazyCoder.lnk" "$INSTDIR\lazycoder.exe" "" "$INSTDIR\lazycoder.exe" 0
  CreateShortcut "$DESKTOP\LazyCoder.lnk" "$INSTDIR\lazycoder.exe" "" "$INSTDIR\lazycoder.exe" 0

  WriteUninstaller "$INSTDIR\uninstall.exe"
  WriteRegStr HKCU "Software\LazyCoder" "InstallDir" "$INSTDIR"
  WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\LazyCoder" "DisplayName" "LazyCoder"
  WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\LazyCoder" "DisplayVersion" "${VERSION}"
  WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\LazyCoder" "Publisher" "LazyChat"
  WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\LazyCoder" "UninstallString" '"$INSTDIR\uninstall.exe"'
  WriteRegStr HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\LazyCoder" "QuietUninstallString" '"$INSTDIR\uninstall.exe" /S'
  WriteRegDWORD HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\LazyCoder" "NoModify" 1
  WriteRegDWORD HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\LazyCoder" "NoRepair" 1
SectionEnd

Section "Uninstall"
  Delete "$DESKTOP\LazyCoder.lnk"
  Delete "$SMPROGRAMS\LazyCoder\LazyCoder.lnk"
  RMDir "$SMPROGRAMS\LazyCoder"
  DeleteRegKey HKCU "Software\Microsoft\Windows\CurrentVersion\Uninstall\LazyCoder"
  DeleteRegKey HKCU "Software\LazyCoder"
  ; Program files only — your data in %APPDATA%\LazyCoder is kept.
  RMDir /r "$INSTDIR"
SectionEnd
