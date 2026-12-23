# EchoLRC 维护指南

## 项目与入口

EchoLRC 是离线音频转写、歌词校对和字幕导出工具。桌面端由 C++17/CMake 核心、CLI 和 Qt 6 Widgets/Multimedia GUI 组成；Android 使用 Java、JNI 和同一 C++ 核心。

| 范围 | 入口 |
| --- | --- |
| 公共接口、ASR、时间轴、模型、导出和 ID3 标签 | `include/echolrc/`、`src/core/` |
| 桌面队列、CLI、Qt 界面 | `src/service/`、`src/cli/`、`src/gui/` |
| Android 前台服务、SAF、歌词校对与 JNI | `android/app/src/main/java/com/lymemm/echolrc/`、`android/app/src/main/jni/` |
| 测试、构建和发布 | `tests/`、`scripts/`、`tools/`、`packaging/`、`.github/workflows/build.yml` |

优先阅读与改动相关的 [架构](docs/ARCHITECTURE.md)、[桌面构建](docs/BUILD.md)、[Linux GUI](docs/LINUX_GUI_BUILD.md)、[Android](docs/ANDROID_BUILD.md) 或 [发布说明](docs/RELEASE.md)。待办和审查证据见 [维护审查与优先级](docs/MAINTENANCE_AUDIT.md)。若文档与源码不一致，先核对实际构建、调用路径和对应版本，不把历史验证当成当前结果。

## 改动约束

- 保持默认运行离线；不新增联网、遥测、账户或云 API 依赖。Android 继续用 SAF 访问用户选择的文件，保持不申请 `INTERNET`；保留本地日志默认关闭的行为。
- 共享行为优先在 C++ 核心修复；改公共选项、时间轴、导出或引擎行为时，检查 CLI、Qt 和 JNI 的调用差异。维持 C++17 和 UTF-8 路径边界；验证包含中文、空格和非 ASCII 字符的路径。
- 队列状态在锁内更新；在锁外通知监听器，避免在队列锁内做磁盘 I/O 或等待外部进程。Qt 控件只在主线程更新；Android 核对 `GLOBAL`、任务锁以及后台回调的生命周期。
- 导出或标签改动使用临时目录与 `tests/fixtures/` 的副本，不覆盖仓库里的音频。保留 USLT/SYLT 独立开关、默认备份和回读校验；为同名文件和失败后的原文件完整性补回归测试。
- 保持中英文文案同步（桌面 `src/gui/ui_strings.inc`，Android `res/values*/strings.xml` 以及现有 `Prefs` 映射）；面向用户的行为变更同步 `README.md` 与 `README.zh-CN.md`。
- 避免无关地更新 `third_party/`、模型、预编译 `.so` 或资源二进制。改动影响 Android 原生代码时重编 JNI 与核心库后再打包验证；如果当前环境不能重编，明确说明，不能把使用旧库的 APK 当成验证结果。发布密钥、凭据和本地配置不得提交。

## 构建与验证

桌面核心/CLI（CMake、Ninja 与 C++ 工具链；Windows 请先加载 MSVC 开发环境）：

```text
cmake -S . -B build-dev -G Ninja -DCMAKE_BUILD_TYPE=Release -DECHOLRC_BUILD_GUI=OFF -DECHOLRC_BUILD_TESTS=ON
cmake --build build-dev --target echolrc-cli echolrc-tests
ctest --test-dir build-dev --output-on-failure
```

- **Qt GUI：**使用独立构建目录，启用 `ECHOLRC_BUILD_GUI`，安装匹配编译器的 Qt6 Widgets/Multimedia，再编译 `echolrc-gui`。`--version` / `--screenshot` 只验证启动与渲染；涉及任务、编辑或播放时另测交互。
- **Android：**按 [Android 构建说明](docs/ANDROID_BUILD.md) 重编原生库（Linux：`scripts/android/build_jni.sh`；Windows：`tools/build-android-jni.cmd`），再从 `android/` 运行 `./gradlew assembleDebug` 或 `./gradlew.bat assembleDebug`。受影响的功能须在 arm64 设备上验证；发布包必须用正式签名，不以 debug 包替代。
- **CI 试用产物：**`fix/**` 分支触发构建；下载 GitHub Actions 的 Windows 便携版（识别需本地 FFmpeg）、Linux CLI/GUI 或 Android debug APK。它们不是正式发布包；签名不同的 debug APK 不能覆盖正式版，避免为了测试卸载含本地数据的正式版。
- **行为回归：**使用小型 fixture 和带超时的测试覆盖失败及取消。变更导出和标签时验证生成内容、回读结果和备份；变更安装包时检查最终包而非暂存目录。交付时写明实际运行了哪些检查，以及哪些因工具链、设备或模型缺失未运行。
