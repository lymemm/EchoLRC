# EchoLRC Linux 桌面版（Qt 6 GUI）中文编译与 Wayland 运行说明

> 本文只提供中文版。EchoLRC 的 Linux GUI 基于 **Qt 6 Widgets + Qt 6 Multimedia**，与 Windows 桌面端共用同一套 `src/gui/` 源码（项目目录树、可停靠/浮动/标签化工具窗口、任务队列、播放器、时间轴自绘控件、歌词校对表、中/英文界面、深/浅主题）。v0.6.5.1 起桌面端不再有固定的品牌大顶栏：菜单栏只有「文件 / 编辑 / 窗口 / 设置 / 帮助」，「设置」里切换界面语言、外观主题（深/浅/跟随系统）与本地日志（默认关闭）；「窗口」里显隐六个工具窗口并可恢复默认布局。Project、Task queue、Transcription settings、Player、Timeline、Lyrics proofreading 都是 `QDockWidget`，可拖到任意停靠区或拖出主窗口浮动，拖到另一面板上合并为标签页。

## 1. 支持范围与前置条件

| 项目 | 要求 | 说明 |
|---|---|---|
| 发行版 | 带 glibc ≥ 2.28 的 x86_64 或 arm64 Linux | 常见：Ubuntu 22.04+、Debian 12+、Fedora 38+、openSUSE Leap 15.5+、Arch。更老的系统可自行编译 Qt |
| 编译器 | 支持 C++17 的 GCC ≥ 10 / Clang ≥ 13 | 构建核心与 whisper.cpp 需要 C++17 |
| CMake | ≥ 3.21（推荐 3.30+） | `cmake --version` 或从 cmake.org / pip / apt 安装 |
| 生成器 | Ninja（推荐）或 GNU Make | 脚本会在检测到 ninja 时自动使用 |
| **Qt 6** | Qt **6.4 或更新**的 `Qt6Widgets`、`Qt6Multimedia` 开发包 | Qt 6.4（Ubuntu 24.04 自带）、Qt 6.8 LTS、6.11 均已验证可编译运行。**仅装 `qt6-base-dev` 不够**，还必须装 Multimedia |
| FFmpeg | `ffmpeg` 在 PATH 中，或通过配置项 `ffmpegPath` 指定 | 解码 MP3/WAV/FLAC/M4A；推荐带 `libmp3lame`、FFmpeg 5.0 以上，Ubuntu 22.04 的 4.4 也可用 |
| 模型 | 至少一个 ASR 模型（安装、运行前） | 内置 tiny 模型源码目录 `resources/models/ggml-tiny-q5_1.bin`；也可用 `docs/MODEL_DOWNLOADS.md` 中的官方直链下载更大模型 |
| 显示会话 | X11、Wayland 或 XWayland | **Wayland 适配见第 5 节** |

## 2. 安装依赖（按发行版）

### 2.1 Ubuntu 22.04 / 22.10 / Debian 12（x86_64）

```bash
sudo apt update
sudo apt install -y build-essential cmake ninja-build pkg-config \
  qt6-base-dev qt6-multimedia-dev libgl1-mesa-dev libxkbcommon-dev \
  ffmpeg git ca-certificates
```

- **Ubuntu 22.04** 自带的 Qt 是 6.2，低于 6.4 下限，请改用第 2.4 节的 Qt 官方在线安装器或升级到 24.04。
- **Ubuntu 24.04 / Debian 13**：`sudo apt install qt6-base-dev qt6-multimedia-dev qt6-wayland libgl1-mesa-dev libxkbcommon-dev`（Qt 6.4.2 / 6.8）已满足要求，**GitHub Actions 就是用 Ubuntu 24.04 + Qt 6.4.2 构建出本仓库的 Linux GUI 产物**（run 51035572038）。

### 2.2 Fedora 40+ / RHEL 9 系（x86_64）

```bash
sudo dnf install -y gcc-c++ cmake ninja-build pkgconf-pkg-config \
  qt6-qtbase-devel qt6-qtmultimedia-devel mesa-libGL-devel \
  libxkbcommon-devel ffmpeg-free
```

Fedora 的包名是 `qt6-qtbase-devel` 与 `qt6-qtmultimedia-devel`（Qt 6.8+）。

### 2.3 Arch Linux / Manjaro

```bash
sudo pacman -S --needed base-devel cmake ninja pkgconf \
  qt6-base qt6-multimedia ffmpeg
```

### 2.4 Qt 官方在线安装器（所有发行版通用的 6.8 LTS / 6.11 路径）

