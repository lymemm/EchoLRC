# EchoLRC 源码构建、配置、测试与打包完整手册

本文档面向需要从源码复现 EchoLRC 的开发者，覆盖：**需要什么环境 → 如何配置 → 如何编译 → 如何运行 → 如何测试 → 如何打包 → 常见问题**。所有路径以示例 `E:\dev\echolrc` 表示仓库根目录，请替换成你的实际路径。

> 提示：Windows 下建议把仓库克隆到纯 ASCII 路径（例如 `E:\dev\echolrc`）。本仓库交付时所在路径含中文与 `&`，已验证 `gradlew.bat`、`windres` 子进程、部分 CMake 子进程对这类路径会解析失败；遇到无法解释的路径错误时，先把工程复制到 ASCII 路径再试。

---

## 1. 仓库总览

| 目录/文件 | 作用 |
|---|---|
| `CMakeLists.txt` | 顶层 CMake：构建 `libasrcore`、`asrservice`、`echolrc-cli`、`echolrc-tests`，找 Qt6 时追加 `echolrc-gui`，生成安装规则 |
| `include/echolrc/echolrc.h` | 唯一公共 C++ API：时间轴转换/编辑、模型分级与导入、配置、FFmpeg 预处理、whisper.cpp 识别、导出、MP3 USLT/SYLT、诊断 |
| `src/core/` | 核心实现：`timeline.cpp` `models.cpp` `audio.cpp` `transcriber.cpp` `external_engine.cpp` `export.cpp` |
| `src/service/` | 应用服务层：`TaskQueue`（任务队列、暂停/继续/取消/清空/重试/编辑） |
| `src/cli/` | `echolrc-cli` 命令行（transcribe/batch/lrc/embed/inspect/models/import/engines/config/doctor） |
| `src/gui/` | Qt6 Widgets 桌面 GUI（`MainWindow`、`TimelineView`、`main.cpp`） |
| `android/` | Android Gradle 工程；`app/src/main/jni/` 为 NDK 的 JNI 与 libavformat 桥接；`app/src/main/jniLibs/arm64-v8a/` 为已编译的 `.so`；`assets/models/` 为内置 tiny 模型 |
| `third_party/` | 内嵌第三方源码：`whisper.cpp/`（含 ggml）、`taglib/`（含 utfcpp 子目录）、`utfcpp/`、`nlohmann/json.hpp`、`ffmpeg-android/`（LGPL 预编译 libffmpeg.so 与头文件） |
| `resources/models/` | `ggml-tiny-q5_1.bin`（30.7 MB，内置默认模型） |
| `resources/windows/` | 图标 `app.ico`（多尺寸 PNG-in-ICO）、`app.rc`、预编译资源 `app.res` |
| `tests/unit_tests.cpp` | 无测试框架依赖的 C++ 单元测试；`tests/fixtures/` 为 SAPI 合成音频 |
| `packaging/windows/installer.nsi` | NSIS 安装脚本（MUI2、中文/英文界面、组件选择、卸载、右键菜单） |
| `scripts/linux/` | Zig 包装器、Linux 打包 Python 脚本；`scripts/windows/` 为 Windows 构建/打包脚本 |
| `cmake/toolchains/` | `zig-linux-x86_64.cmake`、`zig-linux-aarch64.cmake` |
| `docs/` | 本手册、架构、引擎协议、Android、打包、发布说明、需求对照、截图 |
| `tools/` | 本次交付时的 Windows 批处理（含本机路径，仅供参考）；推荐使用 `scripts/` |
| `dist/` | 最终安装包与校验和（构建产物，不入库） |
| `dist-win/` | Windows 暂存目录（构建产物，不入库） |

---

## 2. 环境要求

### 2.1 硬件与通用

- 磁盘：源码 + 构建目录约 1.5 GB；打包产物约 350 MB；建议预留 5 GB。
- 内存：核心/CLI 构建 4 GB；Qt GUI 或 Android NDK 构建建议 8 GB。
- 操作系统：Windows 10 1903+ / Windows 11（x64）；Linux glibc ≥ 2.28（Ubuntu 20.04+、Debian 10+）；Android 8.0（API 26）+，仅 arm64-v8a。
- Git 2.30+（本仓库提交历史与标签）。
- 编码：源码为 UTF-8（无 BOM）；Windows 终端建议启用 UTF-8（`chcp 65001`）；C++ 源文件编译时 MSVC 会自动识别 UTF-8（含中文注释和字符串字面量）。

### 2.2 Windows 核心库 + CLI + 单元测试（MSVC，交付路径之一）

| 工具 | 实测版本 | 获取方式 |
|---|---|---|
| Visual Studio 2022 Community（或 Build Tools 2022） | 17.14.47，MSVC 14.44.35207 | https://visualstudio.microsoft.com/ ；安装「使用 C++ 的桌面开发」工作负载 |
| CMake | 3.31.6（VS 自带 `Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe`，或 Qt 自带 3.30.5） | https://cmake.org/download/ 或 Qt Maintenance Tool |
| Ninja | VS 自带 / Qt 自带 1.12.1 | 随 Qt 或 VS 安装 |
| FFmpeg | 8.1（Gyan full build，含 libx264 等，只调用 ffmpeg.exe） | https://www.gyan.dev/ffmpeg/builds/ 或 `winget install ffmpeg`；确保 `ffmpeg.exe` 在 PATH 或被 `ECHOLRC_FFMPEG` 指定 |
| Python（仅 Linux 打包脚本与部分辅助） | 3.13.9 | https://python.org （脚本只用标准库） |

配置命令（在「x64 Native Tools Command Prompt for VS 2022」里执行）：

```bat
call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat"
set PATH=C:\Qt\Tools\CMake_64\bin;C:\Qt\Tools\Ninja;%PATH%
cmake -S . -B build-win -G Ninja -DCMAKE_BUILD_TYPE=Release ^
  -DECHOLRC_BUILD_GUI=OFF -DECHOLRC_BUILD_TESTS=ON
cmake --build build-win --target echolrc-cli echolrc-tests -j 8
```

> 若把构建目录改为别的名字，注意 CMake 缓存会记住源目录；切换仓库路径（中文 → ASCII）时必须重新创建构建目录或删除 `CMakeCache.txt`。

CMake 选项（完整）：

| 选项 | 默认 | 说明 |
|---|---|---|
| `ECHOLRC_WITH_WHISPER` | ON | 编译 whisper.cpp/ggml 并启用内置推理。OFF 可加快只做时间轴/标签的构建 |
| `ECHOLRC_WITH_TAGLIB` | ON | 编译 TagLib 并支持 MP3 USLT/SYLT。OFF 时相关函数返回明确错误 |
| `ECHOLRC_WITH_VULKAN` | OFF（Windows 0.5.2 发布包为 ON） | ggml Vulkan 后端（需要 Vulkan SDK：头文件、vulkan-1.lib、glslc；Windows/Linux x64）。Windows 正式 GUI/CLI 0.5.2 起带 Vulkan 后端，见 §4.3.1 |
| `ECHOLRC_BUILD_TESTS` | ON | 构建 `echolrc-tests`（仅在非 Android） |
| `ECHOLRC_BUILD_CLI` | ON | 构建 `echolrc-cli` |
| `ECHOLRC_BUILD_GUI` | ON | 找到 Qt6 ≥ 6.5（Widgets + Multimedia）时构建 `echolrc-gui`；未找到时只打印提示并跳过 |
| `ECHOLRC_ANDROID_SHARED` | OFF | 由 Android JNI 子工程设为 ON，使 `libasrcore.so` 作为共享库 |
| `GGML_CPU_REPACK` | ON（ggml 默认） | Zig aarch64 交叉编译时需设 OFF，见 §2.5 与 §8 |

### 2.3 Windows GUI（MinGW + Qt6，交付使用的路径）

| 组件 | 实测版本 | 说明 |
|---|---|---|
| Qt | 6.11.2 `mingw_64`，模块 Widgets、Multimedia、Network、Core、Gui | Qt Online Installer 选择 MinGW 13.1 64-bit 套件。`windeployqt.exe` 在 `D:\Qt\6.11.2\mingw_64\bin` |
| MinGW 工具链 | `D:\Qt\Tools\mingw1310_64`（g++ 13.1.0） | Qt 套件自带，需在 PATH 中位于 MSVC 之前 |
| CMake | 3.30.5（`D:\Qt\Tools\CMake_64\bin\cmake.exe`） | 需要 `CMAKE_PREFIX_PATH` 指向 Qt Kit 根目录 |
| Ninja | 1.12.1 | `D:\Qt\Tools\Ninja` |
| 资源工具 | Windows SDK `rc.exe`（推荐）或 MinGW `windres.exe` | 见 §8「windres 失败」 |

```powershell
$env:Path = "D:\Qt\Tools\mingw1310_64\bin;D:\Qt\6.11.2\mingw_64\bin;D:\Qt\Tools\CMake_64\bin;D:\Qt\Tools\Ninja;" + $env:Path
cmake -S . -B build-gui -G Ninja -DCMAKE_BUILD_TYPE=Release `
  -DCMAKE_PREFIX_PATH=D:/Qt/6.11.2/mingw_64 -DECHOLRC_BUILD_TESTS=OFF
