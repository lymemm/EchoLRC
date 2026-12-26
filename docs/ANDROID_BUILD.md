# EchoLRC Android 构建说明（中文）

本文档说明如何从源码构建 EchoLRC Android 版。**只提供中文版。**

## 0. 发布产物与签名（v0.4.0 起；当前 versionCode/versionName 以 `android/app/build.gradle.kts` 为唯一来源；预期 versionCode 由 `scripts/version_codes.json` 强制映射，v0.6.5.3 为 versionCode 17）

- **发布使用 release 正式签名 APK（非 debuggable）**：
  `dist/android/EchoLRC-0.6.5.2-arm64-v8a-release.apk`
  构建命令：`assembleRelease`（APK Signature Scheme v2/v3；证书 `CN=EchoLRC, OU=Release, O=EchoLRC, C=CN`，RSA 4096）。
- `debug` 构建仅用于开发调试，**不再作为 Release 资产发布**。
- 签名密钥库与口令**不提交到仓库**，放在仓库外，通过 Gradle 属性或环境变量传入：

| 变量 / Gradle 属性 | 含义 |
|---|---|
| `ECHOLRC_RELEASE_STORE_FILE` / `-PecholrcReleaseStoreFile=` | PKCS12/JKS 密钥库路径（`storeFile`） |
| `ECHOLRC_RELEASE_STORE_PASSWORD` / `-PecholrcReleaseStorePassword=` | 密钥库口令（`storePassword`） |
| `ECHOLRC_RELEASE_KEY_ALIAS` / `-PecholrcReleaseKeyAlias=` | key alias（默认 `echolrc`） |
| `ECHOLRC_RELEASE_KEY_PASSWORD` / `-PecholrcReleaseKeyPassword=` | key 口令；省略时与 store 口令相同 |

- **缺少签名时 `assembleRelease` 会直接失败**（`build.gradle.kts` 底部 `gradle.taskGraph.whenReady` 守卫），不会回退 debug 密钥、也不会产出未签名的“正式包”。
- 生成发布密钥库（PowerShell，仓库外执行；口令请自行用密码管理器保存）：

```powershell
& "$env:JAVA_HOME\bin\keytool.exe" -genkeypair -keystore E:\release_keys\echolrc_release_keystore `
  -storetype PKCS12 -alias echolrc -keyalg RSA -keysize 4096 -validity 10000 `
  -dname "CN=EchoLRC, OU=Release, O=EchoLRC, C=CN" -storepass '<口令>' -keypass '<口令>'
```

- 构建（PowerShell）：

```powershell
$env:JAVA_HOME = "C:\Program Files\Java\jdk-25"
$env:ANDROID_HOME = "$env:LOCALAPPDATA\Android\Sdk"
$env:ECHOLRC_RELEASE_STORE_FILE = "E:\release_keys\echolrc_release_keystore"
$env:ECHOLRC_RELEASE_STORE_PASSWORD = "<口令>"
$env:ECHOLRC_RELEASE_KEY_ALIAS = "echolrc"
$env:ECHOLRC_RELEASE_KEY_PASSWORD = "<口令>"
# 离线环境若未缓存 lint-gradle，可跳过 lint 相关任务（本机用此方式）：
java.exe -Xmx2048m -cp gradle\wrapper\gradle-wrapper.jar org.gradle.wrapper.GradleWrapperMain `
  --offline --no-daemon assembleRelease -x lintVitalAnalyzeRelease -x lintVitalRelease
