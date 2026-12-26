; EchoLRC Windows 安装包脚本（NSIS 3.x，Modern UI 2）
; 构建：makensis /INPUTCHARSET UTF8 packaging\windows\installer.nsi
; 依赖：dist-win\EchoLRC 由 scripts/windows/stage.ps1 生成
!include "MUI2.nsh"
!define ROOT ${__FILEDIR__}\..\..
!include "FileFunc.nsh"
!include "LogicLib.nsh"

!define APP_NAME "EchoLRC"
!define APP_VERSION "0.6.5.1"
!define APP_PUBLISHER "lymemm"
!define APP_URL "https://github.com/lymemm"
!define UNINST_KEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\EchoLRC"

Name "${APP_NAME}"
OutFile "${ROOT}\dist-win\EchoLRC-${APP_VERSION}-win64-setup.exe"
; 安装到 Program Files 并默认申请管理员权限（UAC 提权），避免普通权限无法写入受保护目录
InstallDir "$PROGRAMFILES64\EchoLRC"
InstallDirRegKey HKLM "Software\EchoLRC" "InstallDir"
RequestExecutionLevel admin
Unicode true
SetCompressor /SOLID lzma
SetCompressorDictSize 64
BrandingText "EchoLRC · 离线音频转文字与歌词生成"

VIProductVersion "0.6.5.1"
VIAddVersionKey "ProductName" "EchoLRC"
VIAddVersionKey "CompanyName" "lymemm"
VIAddVersionKey "ProductVersion" "${APP_VERSION}"
VIAddVersionKey "FileVersion" "${APP_VERSION}"
VIAddVersionKey "FileDescription" "EchoLRC offline audio transcription and lyric generation"
VIAddVersionKey "LegalCopyright" "GPL-3.0-or-later"

!define MUI_ICON "${ROOT}\resources\windows\app.ico"
!define MUI_UNICON "${ROOT}\resources\windows\app.ico"
!define MUI_ABORTWARNING
!define MUI_FINISHPAGE_RUN "$INSTDIR\EchoLRC.exe"
!define MUI_FINISHPAGE_SHOWREADME "$INSTDIR\README.md"
!define MUI_FINISHPAGE_SHOWREADME_TEXT "查看使用说明 (README)"
!define MUI_FINISHPAGE_SHOWREADME_NOTCHECKED

!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_LICENSE "${ROOT}\LICENSE"
!insertmacro MUI_PAGE_COMPONENTS
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH

!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES

!insertmacro MUI_LANGUAGE "SimpChinese"
!insertmacro MUI_LANGUAGE "English"

LangString DESC_SecApp ${LANG_SIMPCHINESE} "EchoLRC 桌面应用（Qt 界面 + 内置 Qwen3-ASR-0.6B Q8_0 本地识别，VAD 句级时间；whisper.cpp 可选）。完全离线，无需网络。"
LangString DESC_SecApp ${LANG_ENGLISH} "EchoLRC desktop application (Qt UI + built-in Qwen3-ASR-0.6B Q8_0 local inference with VAD sentence timing; whisper.cpp optional). Fully offline."
LangString DESC_SecModel ${LANG_SIMPCHINESE} "内置 Qwen3-ASR-0.6B Q8_0（约 811 MiB）、Silero VAD（约 1.2 MB）与 whisper tiny Q5_1（约 31 MB）回退模型。"
LangString DESC_SecModel ${LANG_ENGLISH} "Built-in Qwen3-ASR-0.6B Q8_0 (~811 MiB), Silero VAD (~1.2 MB) and the whisper tiny Q5_1 fallback (~31 MB)."
LangString DESC_SecFFmpeg ${LANG_SIMPCHINESE} "内置 FFmpeg（GPL 共享构建），用于 MP3/WAV/FLAC/M4A 解码与 16kHz 单声道标准化。"
LangString DESC_SecFFmpeg ${LANG_ENGLISH} "Bundled FFmpeg (GPL shared build) for decoding MP3/WAV/FLAC/M4A into 16 kHz mono PCM."
LangString DESC_SecCli ${LANG_SIMPCHINESE} "命令行工具 echolrc-cli：批量识别、导出 LRC/SRT/VTT/TXT、写入 MP3 内嵌歌词。"
LangString DESC_SecCli ${LANG_ENGLISH} "Command-line tool echolrc-cli: batch transcription, LRC/SRT/VTT/TXT export and MP3 ID3v2 lyrics."
LangString DESC_SecDocs ${LANG_SIMPCHINESE} "使用说明与开源许可证。"
LangString DESC_SecDocs ${LANG_ENGLISH} "README and open-source licence notices."