cmake --build build-gui --target echolrc-gui echolrc-cli -j 8
```

编译产物：

- `build-gui\echolrc-cli.exe`
- `build-gui\src\gui\echolrc-gui.exe`（带图标与版本信息，`WIN32` 子系统）

MinGW 兼容补丁（仓库已包含，说明原因）：

- `third_party/whisper.cpp/ggml/src/ggml-cpu/ggml-cpu.c`：`THREAD_POWER_THROTTLING_STATE` 的线程 QoS 调用只在 `_MSC_VER` 下启用；旧 MinGW 头文件没有这些声明。
- `src/core/export.cpp`：UTF-8 路径的 MP3 文件流在 MinGW 下用 `_sopen()`（`<share.h>`），MSVC 下用 `_sopen_s()`；原因为 `_SH_DENYNO` 在 MinGW 的 `<share.h>` 中定义。
- 顶层 `CMakeLists.txt`：Windows 下 `_WIN32_WINNT=0x0A00` 与 `WINVER=0x0A00`。

### 2.4 Linux：原生构建（推荐在真实 Linux 机器上）

Debian/Ubuntu：

```bash
sudo apt update
sudo apt install -y build-essential cmake ninja-build ffmpeg python3 \
  qt6-base-dev qt6-multimedia-dev libgl1-mesa-dev libglx-dev \
  qttools6-dev-tools libqt6svg6-dev qml6-module-qtquick-dialogs
# 仅 CLI 可省去 Qt 包，并加 -DECHOLRC_BUILD_GUI=OFF
git clone https://github.com/lymemm/EchoLRC.git echolrc && cd echolrc
cmake -S . -B build-linux -G Ninja -DCMAKE_BUILD_TYPE=Release -DECHOLRC_BUILD_GUI=OFF
cmake --build build-linux --target echolrc-cli echolrc-tests -j"$(nproc)"
./build-linux/echolrc-tests
./build-linux/echolrc-cli doctor
```

如需 GUI（尚未在本机实测）：设置 `-DECHOLRC_BUILD_GUI=ON` 并确保 `qt6-base-dev` 安装了 Widgets、`qt6-multimedia-dev` 了 Multimedia；链接动态 Qt 库即可运行（`LD_LIBRARY_PATH` 或系统 Qt 路径）。Linux 下 FFmpeg 通过 PATH 查找，`sudo apt install ffmpeg` 即可，CLI 也可 `--ffmpeg /usr/bin/ffmpeg` 或 `ECHOLRC_FFMPEG` 指定。RPM 系：`sudo dnf install gcc-c++ cmake ninja-build ffmpeg-free`（或 RPM Fusion ffmpeg），Qt 包名为 `qt6-qtbase-devel qt6-qtmultimedia-devel`。

### 2.5 Linux 交叉编译（Windows 上用 Zig，本机实际采用）

本机没有 WSL/Docker 与可登录的 Linux 虚拟机，交付的 Linux 二进制由 Zig 0.15.1 交叉编译，ELF 已校验。工具链：

- Zig 0.15.1：https://ziglang.org/download/0.15.1/zig-x86_64-windows-0.15.1.zip（解压即可）
- Zig 第一次运行需要可写的全局缓存与临时目录；若默认 `%LOCALAPPDATA%\zig` 或系统 TEMP 报 `AccessDenied/Permission denied`，改到可写目录：

```powershell
$zig = "C:\tools\zig-0.15.1\zig.exe"
$env:ZIG_EXE = $zig
$env:ZIG_GLOBAL_CACHE_DIR = "C:\zig-cache\global"
$env:ZIG_LOCAL_CACHE_DIR  = "C:\zig-cache\local"
$env:TEMP = "C:\zig-cache\tmp"; $env:TMP = "C:\zig-cache\tmp"
$env:Path = "C:\tools\zig-0.15.1;C:\Qt\Tools\CMake_64\bin;C:\Qt\Tools\Ninja;" + $env:Path
```

x86_64：

```powershell
cmake -S . -B build-linux -G Ninja `
  -DCMAKE_TOOLCHAIN_FILE="$PWD\cmake\toolchains\zig-linux-x86_64.cmake" `
  -DCMAKE_BUILD_TYPE=Release -DECHOLRC_BUILD_GUI=OFF -DECHOLRC_BUILD_TESTS=OFF
cmake --build build-linux --target echolrc-cli -j 8
```

ARM64：

```powershell
cmake -S . -B build-linux-arm64 -G Ninja `
  -DCMAKE_TOOLCHAIN_FILE="$PWD\cmake\toolchains\zig-linux-aarch64.cmake" `
  -DCMAKE_BUILD_TYPE=Release -DECHOLRC_BUILD_GUI=OFF -DECHOLRC_BUILD_TESTS=OFF `
  -DGGML_CPU_REPACK=OFF
cmake --build build-linux-arm64 --target echolrc-cli -j 8
```

工具链细节：

- `scripts/linux/zig-cc.cmd` 调用 `zig cc -target x86_64-linux-gnu.2.28`，`zig-cxx.cmd` 用 `zig c++`；`zig-cc-aarch64.cmd` / `zig-cxx-aarch64.cmd` 用 `-target aarch64-linux-gnu.2.28`。`zig-ar.cmd` / `zig-ranlib.cmd` 同样使用 `zig ar` / `zig ranlib`。
- `ZIG_EXE` 环境变量必须设置；工具链文件会把它传给子进程。
- GLIBC 目标 2.28（`-target x86_64-linux-gnu.2.28`）。实测 ELF 引用的最高 GLIBC 符号版本为 2.27（另含 `GLIBC_2.2.5` 等旧版本）。
- **ARM64 必须加 `-DGGML_CPU_REPACK=OFF`**：Zig 的 aarch64 目标宏/内联触发 ggml 通用 repack 与 `ggml-cpu/arch/arm/repack.cpp` 同时定义 `ggml_gemm_*`/`ggml_gemv_*` 符号导致重复定义。真实 GCC/Clang ARM64 原生交叉构建可能不需要，但加 OFF 更稳妥（仅损失部分量化矩阵重排加速）。
- 交叉编译产物不能在 Windows 上直接运行（Windows 无 qemu；WSL 未安装）；只做了 ELF 头/glibc 符号版本与包结构检查。功能验证请在真实 Linux 或 WSL 内重新构建运行。

### 2.6 Android

| 工具 | 实测版本 | 说明 |
|---|---|---|
| JDK | 25（`C:\Program Files\Java\jdk-25`） | Gradle 9.8.1 + AGP 9.4.1 要求 JDK 17+；本机也验证过 `avdmanager` 需要 `JAVA_HOME` 指向可用 JDK |
| Android SDK | `%LOCALAPPDATA%\Android\Sdk` | 需要 `platforms;android-37.0`（compileSdk = 37）、`build-tools;36.0.0`（也可用更新的如 37.0.0）、`platform-tools` |
| Android NDK | 27.2.12479018 | `sdkmanager "ndk;27.2.12479018"`；包含 clang/lld/llvm-strip |
| CMake | ≥ 3.22.1（NDK 自带或独立均可；本机用 Qt 的 CMake 3.30.5 驱动 NDK toolchain 成功） | Android Gradle Plugin 自身不负责编译 JNI——本项目用 CMake 单独构建 `.so`（见下） |
| Ninja | 1.12+ | |
| Gradle | Wrapper 固定 9.8.1（`android/gradle/wrapper/gradle-wrapper.properties`） | `gradle-wrapper.jar` 已在 `android/gradle/wrapper/` 中 |
| AGP | 9.4.1（`android/build.gradle.kts`） | |
| 依赖 | `androidx.appcompat:appcompat:1.8.0`、`com.google.android.material:material:1.14.0`、`androidx.core:core:1.19.1`、`androidx.activity:activity:1.12.4`、`androidx.documentfile:documentfile:1.0.1` | 首次需联网解析 Maven（之后可 `--offline`） |

`android/app/build.gradle.kts` 关键配置：`namespace/applicationId = com.lymemm.echolrc`，`compileSdk = 37`，`minSdk = 26`，`targetSdk = 36`，`versionCode = 4`，`versionName = "0.4.0"`，`abiFilters = arm64-v8a`，`packaging.jniLibs.useLegacyPackaging = true`、`pickFirsts libc++_shared.so`、`androidResources.noCompress += "bin"`。`android/local.properties` 指向你的 SDK（`.gitignore` 已忽略）：

```properties
sdk.dir=C:/Users/<user>/AppData/Local/Android/Sdk
```

JNI 原生库（`android/app/src/main/jniLibs/arm64-v8a/` 下 4 个 `.so`）的构建方法见 §4.5 与 [ANDROID_BUILD.md](ANDROID_BUILD.md)。

### 2.7 打包工具

| 工具 | 版本 | 用途 |
|---|---|---|
| NSIS | 3.11 便携包 `nsis-3.11.zip`（SourceForge `prdownloads.sourceforge.net/nsis/nsis-3.11.zip`，约 2.3 MB） | Windows 安装包；解压即用 `makensis.exe` |
| nFPM | 2.49.2 `nfpm_2.49.2_Windows_x86_64.zip`（GitHub goreleaser/nfpm releases） | 生成 deb/rpm（Windows 上直接可运行） |
| Python | 3.10+ | `scripts/linux/build_packages.py`，只用标准库 |
| 可选：Inno Setup 7.1.1 | https://github.com/jrsoftware/issrc/releases | 本机尝试静默安装失败（exit 1，无日志），最终使用 NSIS |

> 在受限/沙箱环境里，Inno Setup 安装器与 NSIS 安装器的 `/S` 运行可能拿不到可写的 `%TEMP%` 或无法完成 UI 子系统初始化而挂起；nFPM 的 RPM 打包也会在默认 `%TEMP%` 创建 `rpm-payload-*` 失败，需重定向 TEMP（脚本已做）。

---

## 3. 配置

### 3.1 应用配置文件 `config.json`