发行版 Qt 版本过低时，用 Qt 官方在线安装器：

1. 打开 <https://www.qt.io/download-qt-installer> 下载 `qt-unified-linux-x64-online.run`，`chmod +x` 后运行；
2. 在组件选择中勾选：**Qt → Qt 6.8.x（或 6.11.x）→ Desktop gcc 64-bit**（其中已经包含 Qt Core/Gui/Widgets/Network/DBus 与 Multimedia 模块，不再单独勾选；若你的安装器版本需要单独勾选，请同时选 **Qt Multimedia** 与 **Qt Wayland Composition**? 不需要 compositor，Qt Wayland 客户端插件内置于 `plugins/platforms/libqwayland*.so`）；
3. 安装目录例如 `$HOME/Qt`，Qt 的 CMake 前缀是 `$HOME/Qt/6.8.0/gcc_64`；
4. 构建时导出 `CMAKE_PREFIX_PATH="$HOME/Qt/6.8.0/gcc_64"`。

> 注意：Qt 官方预编译包仅提供 x86_64。**ARM64 Linux** 请使用发行版的 `qt6-*-devel` 包，或按第 7 节从源码构建 Qt 6.8。

## 2.5 直接使用现成二进制（可选）

Release 资产 `EchoLRC-0.6.5.1-linux-x64-gui` 是 CI 在 Ubuntu 24.04（Qt 6.4.2、GCC、glibc 2.39）上真实编译的 x86_64 ELF（约 4.5 MB）：

```bash
chmod +x EchoLRC-0.6.5.1-linux-x64-gui
# Ubuntu 24.04 运行库（若已装开发包则自带）
sudo apt install libqt6widgets6 libqt6multimedia6 qt6-wayland ffmpeg fonts-noto-cjk
./EchoLRC-0.6.5.1-linux-x64-gui
# 指定深/浅主题与中/英文（不影响持久配置）：
./EchoLRC-0.6.5.1-linux-x64-gui --ui-theme dark --ui-lang zh
# 在 CI 同一方式做离屏截图自测（不需要显示器）：
QT_QPA_PLATFORM=offscreen ./EchoLRC-0.6.5.1-linux-x64-gui --screenshot out.png
```

> 该可执行文件动态链接系统的 Qt 6（要求 ≥ 6.4，glibc ≥ 2.39）。Debian 12 / Ubuntu 22.04 等旧发行版请按第 3 节在本机源码编译；若需 AppImage 等自带 Qt 的分发形式，请自行用 linuxdeploy 打包。

## 3. 获取源码与编译（一条命令）

```bash
git clone https://github.com/lymemm/EchoLRC.git
cd EchoLRC
bash scripts/linux/build_gui.sh
```

脚本等价于：

```bash
cmake -S . -B build-linux-gui -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DECHOLRC_BUILD_GUI=ON \
  -DECHOLRC_BUILD_TESTS=OFF \
  -DECHOLRC_BUILD_CLI=ON
cmake --build build-linux-gui --target echolrc-gui -j"$(nproc)"
```

如果 Qt 不在系统默认搜索路径（使用官方安装器或自定义前缀）：

```bash
export CMAKE_PREFIX_PATH="$HOME/Qt/6.8.0/gcc_64"
bash scripts/linux/build_gui.sh
```

或直接给 cmake 传 `-DQt6_DIR="$HOME/Qt/6.8.0/gcc_64/lib/cmake/Qt6"`。

构建产物：`build-linux-gui/src/gui/echolrc-gui`（Windows 下目标是 `echolrc-gui.exe`，Linux 无扩展名；CMake 的 `WIN32` 属性自动忽略）。

### 3.1 手动分步（排错用）

```bash
cmake -S . -B build-linux-gui -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DECHOLRC_BUILD_GUI=ON -DECHOLRC_BUILD_TESTS=OFF -DCMAKE_PREFIX_PATH="$HOME/Qt/6.8.0/gcc_64"
cmake --build build-linux-gui --target echolrc-gui --verbose -j8
```

首次配置若提示 `未找到 Qt6 Widgets，跳过 GUI`：说明 CMake 没找到 Qt6，不是代码错误，回到 2.4 节设置 `CMAKE_PREFIX_PATH` / `Qt6_DIR`。

### 3.2 构建核心 CLI 与单元测试（可选，用于验证）

```bash
cmake -S . -B build-linux-cli -G Ninja -DCMAKE_BUILD_TYPE=Release -DECHOLRC_BUILD_GUI=OFF
cmake --build build-linux-cli --target echolrc-cli -j8
./build-linux-cli/echolrc-cli --version
```