Section "EchoLRC 桌面应用 (必需) / Desktop app (required)" SEC_APP
  SectionIn RO
  SetShellVarContext all
  SetOutPath "$INSTDIR"
  File /r "${ROOT}\dist-win\EchoLRC\*"
  WriteUninstaller "$INSTDIR\Uninstall.exe"
  CreateDirectory "$SMPROGRAMS\EchoLRC"
  CreateShortcut "$SMPROGRAMS\EchoLRC\EchoLRC.lnk" "$INSTDIR\EchoLRC.exe"
  CreateShortcut "$SMPROGRAMS\EchoLRC\卸载 EchoLRC.lnk" "$INSTDIR\Uninstall.exe"
  CreateShortcut "$DESKTOP\EchoLRC.lnk" "$INSTDIR\EchoLRC.exe"
  WriteRegStr HKLM "Software\EchoLRC" "InstallDir" "$INSTDIR"
  WriteRegStr HKLM "Software\EchoLRC" "Version" "${APP_VERSION}"
  ; 添加“用 EchoLRC 识别…”资源管理器右键菜单（所有用户）
  WriteRegStr HKLM "Software\Classes\*\shell\EchoLRC" "" "用 EchoLRC 离线识别"
  WriteRegStr HKLM "Software\Classes\*\shell\EchoLRC" "Icon" "$INSTDIR\EchoLRC.exe,0"
  WriteRegStr HKLM "Software\Classes\*\shell\EchoLRC\command" "" "`$\"$INSTDIR\EchoLRC.exe`$\" `$\"%1`$\""
SectionEnd

Section "内置模型 Qwen3-ASR Q8_0 + VAD (+ tiny) / Built-in models" SEC_MODEL
  SetOutPath "$INSTDIR\models"
  File "${ROOT}\resources\models\ggml-tiny-q5_1.bin"
SectionEnd

Section "内置 FFmpeg / Bundled FFmpeg" SEC_FFMPEG
  SetOutPath "$INSTDIR\ffmpeg\bin"
  File "${ROOT}\dist-win\EchoLRC\ffmpeg\bin\ffmpeg.exe"
  File "${ROOT}\dist-win\EchoLRC\ffmpeg\bin\ffprobe.exe"
  File "${ROOT}\dist-win\EchoLRC\ffmpeg\bin\*.dll"
  File "${ROOT}\dist-win\EchoLRC\ffmpeg\LICENSE.txt"
SectionEnd

Section "命令行工具 / CLI" SEC_CLI
  SetOutPath "$INSTDIR"
  File "${ROOT}\dist-win\EchoLRC\echolrc-cli.exe"
SectionEnd

Section "说明与许可证 / Docs" SEC_DOCS
  SetOutPath "$INSTDIR"
  File "${ROOT}\README.md"
  File "${ROOT}\README.zh-CN.md"
  File "${ROOT}\LICENSE"
  File "${ROOT}\THIRD_PARTY_NOTICES.md"
SectionEnd

!insertmacro MUI_FUNCTION_DESCRIPTION_BEGIN
  !insertmacro MUI_DESCRIPTION_TEXT ${SEC_APP} $(DESC_SecApp)
  !insertmacro MUI_DESCRIPTION_TEXT ${SEC_MODEL} $(DESC_SecModel)
  !insertmacro MUI_DESCRIPTION_TEXT ${SEC_FFMPEG} $(DESC_SecFFmpeg)
  !insertmacro MUI_DESCRIPTION_TEXT ${SEC_CLI} $(DESC_SecCli)
  !insertmacro MUI_DESCRIPTION_TEXT ${SEC_DOCS} $(DESC_SecDocs)
!insertmacro MUI_FUNCTION_DESCRIPTION_END

Section "Uninstall"
  SetShellVarContext all
  Delete "$DESKTOP\EchoLRC.lnk"
  Delete "$SMPROGRAMS\EchoLRC\EchoLRC.lnk"
  Delete "$SMPROGRAMS\EchoLRC\卸载 EchoLRC.lnk"
  RMDir "$SMPROGRAMS\EchoLRC"
  DeleteRegKey HKLM "Software\Classes\*\shell\EchoLRC"
  RMDir /r "$INSTDIR"
  DeleteRegKey HKLM "Software\EchoLRC"
  DeleteRegKey HKLM "${UNINST_KEY}"
SectionEnd

; 安装完成后写入卸载信息（估算大小）
Function .onInstSuccess
  WriteRegStr HKLM "${UNINST_KEY}" "DisplayName" "${APP_NAME}"
  WriteRegStr HKLM "${UNINST_KEY}" "DisplayVersion" "${APP_VERSION}"
  WriteRegStr HKLM "${UNINST_KEY}" "Publisher" "${APP_PUBLISHER}"
  WriteRegStr HKLM "${UNINST_KEY}" "URLInfoAbout" "${APP_URL}"
  WriteRegStr HKLM "${UNINST_KEY}" "UninstallString" "$\"$INSTDIR\Uninstall.exe$\""
  WriteRegStr HKLM "${UNINST_KEY}" "QuietUninstallString" "$\"$INSTDIR\Uninstall.exe$\" /S"
  WriteRegStr HKLM "${UNINST_KEY}" "InstallLocation" "$INSTDIR"
  WriteRegDWORD HKLM "${UNINST_KEY}" "NoModify" 1
  WriteRegDWORD HKLM "${UNINST_KEY}" "NoRepair" 1
  ${GetSize} "$INSTDIR" "/S=0K" $0 $1 $2
  WriteRegDWORD HKLM "${UNINST_KEY}" "EstimatedSize" "$0"
FunctionEnd