位置：Windows `%APPDATA%\EchoLRC\config.json`；Linux `${XDG_CONFIG_HOME:-~/.config}/echolrc/config.json`（`defaultConfigPath()`）。文件不存在时使用默认值。`echolrc config show` / `set k=v ...` 读写；GUI 启动时读取、参数变化同步给队列，但不自动写回（以 CLI/手改文件为准）。字段：

| 键 | 类型 | 默认 | 含义 |
|---|---|---|---|
| `engine` | string | `whisper.cpp` | 识别引擎：`whisper.cpp` / `sherpa-onnx` / `faster-whisper` |
| `language` | string | `zh`（v0.5.0 起） | 识别语言（`zh`/`en`/`auto`…） |
| `modelDir` | string | 空 | 模型目录；空表示自动发现 |
| `outputDir` | string | 空 | 默认输出目录；空表示音频同目录（CLI `--out` 优先） |
| `formats` | string[] | `["lrc","txt"]`（v0.5.0 起） | 导出格式子集 |
| `ffmpegPath` | string | 空 | FFmpeg 路径；空则自动查找 |
| `separationCommand` | string | 空 | 人声分离命令模板，含 `{input}` `{output}` 占位符；输出 WAV 到 `{output}` |
| `embedMp3` | bool | true（v0.5.0 起；兼容旧字段，等价于 embedUslt \|\| embedSylt） | 是否内嵌 MP3 歌词（旧配置迁移用） |
| `embedUslt` | bool | false | 写入 ID3v2 USLT（无时间轴纯文本歌词） |
| `embedSylt` | bool | true（v0.5.0 起） | 写入 ID3v2 SYLT（带时间轴同步歌词；写入后回读校验，失败最多重试 3 次） |
| `backup` | bool | true | 写 MP3 前是否备份 `.bak` |
| `denoise` | bool | false | FFmpeg `afftdn=nf=-25` |
| `normalizeLoudness` | bool | false | FFmpeg `loudnorm=I=-16:TP=-1.5:LRA=11` |
| `translate` | bool | false | whisper.cpp 翻译为英文 |
| `useGpu` | bool | true（v0.5.0 起） | whisper.cpp `use_gpu`；仅当以 `-DECHOLRC_WITH_VULKAN=ON` 构建且系统有 Vulkan GPU 时生效（Windows 0.5.2 发布包已含 Vulkan 后端，实测 RTX 3060），否则回退 CPU；其他引擎忽略 |
| `threads` | int | 0 | 0 = 全部逻辑线程 |
| `offsetSeconds` | number | 0 | 全局时间轴偏移 |
| `maxSegmentChars` | int | 0 | 0 = 不拆分；>0 超过 n 个 UTF-8 码点的句子按时间比例切分 |
| `defaultsRevision` | int | 2 | 2 = v0.5.0+ 新默认值；旧配置(缺失/1)首次加载时自动迁移语言/格式/GPU/SYLT 并关闭降噪/响度归一化 |

v0.5.1 起 `denoise` / `normalizeLoudness` 字段仍兼容读取但桌面界面不再显示（默认关闭）。文本/标签导出默认不覆盖已有文件：目标存在时统一编号 `song (2).lrc` 等；CLI 使用 `--overwrite`、`reexportTask` 才覆盖。

示例：

```json
{
  "engine": "whisper.cpp",
  "language": "zh",
  "modelDir": "D:/models/whisper",
  "outputDir": "",
  "formats": ["lrc", "txt"],
  "ffmpegPath": "",
  "separationCommand": "python D:/tools/demucs_cli.py --input {input} --output {output}",
  "embedMp3": true,
  "embedUslt": false,
  "embedSylt": true,
  "backup": true,
  "denoise": false,
  "normalizeLoudness": false,
  "translate": false,
  "useGpu": true,
  "threads": 8,
  "offsetSeconds": -0.35,
  "maxSegmentChars": 28
}
```

`echolrc config set language=zh formats=lrc,txt embedSylt=true embedUslt=false threads=8 maxSegmentChars=28` 等（旧 `embedMp3=true` 仍可设置，等于把 SYLT+USLT 都打开）；布尔值接受 `true`/`1` 为真，其余为假；未知键会报错并返回码 2。

### 3.2 环境变量

| 变量 | 作用 |
|---|---|
| `ECHOLRC_FFMPEG` | FFmpeg 可执行文件或所在目录（目录下找 `ffmpeg.exe`/`ffmpeg`）。优先级：`--ffmpeg` 参数 > `ECHOLRC_FFMPEG` > 可执行文件旁（`ffmpeg.exe`、`ffmpeg/bin/ffmpeg.exe`、`../ffmpeg/bin/ffmpeg.exe`）> `%LOCALAPPDATA%\Microsoft\WinGet\Links\ffmpeg.exe` > PATH |
| `ECHOLRC_SHERPA_CMD` | sherpa-onnx 本地外部推理程序命令（带参数前缀也可；CLI 会追加协议参数） |
| `ECHOLRC_FASTER_WHISPER_CMD` | faster-whisper / WhisperX 本地外部推理程序命令（仅桌面） |
| `ECHOLRC_DEBUG_PROCESS` | 设为非空时，`runFfmpegToWav` 把参数、退出码、FFmpeg 输出打到 stderr，便于排查解码失败 |
| `ZIG_EXE` | Zig 工具链脚本使用（见 §2.5） |
| `TEMP`/`TMP`/`TMPDIR` | nFPM RPM 打包、Zig 编译需要可写目录；若默认 TEMP 不可写，重定向到工程内或用户目录 |

### 3.3 模型目录与查找顺序

`echolrc-cli` 在未指定 `--dir` 时按以下顺序确定模型目录（`resources/models` 里有内置 tiny 模型，故源码树/安装包内会被优先找到）：

1. 可执行文件旁 `models/`、`resources/models/`、`../share/echolrc/models/`
2. Linux：`/usr/share/echolrc/models`、`/usr/share/models/echolrc`
3. 当前工作目录 `models/`、`resources/models/`
4. 配置目录下 `models/`（自动创建）

模型文件筛选：`*.bin`、`*.onnx`、`*.gguf`（跳过文件名含 `tokenizer`/`tokens.txt` 的文件）。`--model` 直接指定路径时不受此限制。

### 3.4 Android 模型与任务数据

- 模型目录：`/data/data/com.lymemm.echolrc/files/models/`；内置模型首次启动从 APK `assets/models/ggml-tiny-q5_1.bin` 复制，成功后写标记文件 `.builtin_model_installed`；用户删除内置模型后不会再次自动复制（要恢复请清除应用数据或重新安装）。
- 任务状态：`files/tasks.json`；音频私有副本：`files/work/<taskId>/source.<ext>` 与标准化 `standard.wav`；导出：`files/output/<taskId>/<标题>.<fmt>`。
- 导入模型：SAF 选择 → 复制到 `files/models/<原文件名>`（同名覆盖；如需保留旧模型请先改名）。
- 任务 JSON 在识别结束时持久化，进程被杀后重启会把 RUNNING 任务标为 FAILED 并可重新识别。

---

## 4. 编译步骤（按目标）

### 4.1 核心库 + CLI + 单元测试（Windows MSVC，已实测）

见 §2.2 的 `cmake -S . -B build-win ...`。目标说明：

- `asrcore`（静态库 `asrcore.lib`）：核心
- `asrservice`（`asrservice.lib`）：任务队列
- `echolrc-cli`（`echolrc-cli.exe` / Linux 无后缀）
- `echolrc-tests`（`echolrc-tests.exe`）

链接的本地依赖：`whisper.lib`、`ggml.lib`、`ggml-cpu.lib`、`ggml-base.lib`、`tag.lib`。第三方源码在 `third_party/whisper.cpp` 与 `third_party/taglib` 下由 `add_subdirectory` 构建（`EXCLUDE_FROM_ALL`，只编被依赖的目标）。

### 4.2 Windows GUI（MinGW + Qt，已实测）

见 §2.3。Qt 的 `windeployqt` 部署运行时（Windows 线上发行必须）：

```powershell
$stage = "dist-win\EchoLRC"; New-Item -ItemType Directory -Force $stage | Out-Null
Copy-Item build-gui\src\gui\echolrc-gui.exe "$stage\EchoLRC.exe"
Copy-Item build-gui\echolrc-cli.exe "$stage\echolrc-cli.exe"
$qt = "D:\Qt\6.11.2\mingw_64"
& "$qt\bin\windeployqt.exe" --release --no-translations --no-system-d3d-compiler --no-opengl-sw --no-quick-import --no-svg "$stage\EchoLRC.exe"
& "$qt\bin\windeployqt.exe" --release --no-translations "$stage\echolrc-cli.exe"
Copy-Item D:\Qt\Tools\mingw1310_64\bin\libgcc_s_seh-1.dll $stage
Copy-Item D:\Qt\Tools\mingw1310_64\bin\libstdc++-6.dll $stage
Copy-Item D:\Qt\Tools\mingw1310_64\bin\libwinpthread-1.dll $stage
New-Item -ItemType Directory -Force "$stage\models" | Out-Null
Copy-Item resources\models\* "$stage\models\"
Copy-Item README.md,LICENSE,THIRD_PARTY_NOTICES.md $stage
```