sherpa-onnx / faster-whisper 的引擎动态库与模型不参与编译；运行前按第 4 节准备。

## 4. 运行前准备

```bash
# 1) 确认 FFmpeg
ffmpeg -version | head -n 1

# 2) 模型：源码目录里已有内置 tiny，默认即可用；也可用下载的模型：
mkdir -p ~/.local/share/echolrc/models
# 方式 A：把 ggml-*.bin 或解压后的官方模型目录放进去，再在 GUI 里“导入模型…”
# 方式 B：GUI 菜单 文件 → “导入模型…” / “导入解压后的模型文件夹…”

# 3) 启动 GUI
./build-linux-gui/src/gui/echolrc-gui
```

- **内置 sherpa-onnx 运行库**：从 deb/rpm 安装时位于 `/usr/lib/echolrc/sherpa-onnx/`（`libsherpa-onnx-c-api.so`、`libonnxruntime.so`），内核会自动从该路径加载。**从源码运行**时：把官方 sherpa-onnx v1.10.45 Linux 共享库（x64: `sherpa-onnx-v1.10.45-linux-x64-shared/lib`；arm64: `sherpa-onnx-v1.10.45-linux-aarch64-shared-cpu/lib`）里的上述两个 `.so` 放到 `./sherpa/lib/`（相对当前工作目录）或 `$HOME/.local/lib/echolrc/sherpa-onnx/`（源码搜索 `exeDir/engines/sherpa-onnx/lib`、`exeDir/sherpa/lib` 等；也可直接 `export LD_LIBRARY_PATH=<目录>`），或干脆 `sudo apt install ./echolrc_0.4.0_amd64.deb` 后直接用安装好的 `echolrc-cli`（GUI 仍从源码运行亦可，共用库路径 `/usr/lib/echolrc/sherpa-onnx` 会被内核搜索）。
- **faster-whisper**：源码运行时需系统 Python 3.10+ 且 `pip install faster-whisper`（ctranslate2/PyAV 等）。安装 deb/rpm 时包内已含嵌入式 Python 3.12 运行时（`/usr/lib/echolrc/python`）。模型目录放到 `~/.local/share/echolrc/models/faster-whisper/<名称>/` 或 GUI 导入。
- **界面语言 / 外观**：GUI 菜单「设置」有“界面语言（简体中文 / English）”与“外观主题（深色 / 浅色 / 跟随系统）”两个下拉框，菜单 **设置(&S)** 中也可切换；选择立即生效并写入配置文件。启动参数可临时覆盖：`--ui-lang zh|en`、`--ui-theme dark|light`。`跟随系统` 通过 `QGuiApplication::styleHints()->colorScheme()` 读取桌面深/浅色偏好（Qt 6.5+；Wayland 下由 compositor 的 `org.freedesktop.appearance` 端口提供）。

## 5. Wayland 适配说明与运行（重点）

EchoLRC GUI 在 Wayland 会话下使用 **Qt 6 的原生 Wayland 平台插件**（`libqwayland` + `Qt6WaylandClient`），无需 X11；源码中已做以下适配：

