Unicode true
!include MUI2.nsh
!include FileFunc.nsh
!include LogicLib.nsh
!define APP "SID Player"
!define UNKEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\SIDPlayer"
Name "${APP}"
OutFile "..\out\SID-Player-Setup.exe"
InstallDir "$LOCALAPPDATA\Programs\SID Player"
RequestExecutionLevel user
SetCompressor /SOLID lzma
BrandingText "SID Player ${VERSION}"
VIProductVersion "${VERSION}.0"
VIAddVersionKey /LANG=1042 "ProductName" "${APP}"
VIAddVersionKey /LANG=1042 "FileDescription" "SID Player 설치"
VIAddVersionKey /LANG=1042 "FileVersion" "${VERSION}"
VIAddVersionKey /LANG=1042 "CompanyName" "SID"
VIAddVersionKey /LANG=1042 "LegalCopyright" "SID"
!define MUI_ICON "..\assets\app.ico"
!define MUI_UNICON "..\assets\app.ico"
!define MUI_FINISHPAGE_RUN "$INSTDIR\SID Player.exe"
!define MUI_FINISHPAGE_RUN_TEXT "SID Player 실행"
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_LANGUAGE "Korean"

!macro CloseApp UN
Function ${UN}CloseApp
  StrCpy $1 0
  ${Do}
    FindWindow $0 "SIDPlayerMain"
    ${If} $0 <> 0
      SendMessage $0 ${WM_CLOSE} 0 0 /TIMEOUT=2000
    ${EndIf}
    ${IfNot} ${FileExists} "$INSTDIR\SID Player.exe"
      ${ExitDo}
    ${EndIf}
    ClearErrors
    FileOpen $2 "$INSTDIR\SID Player.exe" a
    ${IfNot} ${Errors}
      FileClose $2
      ${ExitDo}
    ${EndIf}
    Sleep 500
    IntOp $1 $1 + 1
  ${LoopUntil} $1 > 40
FunctionEnd
!macroend
!insertmacro CloseApp ""
!insertmacro CloseApp "un."

Section
  Call CloseApp
  SetOutPath "$INSTDIR"
  File "..\dist\*.*"
  File "..\LICENSES.txt"
  WriteUninstaller "$INSTDIR\uninstall.exe"
  CreateShortcut "$SMPROGRAMS\SID Player.lnk" "$INSTDIR\SID Player.exe"
  ${GetParameters} $R0
  ClearErrors
  ${GetOptions} $R0 "/UPDATE" $R1
  ${If} ${Errors}
    CreateShortcut "$DESKTOP\SID Player.lnk" "$INSTDIR\SID Player.exe"
  ${EndIf}
  WriteRegStr HKCU "${UNKEY}" "DisplayName" "${APP}"
  WriteRegStr HKCU "${UNKEY}" "DisplayVersion" "${VERSION}"
  WriteRegStr HKCU "${UNKEY}" "Publisher" "SID"
  WriteRegStr HKCU "${UNKEY}" "DisplayIcon" "$INSTDIR\SID Player.exe"
  WriteRegStr HKCU "${UNKEY}" "UninstallString" '"$INSTDIR\uninstall.exe"'
  WriteRegStr HKCU "${UNKEY}" "QuietUninstallString" '"$INSTDIR\uninstall.exe" /S'
  WriteRegDWORD HKCU "${UNKEY}" "NoModify" 1
  WriteRegDWORD HKCU "${UNKEY}" "NoRepair" 1
  ; 새로 설치할 때 지원하는 영상파일을 자동으로 연결
  ClearErrors
  ${GetOptions} $R0 "/UPDATE" $R1
  ${If} ${Errors}
    ExecWait '"$INSTDIR\SID Player.exe" --register-types'
  ${EndIf}
  ; 폴더 오른쪽 클릭 → SID Player로 재생, 동영상 → 연결 프로그램
  WriteRegStr HKCU "Software\Classes\Directory\shell\SIDPlayer" "" "SID Player로 재생"
  WriteRegStr HKCU "Software\Classes\Directory\shell\SIDPlayer" "Icon" '"$INSTDIR\SID Player.exe"'
  WriteRegStr HKCU "Software\Classes\Directory\shell\SIDPlayer\command" "" '"$INSTDIR\SID Player.exe" "%1"'
  WriteRegStr HKCU "Software\Classes\Applications\SID Player.exe" "FriendlyAppName" "SID Player"
  WriteRegStr HKCU "Software\Classes\Applications\SID Player.exe\shell\open\command" "" '"$INSTDIR\SID Player.exe" "%1"'
  !macro Ext E
    WriteRegStr HKCU "Software\Classes\${E}\OpenWithList\SID Player.exe" "" ""
  !macroend
  !insertmacro Ext ".png"
  !insertmacro Ext ".jpg"
  !insertmacro Ext ".tga"
  !insertmacro Ext ".tif"
  ClearErrors
  ${GetOptions} $R0 "/UPDATE" $R1
  ${IfNot} ${Errors}
    Exec '"$INSTDIR\SID Player.exe"'
  ${EndIf}
SectionEnd

Section "Uninstall"
  Call un.CloseApp
  ExecWait '"$INSTDIR\SID Player.exe" --unregister-types'
  Delete "$INSTDIR\*.exe"
  Delete "$INSTDIR\*.dll"
  Delete "$INSTDIR\LICENSES.txt"
  RMDir "$INSTDIR"
  Delete "$SMPROGRAMS\SID Player.lnk"
  Delete "$DESKTOP\SID Player.lnk"
  DeleteRegKey HKCU "${UNKEY}"
  DeleteRegKey HKCU "Software\Classes\Directory\shell\SIDPlayer"
  DeleteRegKey HKCU "Software\Classes\Applications\SID Player.exe"
SectionEnd