可执行文件自动找到同目录 `models/` 与 `ffmpeg/bin/ffmpeg.exe`（`findFfmpeg` 顺序中有 `exeDir/ffmpeg/bin/ffmpeg.exe`；也可把 `ffmpeg.exe` 和 DLL 放到 `$stage\ffmpeg\bin\`，见 §4.6）。`windeployqt` 会复制 Qt6Core/Gui/Widgets/Multimedia/Network、`platforms/qwindows.dll`、`multimedia/`、`imageformats/`、`styles/` 等，以及 FFmpeg 运行库（qavcodec/qavformat 对应 `avcodec-61.dll` 等，实测为 Qt 6.11 的 `av*-61/59`，不要与 §4.6 的 BtbN `avcodec-63.dll` 混用——它们在 `qtdeploy\ffmpeg` 内？实际 `windeployqt` 放到 `$stage\` 根目录的 `avcodec-61.dll` 等只供 Qt Multimedia 使用；`echolrc-cli` 用外部进程调用 `$stage\ffmpeg\bin\ffmpeg.exe`，两者目录不同互不冲突）。

> 若 `windeployqt` 或 Qt 多媒体需要额外的 ffmpeg DLL，确认 `$stage\avcodec-61.dll`、`avformat-61.dll`、`avutil-59.dll`、`swresample-5.dll`、`swscale-8.dll` 都在；这是 Qt 自身附带的版本。

### 4.3 资源文件 `resources/windows/app.res`

v0.5.1 修正：`src/gui/CMakeLists.txt` 通过 `configure_file` 把 COFF 资源对象 `resources/windows/app.res` 复制为 `${CMAKE_BINARY_DIR}/echolrc_winres.o`，再用 `target_link_options` 相对文件名传给 MinGW（ld 对含中文/`&` 的绝对路径报 cannot find；普通 target_sources 的 `.res` 在 Ninja 下也不会被链接）。`windres` 必须加 `-O coff`，否则输出 .res 资源脚本格式而非 COFF 目标，ld 不识别。修改 `app.rc` 或图标后重新生成：

```powershell
# 推荐 Windows SDK rc.exe（已验证）
& "C:\Program Files (x86)\Windows Kits\10\bin\10.0.26100.0\x64\rc.exe" /nologo /fo resources\windows\app.res /I resources\windows resources\windows\app.rc
# 或 MinGW windres（ASCII 路径）
windres -I resources\windows resources\windows\app.rc -O coff -o resources\windows\app.res
```

`app.rc` 包含版本资源（当前 FILEVERSION 0.5.1.0，产品名 EchoLRC，GPL-3.0-or-later）与图标 `IDI_ICON1 ICON "app.ico"`。重新生成后请确认 `(Get-Item build-gui\src\gui\echolrc-gui.exe).VersionInfo.FileVersion` 为 0.5.1，否则说明资源未链接进 exe。

### 4.3.1 Windows GPU（Vulkan）构建（v0.5.2 起发布包启用）

Windows 0.5.2 的 GUI/CLI 以 ggml Vulkan 后端发布；仅设置配置里的 `useGpu=true` 或 CLI `--gpu` 不会让 CPU-only 构建产生 GPU 计算（whisper.cpp 会打印 `no GPU found` 然后回退 CPU）。

需要（已验证 Vulkan SDK **1.4.370.0**）：`Include/vulkan/vulkan.h`（及 `Include/spirv-headers`）、`Lib/vulkan-1.lib`、`Bin/glslc.exe`、`Lib/cmake/SPIRV-Headers/SPIRV-HeadersConfig.cmake`。正常安装 LunarG SDK 后设置 `VULKAN_SDK` 并把 `%VULKAN_SDK%\Bin` 加入 `PATH` 即可；受限环境也可以直接从 SDK 安装包提取这些目录（无需写注册表/PATH）。

> **路径必须是纯 ASCII 且不含 `&`**：ggml-vulkan 的着色器生成器会把命令拼进 `cmd.exe`，源码/构建目录含 `&` 或中文时会报 `'歌词生成软件_开发说明书' is not recognized`、`Error opening file ... (Invalid argument)` 等。可在 ASCII 路径建目录联接后用该路径配置/构建，例如：

```powershell
New-Item -ItemType Junction -Path E:\DSHWorkspace\_vkbuild_src -Target <仓库目录>
$env:VULKAN_SDK = "<VulkanSDK>"; $env:PATH = "$env:VULKAN_SDK\Bin;D:\Qt\Tools\mingw1310_64\bin;D:\Qt\6.11.2\mingw_64\bin;D:\Qt\Tools\CMake_64\bin;D:\Qt\Tools\Ninja;" + $env:PATH
cmake -S E:\DSHWorkspace\_vkbuild_src -B E:\DSHWorkspace\_vkbuild_out -G Ninja -DCMAKE_BUILD_TYPE=Release `
  -DCMAKE_PREFIX_PATH=D:/Qt/6.11.2/mingw_64 -DECHOLRC_BUILD_GUI=ON -DECHOLRC_BUILD_TESTS=OFF -DECHOLRC_WITH_VULKAN=ON
cmake --build E:\DSHWorkspace\_vkbuild_out --target echolrc-gui echolrc-cli -j 8
# 验证（stderr 应出现 ggml_vulkan: Found ... Vulkan devices / whisper_backend_init_gpu: using Vulkan0 backend）
& E:\DSHWorkspace\_vkbuild_out\echolrc-cli.exe transcribe <音频副本> --model resources\models\ggml-tiny-q5_1.bin --language zh --gpu --out <输出目录>
```

- CMake 配置阶段应显示 `Found Vulkan: .../vulkan-1.lib ... found components: glslc glslangValidator`、`Including Vulkan backend`；生成的 exe 会明显变大（约 50 MB，0.5.1 CPU 版约 32 MB）。
- 运行日志若为 `device 0: CPU (type: 0)` / `no GPU found`，说明 exe 不是带 Vulkan 后端的构建或系统无 Vulkan 设备。
- `.github/workflows/build.yml` 的 windows job 已加入 Vulkan SDK 安装并传 `-DECHOLRC_WITH_VULKAN=ON`，可用于对照。`ECHOLRC_WITH_VULKAN` 默认 OFF，非 Windows 构建/CI 的 Unix 作业无需 SDK。

### 4.3.2 Qwen3-ASR（transcribe.cpp + Silero VAD）引擎（v0.6.5.1 起 Windows/Android 内置）