| 适配点 | 代码位置 | 说明 |
|---|---|---|
| **应用 app_id / 桌面文件名** | `src/gui/main.cpp`：`QGuiApplication::setDesktopFileName("echolrc")` | 与 `packaging/linux-appimage/echolrc.desktop`（或发行版安装的 `echolrc.desktop`）的 `StartupWMClass=echolrc` 和文件名一致，以便 GNOME/KDE/Sway 任务栏、dock 正确识别并归组窗口、使用应用图标 |
| **窗口装饰协商** | Qt 6 默认启用 `xdg-decoration` 客户端装饰；`mainwindow.cpp` 不设置无边框窗口 | 在 GNOME（Mutter）下服务端装饰、KDE（KWin）下可配置；两种模式布局均按 1420×880 默认大小自适应，最小 1180×760 |
| **高 DPI / 分数缩放** | `main.cpp`：`setHighDpiScaleFactorRoundingPolicy(PassThrough)` | Wayland 常使用 125%/150% 分数缩放；Qt 6 直接用合成器给的逻辑 DPI，不四舍五入到 100%/200%，避免文字模糊、按钮被裁切 |
| **输入法** | Qt 使用 `text-input-v3`（Mutter/KWin/wlroots 支持） | 歌词“歌词文本”表格直接双击编辑（Qt 原生 ItemDelegate），输入法上屏由 Qt 平台插件处理；fcitx5 / ibus 需为当前会话配置的 XDG 输入法（`GTK_IM_MODULE`/`QT_IM_MODULE` 由桌面会话自动设置） |
| **剪贴板 / 拖放** | 窗口接收 `QDragEnterEvent` / `QDropEvent` 的本地文件 URL | Wayland 的 `data_device` 拖放支持把文件从 Nautilus/Dolphin 拖进任务栏；XWayland 窗口的拖放由 Qt DnD 桥接处理 |
| **屏幕捕获/自测截图** | `--screenshot <png>` 使用 `QWidget::grab()`（应用内部绘制），不依赖 Wayland 的全局截屏权限 | 可在 Wayland 会话下用于 UI 回归测试 |
| **XWayland 回退开关** | `main.cpp`：`ECHOLRC_QT_PLATFORM=xcb` 时设 `QT_QPA_PLATFORM=xcb`（仅在用户未显式设 `QT_QPA_PLATFORM` 时） | 若特定合成器/驱动上原生 Wayland 出现输入法、全局菜单或媒体后端问题，可一键切回 XWayland，功能不变 |
| **平台主题不干扰** | 应用强制 `QStyleFactory::create("Fusion")` + 自带 QSS/调色板 | 不依赖 Qt 的 `QGtk3Theme`/`KDEPlasmaTheme`，深/浅颜色完全由应用“外观主题”或“跟随系统”控制，不会出现顶栏与内容区颜色割裂 |

### 5.1 在原生 Wayland 下启动

```bash
# 大多数桌面会话已经自动设置 XDG_SESSION_TYPE=wayland 与 QT_QPA_PLATFORM（可能为 wayland 或 wayland;xcb）
echo "$XDG_SESSION_TYPE $QT_QPA_PLATFORM"
./build-linux-gui/src/gui/echolrc-gui

# 强制原生 Wayland（绕过 xcb 回退）
QT_QPA_PLATFORM=wayland ./build-linux-gui/src/gui/echolrc-gui

# 仅调试时查看 Qt 选了哪个平台插件
QT_LOGGING_RULES='qt.qpa.*=true' ./build-linux-gui/src/gui/echolrc-gui 2>&1 | grep -i 'platform\|wayland' | head
```

### 5.2 常用故障排查

| 现象 | 原因 / 处理 |
|---|---|
| 启动报 `Could not load the Qt platform plugin "wayland"` | 系统缺少 Qt Wayland 客户端插件：Ubuntu/Debian 安装 `qt6-wayland`；Fedora `qt6-qtwayland`；Arch `qt6-wayland`。用 Qt 官方安装器时已自带。临时回退：`QT_QPA_PLATFORM=xcb` 或 `ECHOLRC_QT_PLATFORM=xcb` |
| 窗口没有标题栏/不能移动（Sway、Hyprland 等 wlroots 合成器） | 这些合成器作为平铺窗口管理器不提供服务端装饰；安装 `xdg-desktop-portal-gtk`/`xdg-desktop-portal-kde` 或启用合成器装饰，Qt 默认会请求 `xdg-decoration` 客户端模式；窗口仍可通过键盘快捷键平铺/缩放 |
| 字体很小/很大或发虚 | 分数缩放见上表；也可在桌面设置里选整数缩放，或用 `QT_SCALE_FACTOR=1` 覆盖。中文缺字请安装 `fonts-noto-cjk`（Ubuntu/Debian）或 `google-noto-sans-cjk-fonts`（Fedora） |
| 播放按钮无声音 / 媒体后端报错 | Qt Multimedia 在 Linux 用 **FFmpeg 后端**（Qt 6.5+ 默认）或 GStreamer；确认已安装 `libavcodec` 等运行库（通常 ffmpeg 包已带）。无声时可先运行 `echolrc transcribe` 验证音频本身；播放仅影响试听，不影响识别 |
| NVIDIA 私有驱动下窗口黑屏/闪烁 | 新版驱动（555+）支持 Wayland 显式同步；旧驱动可设置 `QT_WAYLAND_DISABLE_WINDOWDECORATION=0` 或直接 `ECHOLRC_QT_PLATFORM=xcb` 走 XWayland |
| 启动后立即退出、终端无输出 | 用终端运行看 stderr；确认 Qt ≥ 6.4（`qmake6 -query QT_VERSION` 或查 `Qt6CoreConfigVersion.cmake`）。Qt 6.2 版本过低会找不到 Qt6 包——本工程要求 Qt 6.4+ |

## 6. 打包成 deb / rpm（可选）