```

> 若联网且可解析 `com.android.tools.lint:lint-gradle`，直接 `.\gradlew.bat assembleRelease` 即可，不必跳过 lint。

- 产物：`app/build/outputs/apk/release/app-release.apk`（本机 61,094,819 字节）。
- 验证并重命名：

```powershell
$bt = "$env:ANDROID_HOME\build-tools\36.0.0"
& "$bt\apksigner.bat" verify --verbose --print-certs app\build\outputs\apk\release\app-release.apk   # v2/v3 true，非 v1；证书 DN 为 EchoLRC Release
& "$bt\aapt.exe" dump badging app\build\outputs\apk\release\app-release.apk | Select-String "package:|sdkVersion|targetSdkVersion|uses-permission|native-code"   # 无 debuggable；无 INTERNET
Copy-Item app\build\outputs\apk\release\app-release.apk ..\..\dist\android\EchoLRC-0.6.5.2-arm64-v8a-release.apk
# 真机安装（HyperOS/MIUI 上 adb install 可能报 INSTALL_FAILED_USER_RESTRICTED，先推到 /data/local/tmp 再用 pm install）：
adb push dist\android\EchoLRC-0.6.5.2-arm64-v8a-release.apk /data/local/tmp/echolrc.apk
adb shell pm install -r -t /data/local/tmp/echolrc.apk
adb shell dumpsys package com.lymemm.echolrc | findstr /i "versionName versionCode"
```

- **升级注意**：正式签名与旧 debug 签名不同，已安装旧 debug 版的设备不能直接覆盖安装，需先卸载旧版；正式版之后可正常覆盖升级。发布密钥库务必离线备份——丢失后无法为已安装用户提供覆盖升级包。

## 1. 前置条件

- Android SDK（platform 37，build-tools 36.0.0），NDK 27.2.12479018，JDK 25（`C:\Program Files\Java\jdk-25`）
- Gradle 9.8.1 离线缓存（`~/.gradle`；本机使用 wrapper jar 直接运行）
- **把 `android/` 复制到纯 ASCII 路径再构建**（Gradle wrapper 与 NDK 对含中文/`&` 的路径解析有问题）：

```powershell
robocopy android E:\_android_build /MIR /XD build .gradle
```

## 2. 原生库（JNI + 内核）

`android/app/src/main/jniLibs/arm64-v8a/` 中跟踪了预编译 `.so`：`libasrcore.so`、`libecholrc_jni.so`、`libffmpeg.so`、`libc++_shared.so`、`libsherpa-onnx-c-api.so`、`libonnxruntime.so`。

修改 C++ 核心后重编（在仓库根目录执行）：

```powershell
cmd /c tools\build-android-jni.cmd
Copy-Item build-android-jni\echolrc-core\libasrcore.so, build-android-jni\libecholrc_jni.so android\app\src\main\jniLibs\arm64-v8a\ -Force
```

- CMake 源目录：`android/app/src/main/jni/CMakeLists.txt`（包含核心库、whisper.cpp、TagLib 与日志模块 `src/core/log.cpp`）。
- 若同时改了 `src/`、`include/`、`CMakeLists.txt`：把仓库根同步到构建副本源码目录后重跑（本机做法：合并到与仓库同级的源码副本再 `tools\build-android-jni.cmd`；本仓库 `android/app/src/main/jniLibs` 里的 `.so` 应始终是刚重编的产物）。
- sherpa-onnx 运行库来自官方 v1.10.45 Android JNI 预编译包（`jniLibs/arm64-v8a/{libsherpa-onnx-c-api.so,libonnxruntime.so}`）；`NativeCore` 静态块按 `c++_shared → onnxruntime → sherpa-onnx-c-api → asrcore → echolrc_jni` 顺序加载。

## 3. Java 编译、打包与同步资源

修改 Java 后同步源码与资源到构建副本（`E:\_android_build\app\src\main`），再运行 Gradle 任务（见第 0 节）。常用任务：

```powershell
# 只检查 Java 编译（快速）
... org.gradle.wrapper.GradleWrapperMain --offline --no-daemon compileDebugJavaWithJavac
# 正式发布 APK（必须提供正式签名环境变量）
... org.gradle.wrapper.GradleWrapperMain --offline --no-daemon assembleRelease -x lintVitalAnalyzeRelease -x lintVitalRelease
```

**同步时注意资源目录**：`android/app/src/main/res/` 含 `values/`（默认中文 + 浅色颜色）、`values-en/`（英文）、`values-night/`（深色颜色 + `bools.xml` window_light_status_bar=true）；不要把 `values-night` 写成 `values-nightbools` 之类的非法目录名。

## 4. 界面语言与主题（本轮新增）

- **语言**：默认简体中文；英文资源在 `res/values-en/strings.xml`。设置入口：主界面顶栏右上「⚙」→「界面语言」→ 简体中文 / English；切换后 Activity `recreate()` 立即生效。Java 中核心/服务写入的中文固定文案通过 `Prefs.msg(context, text)` 按当前语言翻译（不改变持久化状态码，如 `TaskModel.STATE_*` 仍是英文常量）；模型等级/说明（`ModelStore`）同样由 `Prefs.msg` 映射。
- **深/浅色**：`Theme.Material3.DayNight.NoActionBar` + `values/colors.xml`（浅色）与 `values-night/colors.xml`（深色，JetBrains New UI 配色 `#1E1F22/#2B2D30/#3574F0`）；所有 drawable 使用语义颜色资源。设置入口：「⚙」→「外观主题」→ 深色 / 浅色 / 跟随系统；通过 `AppCompatDelegate.setDefaultNightMode` 应用（存于 `Prefs`：`echolrc_settings/ui_theme`）。
- **本地日志（默认关闭）**：`AppLog` 默认 `enabled=false`，不创建日志目录、不写任何日志；仅当用户在「⚙」→「本地日志」中开启（`echolrc_settings/logging_enabled=true`）后才写 `Download/EchoLRC-Logs/echolrc-YYYY-MM-DD.log`。旧版本已生成的日志不会自动删除。
- **布局**：`activity_main.xml` 将主操作（＋音频、开始识别）与次要操作（导入模型、暂停、取消全部、清除已完成）分组并改为全宽主按钮；顶栏与内容区统一用 `@color/surface` 作为顶栏背景并以细线分隔。

## 5. 其它说明

- `Prefs.java` 集中管理语言/主题/日志偏好及 Locale 包装 `Prefs.ui(context)`；`MainActivity` 与 `LyricsEditActivity` 覆写 `attachBaseContext` 使 `getString()` 全部按应用内语言解析（设备系统语言不再影响应用界面文字；默认中文）。
- 权限仍只有 `FOREGROUND_SERVICE`、`FOREGROUND_SERVICE_DATA_SYNC`、`POST_NOTIFICATIONS`，**无 `INTERNET`**（`aapt dump permissions` 可见）。
- 本机没有 Android 真机/模拟器，**Android 正式版未做实机安装运行验证**；仅完成 release 构建、`apksigner verify`、`aapt dump badging/xmltree` 静态校验与 Java 编译。