Qwen3-ASR-0.6B 的 GGUF（`general.architecture=qwen3_asr`、`stt.*` 元数据）不能由 whisper.cpp/sherpa-onnx 加载，需 [transcribe.cpp](https://github.com/handy-computer/transcribe.cpp)（MIT，自带 ggml）。EchoLRC 通过 CMake 选项 `ECHOLRC_WITH_QWEN3_ASR=ON` 编译 `src/core/qwen3_asr.cpp` 并链接一个独立的 `libtranscribe` 共享库（避免它自带的 ggml 与 whisper.cpp 的 ggml 静态符号冲突）。仓库 `third_party/transcribe/` 已带 C 头文件（`include/transcribe.h`、`include/transcribe/vad.h` 等）、LICENSE/THIRD-PARTY-LICENSES 与 Windows 运行时；Android 用在 `jniLibs/arm64-v8a/` 的 `libtranscribe.so`、`libggml*.so`。

模型（`resources/models/` 或安装包 `models/`）：`Qwen3-ASR-0.6B-Q8_0.gguf`（桌面 850MB）/ `Q4_K_M.gguf`（Android 590MB）+ `silero-vad-v6.2-F32.gguf`（1.2MB，VAD 分段必需；可从 handy-computer/silero-vad-v6.2-gguf 下载）。`ModelStore` 在 Android 首次启动时把 Q4 + VAD 从 assets 复制到 `files/models`。

**运行时构建（Windows MinGW 13.1，transcribe.cpp 0.6.5.1）**：

```powershell
$env:PATH = "D:\Qt\Tools\mingw1310_64\bin;D:\Qt\Tools\CMake_64\bin;D:\Qt\Tools\Ninja;" + $env:PATH
cmake -S <transcribe.cpp 源码> -B E:\DSHWorkspace\_deps\transcribe_build_mingw -G Ninja -DCMAKE_BUILD_TYPE=Release `
  -DTRANSCRIBE_BUILD_SHARED=ON -DTRANSCRIBE_BUILD_TESTS=OFF -DTRANSCRIBE_BUILD_EXAMPLES=OFF -DTRANSCRIBE_VULKAN=OFF `
  -DCMAKE_C_FLAGS="-D_WIN32_WINNT=0x0601 -DWINVER=0x0601" -DCMAKE_CXX_FLAGS="-D_WIN32_WINNT=0x0601 -DWINVER=0x0601"
cmake --build E:\DSHWorkspace\_deps\transcribe_build_mingw -j 8
# 产物：bin\libtranscribe.dll、bin\ggml.dll、bin\ggml-base.dll、bin\ggml-cpu.dll；导入库 src\libtranscribe.dll.a
```

> MinGW 13 头文件没有 `THREAD_POWER_THROTTLING_STATE`；用 `_WIN32_WINNT=0x0601` 让 ggml-cpu 跳过该线程节能 API 段（MSVC 可用默认设置构建 transcribe-cli 验证模型）。如果使用 MinGW 链接 EchoLRC，`-DECHOLRC_TRANSCRIBE_LIBRARY=` 必须指向**不含中文/& 的 ASCII 路径**的 `libtranscribe.dll.a`（否则 GNU ld 可能返回 116 无诊断；本机用 `E:/DSHWorkspace/_deps/transcribe_build_mingw/src/libtranscribe.dll.a`）。把四个 DLL 放在 exe 同目录。

**EchoLRC 配置（在 Vulkan GUI 构建基础上）**：

```powershell
cmake -S <ASCII 联接路径> -B <build> ... -DECHOLRC_WITH_VULKAN=ON -DECHOLRC_WITH_QWEN3_ASR=ON `
  -DECHOLRC_TRANSCRIBE_LIBRARY=E:/DSHWorkspace/_deps/transcribe_build_mingw/src/libtranscribe.dll.a
cmake --build <build> --target echolrc-gui echolrc-cli -j 8
# 验证（应自动选 qwen3-asr；或显式 --engine qwen3-asr --model models\Qwen3-ASR-0.6B-Q8_0.gguf）
<pack>\echolrc-cli.exe transcribe tests\fixtures\speech-zh.mp3 --engine qwen3-asr --model resources\models\Qwen3-ASR-0.6B-Q8_0.gguf --language auto --out <out>
```

**Android NDK r27**：`cmake -S <transcribe.cpp> -B transcribe_build_android -G Ninja -DCMAKE_TOOLCHAIN_FILE=$NDK/build/cmake/android.toolchain.cmake -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-24 -DTRANSCRIBE_BUILD_SHARED=ON -DTRANSCRIBE_BUILD_TESTS=OFF -DTRANSCRIBE_BUILD_EXAMPLES=OFF -DTRANSCRIBE_VULKAN=OFF`，把 `src/libtranscribe.so` 与 `ggml/src/libggml{,-base,-cpu}.so` 放到 `android/app/src/main/jniLibs/arm64-v8a/`。`android/app/src/main/jni/CMakeLists.txt` 已设 `ECHOLRC_WITH_QWEN3_ASR=ON`、`ECHOLRC_TRANSCRIBE_LIBRARY`。`assets/models/Qwen3-ASR-0.6B-Q4_K_M.gguf` 590MB 不入 git（`.gitignore`），本地打包前从 `E:\模型\ASR` 复制；VAD 与 Q4 都在 assets/models。Gradle `noCompress += "gguf"`。

**时间机制/限制**：Qwen3-ASR 不原生输出时间戳（官方使用另一个 Qwen3-ForcedAligner；transcribe.cpp 不支持）。`qwen3_asr.cpp` 用 Silero VAD 把 16k float PCM 切成语音段（`max_speech_ms=12000`，threshold 0.5、min_speech 250ms、silence 100ms、pad 30ms），逐段 `transcribe_run`；段内按句末标点拆句，时间按 UTF-8 码点比例分配（**句级估算**，非逐词）。若不想要 VAD 近似时间，请使用 whisper.cpp 引擎。`ECHOLRC_VAD_MODEL` 环境变量可指定 VAD 文件；否则在 Qwen 模型同目录或内置 models 目录找 `silero-vad-v6.2-F32.gguf`。transcribe.cpp 的 Windows 路径用 `fopen` 非宽字符，模型请放 ASCII 路径（应用模型库即可）。

### 4.4 Linux（原生或 Zig 交叉）

见 §2.4 / §2.5。没有 Qt 时 `-DECHOLRC_BUILD_GUI=OFF`。Zig 交叉编译时 `-DCMAKE_TOOLCHAIN_FILE=<绝对路径>`（CMake 对相对路径在新版本会警告），并从 ASCII 路径复制工程后构建（本机做法）；ARM64 必须加 `-DGGML_CPU_REPACK=OFF`。

### 4.5 Android JNI 原生库

```powershell
$ndk = "$env:LOCALAPPDATA\Android\Sdk\ndk\27.2.12479018"
$env:ANDROID_NDK_HOME = $ndk; $env:ANDROID_NDK_ROOT = $ndk
cmake -S android/app/src/main/jni -B build-android-jni -G Ninja `
  -DCMAKE_TOOLCHAIN_FILE="$ndk\build\cmake\android.toolchain.cmake" `
  -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-24 -DCMAKE_BUILD_TYPE=Release
cmake --build build-android-jni -j 8
```

生成：

- `build-android-jni/echolrc-core/libasrcore.so`（共享核心库，包含 whisper.cpp + TagLib 静态链接）
- `build-android-jni/libecholrc_jni.so`（JNI 桥，链接 `libasrcore.so` 与 `third_party/ffmpeg-android/lib/libffmpeg.so`）

复制到 APK 打包位置（`android/app/src/main/jniLibs/arm64-v8a/`）：

| 文件 | 来源 |
|---|---|
| `libasrcore.so` | `build-android-jni/echolrc-core/libasrcore.so` |
| `libecholrc_jni.so` | `build-android-jni/libecholrc_jni.so` |
| `libffmpeg.so` | `third_party/ffmpeg-android/lib/libffmpeg.so`（已 `llvm-strip --strip-unneeded`，14.7 MB；完整未 strip 版本不随仓库分发） |
| `libc++_shared.so` | `%NDK%/toolchains/llvm/prebuilt/windows-x86_64/sysroot/usr/lib/aarch64-linux-android/libc++_shared.so` |

内置模型：复制 `resources/models/ggml-tiny-q5_1.bin` → `android/app/src/main/assets/models/`。

JNI 源码要点：`echolrc_jni.cpp` 导出 `NativeCore_transcribeWav/exportFormats/writeMp3Lyrics/readMp3Lyrics/diagnostics`；`media_ffmpeg.cpp` 用 libavformat/libavcodec/libswresample 将任意已支持容器解码为 16 kHz 单声道 s16 WAV（无 ffmpeg 可执行文件依赖）。`transcribeStandardWav` 已接受 PCM WAV 并直接喂给 whisper.cpp。

### 4.6 Windows 内置 FFmpeg（打包用）

安装包内 `ffmpeg/bin/` 使用 BtbN FFmpeg-Builds 的 `ffmpeg-master-latest-win64-gpl-shared.zip`（实测约 93 MB，解压后把 `ffmpeg.exe`、`ffprobe.exe`、`av*.dll`、`sw*.dll` 与 `LICENSE.txt` 复制到 `dist-win/EchoLRC/ffmpeg/bin/`）。`findFfmpeg` 在便携目录中优先 `exeDir/ffmpeg/bin/ffmpeg.exe`，所以无论 PATH 是否配置都能用。该构建是 GPL 共享构建，许可与源码链接见 THIRD_PARTY_NOTICES。

Android 的 `libffmpeg.so` 来自 hzw1199/Android-FFmpeg-Prebuilt 的 `ffmpeg-8.0.1` LGPL 构建（`--disable-gpl --disable-nonfree`），头文件与 `.so` 已放 `third_party/ffmpeg-android/`；换用别的 FFmpeg 构建时替换 `lib/` 与 `include/` 即可（Gradle 只打包 `jniLibs` 中的 `.so`）。

### 4.7 Gradle 构建 APK

```powershell
$env:JAVA_HOME = "C:\Program Files\Java\jdk-25"
$env:ANDROID_HOME = "$env:LOCALAPPDATA\Android\Sdk"
$env:ANDROID_SDK_ROOT = $env:ANDROID_HOME
# 首次或新增依赖时（需要网络或本地代理）：
# $env:GRADLE_OPTS = "-Dhttps.proxyHost=127.0.0.1 -Dhttps.proxyPort=7897 -Dhttp.proxyHost=127.0.0.1 -Dhttp.proxyPort=7897"
# 注意：仓库路径含 & 或中文时连 gradlew.bat 的路径解析也会失败 -> 先复制到 ASCII 路径
robocopy android E:\android_build /MIR /XD build .gradle
& E:\android_build\gradlew.bat -p E:\android_build assembleDebug
# 产物：E:\android_build\app\build\outputs\apk\debug\app-debug.apk
```

要点：

- `compileSdk = 37`：因为 `androidx.core:1.19.1`、`core-ktx:1.19.1` 的 AAR metadata 要求 compileSdk ≥ 37；`platforms;android-37.0` 已安装。
- `android/app/src/main/java/*.java` 必须为 **UTF-8 无 BOM**（JDK javac 不认 BOM）。
- 本机 Gradle 9.8.1 分发包已在 `~/.gradle/wrapper/dists`；离线构建需要依赖缓存完整。缺依赖时（例如 `androidx.compose.runtime:runtime-annotation:1.9.0`）去掉 `--offline`，或通过 `GRADLE_OPTS` 设置 HTTP/HTTPS 代理让 Gradle 下载。
- Release 签名：`android/app/build.gradle.kts` 的 release buildType 目前复用 debug 签名配置（为便于侧载、可安装）；发布到应用商店请配置自己的 `signingConfigs.release`（keystore、alias、密码）并把 `assembleRelease` 的输出用 `apksigner` 签名/验证。
- 新依赖 `androidx.documentfile:documentfile:1.0.1` 用于 SAF 导出。

---

## 5. 运行

### 5.1 CLI

```powershell
.\build-win\echolrc-cli.exe doctor
.\build-win\echolrc-cli.exe engines
.\build-win\echolrc-cli.exe models --dir resources\models
.\build-win\echolrc-cli.exe transcribe tests\fixtures\speech-zh.mp3 --model resources\models\ggml-tiny-q5_1.bin --language zh --out test-out\zh --formats all
.\build-win\echolrc-cli.exe inspect tests\fixtures\speech-zh.mp3
.\build-win\echolrc-cli.exe embed tests\fixtures\speech-zh.mp3 test-out\zh\speech-zh.lrc
.\build-win\echolrc-cli.exe lrc test-out\zh\speech-zh.lrc --out test-out\zh-subs
.\build-win\echolrc-cli.exe batch tests\fixtures --model resources\models\ggml-tiny-q5_1.bin --language auto --formats lrc,srt --max-chars 28
.\build-win\echolrc-cli.exe import D:\models\ggml-small-q5_0.bin --dir resources\models
.\build-win\echolrc-cli.exe config show
.\build-win\echolrc-cli.exe config set language=zh embedMp3=true threads=8
```

Windows 控制台 UTF-8：程序启动时调用 `SetConsoleOutputCP(CP_UTF8)`；PowerShell 里读取输出建议 `[Console]::OutputEncoding = [Text.Encoding]::UTF8`。输出文件是 UTF-8（TXT 带 BOM）。

在 Linux 上（若已安装 .deb）：`echolrc` 即 `echolrc-cli` 符号链接；配置写入 `~/.config/echolrc/config.json`；模型默认在 `/usr/share/echolrc/models`。

### 5.2 GUI

- 直接运行 `dist-win\EchoLRC\EchoLRC.exe`，或安装后从桌面快捷方式启动。
- 自动化截图/烟雾测试：`EchoLRC.exe --screenshot out.png`（渲染内置 4 句示例，不读写任何文件，0.9 秒后保存并退出）；`--audio <file>` 启动即把音频加入任务列表（需手动点开始识别）。
- 若提示缺少 `Qt6Widgets.dll` 等：运行 `windeployqt` 部署，或把 Qt `bin` 加入 PATH。
- 若 Qt 报 `could not find or load the Qt platform plugin "windows"`：确认可执行文件旁有 `platforms\qwindows.dll`（`windeployqt` 生成）。
- 若识别报未找到 FFmpeg：确认 `ffmpeg\bin\ffmpeg.exe` 在可执行文件旁，或设置 `ECHOLRC_FFMPEG`，或在 PATH 中安装 FFmpeg。

### 5.3 Android

```powershell
adb install -r dist\android\EchoLRC-0.4.0-arm64-v8a-debug.apk
adb shell am start -n com.lymemm.echolrc/.MainActivity
adb logcat -s EchoLRC   # 观察 JNI/服务日志 tag
```

首次启动会复制内置 tiny 模型（约 1-2 秒）；选择文件 → 设置模型/语言/格式/是否写 MP3 → 开始识别。识别是串行前台服务；离开界面后进度通知仍在。重新打开应用列表从 `tasks.json` 恢复。卸载即清除私有目录内所有模型/结果。

> 调试：`adb shell run-as com.lymemm.echolrc ls -l files/models` 只对 debuggable APK 有效（当前 debug 构建满足）。提取导出：应用内「导出到文件夹」用 SAF。

---

## 6. 测试

### 6.1 单元测试（已通过）

```powershell
.\build-win\echolrc-tests.exe
```

`tests/unit_tests.cpp` 覆盖（无外部框架，纯断言宏，失败返回非零）：

1. `testTimeFormats`：LRC 元信息/时间码、偏移 `[offset:500]` 且负偏移不产生负时间码、超过 1 小时 `[62:05.40]` 与 `01:02:05,400`；SRT/VTT 时间码与 HTML 转义；TXT BOM。
2. `testLrcParse`：标准 LRC、CRLF、一行多标签、`mm:ss.xx`/`mm:ss:xx`/`hh:mm:ss.xxx`、忽略普通文本、LRC→解析→LRC 往返。
3. `testEditing`：整体偏移、CJK 拼接合并（英文补空格）、按时间点拆分（奇数字符回退到中点）、文本位置拆分、空/短文本不可拆、乱序/重叠/零时长/负时间归一化、按标点切分超长句且时间等比例。
4. `testModels`：tiny/base/small/medium/large/SenseVoice/ONNX 分级、移动端适用性、设备建议、引擎解析（含未知引擎）、配置 JSON 往返、模型导入与重名不覆盖、模型扫描、格式 CSV 解析。
5. `testExport`：4 种格式输出文件存在且内容正确、TXT BOM、非 MP3 启用内嵌报错。
6. `testDiagnostics`：位于构建时启用 whisper 与 TagLib，版本、线程数等。

构建时若关闭 whisper/TagLib，测试中的 `d.taglibEnabled`/`d.whisperEnabled` 断言需相应调整（当前默认两开关均 ON）。

### 6.2 真实识别端到端（已通过）

`tests/fixtures/` 的音频由 Windows SAPI 合成（普通话语音 Huihui 与英文 Zira）再经 FFmpeg 转成 16 kHz WAV、MP3、FLAC、M4A（`speech-zh.mp3`、`speech-en.m4a`、`speech-zh.flac` 等）。模型：`resources/models/ggml-tiny-q5_1.bin`。步骤：

```powershell
$env:ECHOLRC_DEBUG_PROCESS = ""   # 可设为 1 查看 FFmpeg 参数/退出码
.\build-win\echolrc-cli.exe transcribe tests\fixtures\speech-zh.mp3 --model resources\models\ggml-tiny-q5_1.bin --language zh --out test-out\zh --formats all
# 预期：退出码 0；输出 speech-zh.lrc/.srt/.vtt/.txt；LRC 含 2 个带时间的分段（tiny 可能输出繁体中文）
.\build-win\echolrc-cli.exe embed tests\fixtures\speech-zh.mp3 test-out\zh\speech-zh.lrc
.\build-win\echolrc-cli.exe inspect tests\fixtures\speech-zh.mp3
# 预期：USLT 有 + 完整 LRC；SYLT 有（2 句），时间与文本正确；原文件旁生成 speech-zh.mp3.bak
```

实测记录（2026-12-22，Windows，CPU 20 线程）：`speech-zh.mp3` 时长 4.85275s，2 段，推理耗时约 0.78s（tiny Q5_1，含模型加载 0.17s）；SYLT 时间 0 与 1.86 秒起；`speech-en.m4a` 时长 9.34725s，1 段，耗时约 0.97s。GPU 未启用/未测试。若 whisper.cpp 输出过短（<0.1s 有效 PCM）会报错，这是有意的保护。

### 6.3 测试 FFmpeg 与临时目录

- `prepareAudio` 的临时目录首选 `std::filesystem::temp_directory_path()/echolrc-<pid>-<timestamp>`；若系统临时目录不可写（沙箱/ACL），回退到当前工作目录 `echolrc-tmp-<pid>`；识别结束 `remove_all` 删除。
- FFmpeg 参数：`-hide_banner -nostdin -loglevel error -y [-ss] -i <input> [-t] [-af ...] -vn -map_metadata -1 -ac 1 -ar 16000 -sample_fmt s16 -c:a pcm_s16le -f wav <out>`；`--denoise` 时 `-af afftdn=nf=-25`，`--normalize` 时 `-af loudnorm=...`；降噪/归一化在整段预处理中做一次，分块时不再重复。
- 若 WAV 文件头缺 fmt 或 data 长度不完整（流式写入），`wavDurationSeconds` 会按剩余字节数估算。

### 6.4 手工测试清单

| 模块 | 检查点 |
|---|---|
| CLI 单文件 | 四种输入格式（MP3/WAV/FLAC/M4A）各识别一次；`--formats lrc` 只写 1 个文件；`--out` 不存在时自动创建；`--offset -1.5`、`--max-chars 20`、`--threads 4` 生效 |
| v0.5.1 | `ctest --test-dir build-win --output-on-failure`（单测 + `tests/cli_smoke.cmake`）；默认不覆盖已有文件（编号），`--overwrite` 才覆盖；`batch --out` 保留输入子目录；`--prompt/--offset` 批量生效 |
| CLI 批量 | `batch` 递归子目录、只收 4 种扩展名、支持中文文件名与空格路径、失败文件不影响其余任务；退出码 1 表示存在失败 |
| LRC 转换 | `lrc` 支持多时间标签、CRLF、`[offset]`；输出目录正确；非法 LRC 报错退出码 1 |
| MP3 标签 | 再次 `embed` 不重复 SYLT；不覆盖原 USLT；`--no-backup` 不生成备份；损坏/只读 MP3 返回明确错误；`inspect` 对无标签文件返回 USLT/SYLT 均无 |
| 模型 | `import` 文件/目录；重名自动 `-1`（目录名含 `-1` 逻辑对目录同样生效）；`models` 分级正确；`--dir` 指定目录 |
| 配置 | `config show` 无文件时显示默认；`set` 非法键返回 2；GUI 启动读取语言/格式等 |
| GUI | 拖入单文件/文件夹；进度；暂停/继续；清空；双击编辑 start/end/text；时间格式错误保持原值；合并/拆分/整体偏移；重新导出；LRC 导入；播放器；关闭时正在识别的确认提示；`--screenshot` |
| Android | 多选 MP3 → 前台通知 → 完成 → 校对保存 → 导出到文件夹（SAF）→ 写 MP3 标签副本；暂停/继续/取消/清除；杀进程后重启任务恢复；模型导入；无网络权限验证 |
| 包 | Windows：安装、快捷方式、开始菜单、右键菜单、卸载、残留；Linux：`dpkg -i`、`rpm -ivh`（依赖 ffmpeg）、`echolrc models/doctor/transcribe`；Android：`adb install`、`pm dump` 权限已核对 |

### 6.5 自动化验证脚本

```powershell
# Windows 安装包二进制检查（无 NSIS 解包器时至少校验 PE、大小、版本）
python -c "d=open(r'dist\EchoLRC-0.4.0-win64-setup.exe','rb').read(); print(len(d), d[:2])"
# APK 静态校验
$aapt = "$env:LOCALAPPDATA\Android\Sdk\build-tools\36.0.0\aapt.exe"
& $aapt dump badging dist\android\EchoLRC-0.4.0-arm64-v8a-debug.apk | Select-String "package:|sdkVersion|targetSdkVersion|uses-permission|native-code"
& "$env:LOCALAPPDATA\Android\Sdk\build-tools\36.0.0\apksigner.bat" verify --print-certs dist\android\EchoLRC-0.4.0-arm64-v8a-debug.apk
```

### 6.6 本次实际测试结论（与未验证项）

见 README 的「测试与验证状态」章节。摘要：单元测试全过；真实 whisper.cpp 对中文 MP3、英文 M4A 识别通过（Windows 单文件与批量 7/7）；MP3 USLT/SYLT 写入读回通过；Windows GUI 渲染截图通过（像素分析而非人工视觉）；Windows NSIS 安装包编译成功、结构存在；APK 构建并通过 aapt/signer 静态检查；Linux x86_64/ARM64 ELF 与 deb/rpm 构建并做了结构校验。**真实 Debian 13 x86_64 虚拟机（SSH）**：`sudo dpkg -i echolrc_0.4.0_amd64.deb` 成功、`echolrc doctor`、中文 MP3 单文件（2 段）、显式 zh/en、`batch` 混合 MP3/FLAC/M4A 且 `--language auto` 3/3、`lrc`、`config set/show`、`--embed`+`inspect`（USLT+SYLT、`.bak`）、`apt remove` 卸载与重装均通过。发布前修复了 3 个缺陷（`onWhisperAbort` 误用 `std::function::operator bool` 致批量/GUI 报 -6；whisper `detect_language=true` 是仅检测语义；deb `postinst` CRLF 与绝对符号链接），并重编 Windows GUI/CLI/安装包、Android APK（含修复后的 `libasrcore.so`）。未做：Windows 安装器完整安装/卸载的自动化（本机沙箱静默安装挂起）、ARM64 Linux 包与 RPM 在对应发行版实机安装、Android 真机/模拟器运行、sherpa/faster-whisper 实际推理、人声分离实际执行、Linux GUI 编译运行。

---

## 7. 打包

### 7.1 Windows（NSIS 3.11）

前置：`dist-win\EchoLRC\` 已由 §4.2 与 §4.6 布置完成（含 `EchoLRC.exe`、`echolrc-cli.exe`、`models\ggml-tiny-q5_1.bin`、`ffmpeg\bin\*`、Qt DLL 与插件、`README.md`、`LICENSE`、`THIRD_PARTY_NOTICES.md`），且 `resources\windows\app.res` 为最新。实机做法（可在 ASCII 路径复制一份工程后执行）：

```powershell
$env:TEMP = "C:\tmp\nsis-temp"; $env:TMP = $env:TEMP; New-Item -ItemType Directory -Force $env:TEMP
& "C:\tools\nsis-3.11\makensis.exe" /V3 /INPUTCHARSET UTF8 packaging\windows\installer.nsi
# 产物：dist-win\EchoLRC-0.4.0-win64-setup.exe（实测 94.6 MB）
```

脚本使用 `${__FILEDIR__}\..\..` 作为 ROOT，`File` 指令全部用 `${ROOT}\...` 绝对路径——这是本机实测唯一稳定工作的写法（相对 `File` 调用在中文/复杂路径与部分 NSIS 3.11 场景出现 `no files found`）。脚本中若 `OutFile` 指向 `dist-win/` 而非 `dist/`，把生成的 exe 复制到 `dist/EchoLRC-0.4.0-win64-setup.exe`。需要新建 `build`、`dist-win` 等输出目录已存在（本机脚本在 ASCII 副本 `_winpack` 中执行时需先建立 `build` 和 `tmp` 目录）。

安装包特性：`RequestExecutionLevel admin` 默认申请管理员权限（UAC 提权），安装到 `%ProgramFiles%\EchoLRC`；中文/英文双语 UI；组件可选（桌面应用必需、内置模型、内置 FFmpeg、CLI、文档）；公共桌面与开始菜单快捷方式（`SetShellVarContext all`）；卸载程序 + 控制面板「程序和功能」注册项（`HKLM\Software\Microsoft\Windows\CurrentVersion\Uninstall\EchoLRC`、`HKLM\Software\EchoLRC`）；`*` 文件右键「用 EchoLRC 离线识别」菜单（`HKLM\Software\Classes\*\shell\EchoLRC`，调用 `EchoLRC.exe "%1"`）。

**注意**：`EchoLRC.exe` 支持 `--audio <file>` 与 `--screenshot <png>`（见 `src/gui/main.cpp`），但 `--audio` 目前只把文件加入任务列表，不会自动开始识别，所以右键菜单的实际行为是「打开应用并载入该文件」；如需「选中即识别」可在后续版本中改为 `--audio` + 自动开始，或让右键调用 `echolrc-cli.exe`。文档与脚本如实说明。若你希望右键真正一键识别，可改为 `"$INSTDIR\echolrc-cli.exe" transcribe "%1" --model "$INSTDIR\models\ggml-tiny-q5_1.bin" --out "$INSTDIR\output"`（CLI 无进度 UI，处理期间会等待）。当前只做了加载任务，不会破坏文件。

**安装验证**：原「无法写入: D:\EchoLRC\EchoLRC.exe」已由用户确认为缺少管理员权限；管理员模式下的新版安装器（`RequestExecutionLevel admin`，manifest 为 `requireAdministrator`）在当前普通权限会话中以 `/S /D=D:\EchoLRC-AdminTest` 触发 UAC 并成功安装（43 个文件、退出码 0、写入 `HKLM\Software\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall\EchoLRC`，这是 32 位 NSIS 在 64 位 Windows 上的注册表重定向）。默认目标目录为 `%ProgramFiles%\EchoLRC`；未提权的自动化会话执行静默安装时无法通过 UAC，需要预先提权（从管理员终端运行）。

### 7.2 Linux deb/rpm（nFPM 2.49.2）

```powershell
python scripts\linux\build_packages.py `
  --x86-cli  build-linux\echolrc-cli `
  --arm64-cli build-linux-arm64\echolrc-cli `
  --models resources\models --out dist\linux --nfpm "C:\tools\nfpm.exe"
```

脚本为每个架构生成 staging 目录（`/usr/bin/echolrc-cli`、符号链接 `/usr/bin/echolrc`、模型 `/usr/share/echolrc/models/ggml-tiny-q5_1.bin`、`/usr/share/doc/echolrc/{README.md,THIRD_PARTY_NOTICES.md,LICENSE,copyright}`），写 nFPM YAML（deb 架构 `amd64`/`arm64`，rpm 架构 `x86_64`/`aarch64`），并在 `TEMP` 指向工作目录、进程环境 `TEMP/TMP/TMPDIR` 重定向的情况下调用 `nfpm package`：

- `echolrc_0.4.0_amd64.deb`、`echolrc_0.4.0_arm64.deb`（`Depends: ffmpeg`，`Provides: echolrc`，`Section: sound`，postinst 提示）
- `echolrc-0.4.0-1.x86_64.rpm`、`echolrc-0.4.0-1.aarch64.rpm`（带 `release: 1`）
- `SHA256SUMS-linux.txt`

注意：nFPM 在 Windows 上打包 RPM 需要可写的系统 `%TEMP%` 以创建 `rpm-payload-*` 临时目录；若报 `open C:\Users\...\Temp\rpm-payload-...: Access is denied`，请重定向 `TEMP/TMP/TMPDIR`（脚本内已做），或直接在 Linux 上用同一份 YAML 与 nfpm 执行。Deb 在 Windows 上打包无此问题。

在 Linux 上验证安装：

```bash
sudo apt install ./echolrc_0.4.0_amd64.deb
echolrc doctor && echolrc models
echolrc transcribe speech-zh.mp3 --model /usr/share/echolrc/models/ggml-tiny-q5_1.bin --language zh --out /tmp/out --formats all
sudo apt remove echolrc           # 或 dpkg -r echolrc
# RPM：sudo dnf install ./echolrc-0.4.0-1.x86_64.rpm  （需可用的 ffmpeg 仓库）
```

### 7.3 Android APK

见 §4.7。Gradle 输出 `app-debug.apk`，重命名为 `EchoLRC-0.4.0-arm64-v8a-debug.apk` 放 `dist/android/`。发布前请用 release keystore 重签（`apksigner sign --ks ... --out ...`）或配置 `signingConfigs.release`。

### 7.4 校验和

```powershell
Get-ChildItem dist -Recurse -File -Include *.exe,*.deb,*.rpm,*.apk |
  ForEach-Object { "{0}  {1}" -f (Get-FileHash $_.FullName -Algorithm SHA256).Hash.ToLower(), $_.FullName.Substring((Get-Location).Path.Length+1).Replace('\','/') } |
  Set-Content dist\SHA256SUMS.txt -Encoding ASCII
```

（Linux 包的校验和同时写 `dist/linux/SHA256SUMS-linux.txt`。）

---

## 8. 常见问题排查（FAQ）

| 现象 | 原因 | 解决 |
|---|---|---|
| `CMake Error: File .../ggml/cmake/common.cmake not found` | whisper.cpp 源码不完整（缺少 `cmake/` 与 `ggml/cmake/`） | 使用本仓库 `third_party/`（已包含）；如自行更新上游源码需保留 `cmake/` 和 `ggml/cmake/`，并同步 `third_party/whisper.cpp/ggml/src` 与 `include`、`src` |
| `utfcpp not found` | TagLib 需要 `3rdparty/utfcpp/{CMakeLists.txt,source}` | 已内置；不要把 `3rdparty/utfcpp` 删空 |
| `TagLib::FileName` 无默认构造 / `IOStream` 抽象类 | TagLib 2.x 的 `FileName` 在 Windows 是 `std::wstring` 包装，`IOStream` 纯虚函数签名含 `size_t`/`offset_t` | 仓库的 `Utf8FileStream` 已按 2.1.1 实现，不必改 |
| `fatal error C1083: 无法打开包括文件 "taglib/..."` | 扁平化头目录未生成 | 检查 `build-*/taglib-include/taglib` 是否在 include 路径（CMake 会自动生成；删除构建目录后重新 configure） |
| `windres.exe: preprocessing failed` / 挂起 | 中文/`&` 路径下的 windres 预处理子进程失败；或 windres 调用 gcc -E 异常 | 在纯 ASCII 临时目录复制 app.rc/app.ico 后用 `windres -O coff` 生成（v0.5.1 实测可行）；CMake 用构建目录相对对象名链接（见 §4.3） |
| MinGW 编译 `ggml-cpu.c` 时 `THREAD_POWER_THROTTLING_STATE` 未声明 | 旧 MinGW 头文件缺线程 QoS API | 仓库已将这段包在 `#if defined(_MSC_VER)` 下；更新到新 MinGW-w64 也可 |
| MinGW 下 `_SH_DENYNO` 未声明 | `<share.h>` 未被包含 | 仓库 `export.cpp` 已包含 `<share.h>` 并用 `_sopen` |
| `whisper_full_with_state: input is too short - 0 ms < 100 ms` | 没有把 PCM 传给 `whisper_full`（历史 bug：曾传入 nullptr） | 仓库 `runWhisperEngine` 读取 WAV PCM 后调用 `whisper_full(ctx, params, pcm.data(), n)`；不要回退到 `nullptr` 版本 |
| `input is too short - 0 ms < 100 ms; consider padding...`（伴随实际有效音频） | 音频过短或 WAV 头有问题 | 检查 `full.wav` 的时长；代码对 <1600 采样（0.1 秒）给出「有效采样不足」错误，属预期 |
| FFmpeg 报 `Error opening output ... No such file or directory` | 临时目录创建失败（`create_directories` 返回 Access denied，如受限沙箱中的系统 TEMP） | 代码已回退到工作目录 `echolrc-tmp-<pid>`；设 `ECHOLRC_DEBUG_PROCESS=1` 查看 `[tmp] ... ec=Access is denied` 是否出现；把 TEMP 指向可写目录 |
| `echolrc transcribe` 报「未找到 FFmpeg」 | PATH 无 ffmpeg，也没有便携 `ffmpeg/bin` | 安装 FFmpeg；或 `--ffmpeg <path>`；`ECHOLRC_FFMPEG=<path>`；便携目录放 `ffmpeg/bin/ffmpeg.exe` |
| 识别输出为繁体/漏句/不准确 | tiny 模型能力有限 | 导入 `ggml-small-q5_0.bin`、`medium` 等；`--language zh`；预处理降噪/归一化或人声分离；人工校对 |
| `echolrc embed` 报非 MP3 / 写标签失败 | 文件扩展名不是 `.mp3`，或只读/被占用 | 只对 `.mp3` 写入 USLT/SYLT；关闭占用程序；`.bak` 已保留可恢复；TagLib 读写出错会给出中文原因 |
| 模型导入后 `models` 看不到 | `--dir` 与默认模型目录不一致 | 用同一 `--dir`；或 `--model` 显式路径；检查是否被导入到 `config.json` 的 modelDir |
| `echolrc engines` 显示 sherpa/faster-whisper 未配置 | 未设置外部适配器环境变量 | 设置 `ECHOLRC_SHERPA_CMD` / `ECHOLRC_FASTER_WHISPER_CMD`，按 docs/ENGINES.md 实现本地程序 |
| Zig 报 `unable to open global cache directory ... AccessDenied` / `unable to make temporary file: Permission denied` | 默认缓存/临时目录不可写 | 设置 `ZIG_GLOBAL_CACHE_DIR`、`ZIG_LOCAL_CACHE_DIR`、`TEMP`、`TMP`、`TMPDIR` 到可写路径（见 §2.5） |
| 队列/批量或 GUI 识别报 `whisper.cpp 推理失败（错误码 -6）`，`whisper_full_with_state: failed to encode` | `onWhisperAbort` 曾写成 `*st->cancel`（`std::function::operator bool` 恒真）导致非空取消回调总请求中止 | 已修为 `(*st->cancel)()`；使用修复后的源码重新编译 `libasrcore` 与 GUI/CLI/APK |
| `--language auto` 报「失败错误码 0」或识别 0 段 | whisper.cpp 的 `detect_language=true` 表示“只检测语言后返回”，不是“启用自动检测” | `language="auto"` 与 `detect_language=false`；仓库 `runWhisperEngine` 已修正，并内置 auto 检测失败重载 context 后以 zh 重试的保护 |
| Debian `dpkg -i` 报 `post-installation 脚本 ... 没有那个文件或目录` | Windows 上生成的 `postinst` 为 CRLF，Linux 无法解析 `#!/bin/sh\r` | 打包脚本已改用 LF 字节写入；deb 中符号链接用包内相对目标（`/usr/bin/echolrc -> echolrc-cli`） |
| ARM64 Zig 构建 ld.lld `duplicate symbol: ggml_gemm_*` | ggml ARM repack 与通用 repack 同时在 Zig aarch64 下启用 | 加 `-DGGML_CPU_REPACK=OFF` 重新配置一个新构建目录（清理旧 `CMakeCache.txt`） |
| `gradlew.bat` 报 `'...\android\' is not recognized` / `无法访问 jarfile ...gradle-wrapper.jar` | 仓库路径中的中文、`&`、空格被 cmd 解析 | 复制 `android/` 到 ASCII 路径（如 `E:\android_build`）再 `gradlew.bat -p E:\android_build assembleDebug` |
| Gradle `Could not resolve androidx.compose.runtime:runtime-annotation:1.9.0`（`--offline`） | 离线缓存缺传递依赖 | 去掉 `--offline`，或配置代理后在线解析一次；或引入不需要该依赖的更低 `androidx.activity` 版本（当前用 1.12.4） |
| `Dependency 'androidx.core:core:1.19.1' requires compileSdk 37` | AAR metadata 要求 | 保持 `compileSdk = 37`，安装 `platforms;android-37.0` |
| Java 编译 `非法字符: '\ufeff'` | 源文件带 BOM | 保存为 UTF-8 无 BOM（仓库已处理） |
| MainActivity 内 `Toast.makeText(this, ...)` 编译错（匿名 Listener 内 this 指向 Listener） | Java 内部类 this 作用域 | 用 `MainActivity.this` |
| nFPM RPM `open ...\Temp\rpm-payload-*: Access is denied` | 受限环境 TEMP 不可写 | 重定向 TEMP/TMP/TMPDIR（脚本已做），或在 Linux 打包 |
| `windres`/`makensis`/`gradlew` 各种离奇找不到文件 | 路径含 `&` 或中文，或相对 `File` 指令解析问题 | 使用 ASCII 路径；NSIS 用 `${ROOT}\...` 绝对路径；先建 `build`、`tmp` 目录 |
| Android 真机提示「无法读取音频文件」 | SAF 授权失效或复制失败 | 重新选择文件；确认不是用 `file://` 路径；查看 logcat tag `EchoLRC` |
| Android 上 `libffmpeg.so` / `libasrcore.so` 找不到 | jniLibs 缺文件或 ABI 不匹配 | 核对 `android/app/src/main/jniLibs/arm64-v8a/` 4 个 `.so`；设备需 arm64-v8a |
| Android 导入 `.onnx` 后识别失败 | 内置引擎是 whisper.cpp，不加载 ONNX | 使用 `ggml-*.bin` 模型；ONNX 仅登记在模型列表（后续接 sherpa-onnx） |
| 内置 tiny 模型被删后不再自动恢复 | 设计如此（避免覆盖用户选择） | 清除应用数据/重装，或从桌面复制 `ggml-tiny-q5_1.bin` 到 `files/models/` |

---

## 9. 一键复现检查清单

- [ ] 安装 §2 所列工具并把路径加到 PATH（Windows 用 ASCII 路径克隆仓库）
- [ ] MSVC：`cmake -S . -B build-win -G Ninja ...` → 编译 `echolrc-cli echolrc-tests` → `echolrc-tests.exe` 输出「全部单元测试通过」
- [ ] `echolrc-cli doctor` 显示 whisper.cpp 已启用、TagLib 2.1.1、FFmpeg 路径正确
- [ ] 真实音频：`transcribe tests\fixtures\speech-zh.mp3 ...` 得到 2 段 LRC/SRT/VTT/TXT；`embed` + `inspect` 回读 USYT/SYLT 正常；`.bak` 存在
- [ ] Qt GUI：MinGW+Qt 配置编译 → `windeployqt` 部署 → `EchoLRC.exe --screenshot docs/screenshots/gui-main.png` 能渲染非空界面
- [ ] Android：NDK CMake 生成 2 个 `.so`，复制 4 个 `.so` + 模型 → Gradle `assembleDebug` → aapt 验证无 INTERNET、arm64-v8a
- [ ] Linux：Zig 交叉 x86_64 与 aarch64（`-DGGML_CPU_REPACK=OFF`）生成 `echolrc-cli` → ELF 头/GLIBC 校验
- [ ] 打包：NSIS 生成 setup.exe；`build_packages.py` 生成 4 个 deb/rpm 和校验和；APK 重命名；生成 `dist/SHA256SUMS.txt`
- [ ] 在真实 Windows 桌面（双击安装）与真实 Linux/Android 设备上完成手工清单（本次构建机受限，未做）

---

## 10. 许可

EchoLRC 本体 GPL-3.0-or-later。第三方（whisper.cpp MIT、TagLib MPL-2.0/LGPL-2.1、utfcpp Boost、nlohmann/json MIT、Qt LGPL-3.0/GPL-3.0、FFmpeg Windows GPL 构建、FFmpeg Android LGPL-2.1+、AndroidX Apache-2.0）见 [THIRD_PARTY_NOTICES.md](../THIRD_PARTY_NOTICES.md)。