项目的 Linux 打包脚本 `scripts/linux/build_packages.py`（nFPM）当前默认只打包 **CLI（`echolrc-cli`）+ 内置 sherpa-onnx / faster-whisper 运行时**；GUI 二进制可自行分发或把 `build-linux-gui/src/gui/echolrc-gui` 复制到 `/usr/bin`，并参考 `packaging/linux-appimage/echolrc.desktop` 安装桌面文件、图标。若需要 AppImage 打包脚本，请参考仓库 `packaging/linux-appimage/`。

**分发时请用 `ldd` 确认 GUI 依赖**：`ldd build-linux-gui/src/gui/echolrc-gui | grep -E 'Qt6|not found'`，并把发行版 Qt 运行库（`libQt6Widgets.so.6`、`libQt6Multimedia.so.6` 等）列为包依赖（如 `libqt6widgets6`、`libqt6multimedia6`），或改用 AppImage 自带 Qt 库。

## 7. ARM64 与从源码构建 Qt 6.8（可选）

- 发行版有 Qt 6.8 的 ARM64 包时直接 `apt/dnf install qt6-*-devel` 后按第 3 节构建。
- 否则，用 Qt 官方源码归档（`https://download.qt.io/official_releases/qt/6.8/6.8.x/single/qt-everywhere-src-6.8.x.tar.xz`，约 1 GB）在本机编译必需模块：

```bash
./configure -release -nomake examples -nomake tests -skip qtwebengine -skip qtdeclarative \
  -qt-zlib -qt-libpng -qt-libjpeg -no-openssl -no-feature-sql -prefix "$HOME/Qt/6.8.0-arm64"
cmake --build . --parallel "$(nproc)"
cmake --install .
export CMAKE_PREFIX_PATH="$HOME/Qt/6.8.0-arm64"
bash scripts/linux/build_gui.sh
```

`qtmultimedia` 默认随源码一起构建。

## 7.5 已验证记录（GitHub Actions，Ubuntu 24.04）

- 运行：`51035572038`（main `9208e39`）Linux job 全部步骤 success。
- 实际编译命令：`cmake -S . -B build-linux -G Ninja -DCMAKE_BUILD_TYPE=Release -DECHOLRC_BUILD_GUI=ON -DECHOLRC_BUILD_TESTS=ON` + `cmake --build build-linux --target echolrc-cli echolrc-gui echolrc-tests -j`。
- 依赖：`qt6-base-dev qt6-multimedia-dev qt6-wayland libgl1-mesa-dev libxkbcommon-dev fonts-noto-cjk`（Ubuntu 24.04：Qt 6.4.2）。
- 冒烟结果：`echolrc-gui` 4,412,736 字节 ELF x86-64；`ldd` 找到 `libQt6Widgets/libQt6Multimedia/libQt6Gui/libQt6Core/libQt6Network/libQt6DBus`；`--version` 输出 `EchoLRC 0.4.0`；离屏截图两张（深色中文 221,346 B；浅色英文 186,523 B，均 1420×880）已保存于 `docs/screenshots/`。
- `QT_QPA_PLATFORM=wayland` 冒烟：Qt 平台插件列表含 `wayland`、`wayland-egl`（插件已正确安装并被 Qt 发现）；因 CI runner 无 Wayland 合成器（无 `WAYLAND_DISPLAY`），`Failed to create wl_display` 为预期。**真实合成器会话未验证**。
- 音频试听在 CI offscreen 下没有 PulseAudio（日志 `pa_context_connect() failed`），不影响启动与界面渲染；本机真声卡试听未由 CI 覆盖。

## 8. 自检清单

- [ ] `cmake --version` ≥ 3.21；`ninja --version` 可用
- [ ] `qt6-base-dev`（含 Widgets）与 `qt6-multimedia-dev` / `qt6-qtmultimedia-devel` 均已安装，Qt 版本 ≥ 6.4（Wayland 还需 `qt6-wayland`）
- [ ] `ffmpeg -version` 正常
- [ ] 至少一个模型存在（内置 tiny 或导入的 ggml/sherpa/faster-whisper 模型）
- [ ] `QT_QPA_PLATFORM=wayland`（原生）或默认会话下启动成功，应用图标/窗口归组正确
- [ ] 菜单「设置」“界面语言 / 外观主题”切换后窗口立即变化并重启后保持

---

**许可**：EchoLRC 本体 GPL-3.0-or-later；Qt 6 为 LGPL-3.0/GPL-3.0（动态链接 Qt 运行库）。详见 `THIRD_PARTY_NOTICES.md`。
