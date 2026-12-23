# EchoLRC 维护审查与优先级

> **状态更新（2026-12-23）**：本文对应的 PR #1 已在维护者批准三平台 CI（run 51232475120 全绿）后合并进 `main`。维护者随后重编了 Android `.so`、修正 `reexportTask` 覆盖语义（只覆盖本任务上次产物）、把 Windows CI 的 `vcvars64.bat` 路径改为 `vswhere` 定位，并发布 v0.5.1。下文 P0/P1 的首轮修复已合并；P2/P3 仍为后续待办。

审查基线：GitHub `lymemm/EchoLRC` 的 `main` 与本地 `39be36e`（源码版本 `0.5.0`）一致。范围包括桌面队列、CLI/Qt、核心转写/导出、Android Java/JNI、CI 和发布文档。不包含第三方库的逐行审查。本次是**源码审查**；尝试使用本机 MSVC 编译时因缺少 Windows SDK/UCRT 头文件（`stddef.h`）停止，未运行 C++ 测试、Qt GUI 或 Android APK。下文将可从代码直接确认的问题与需实机验证的风险分开。

## 首轮修复状态

`fix/reliability-audit` 修复暂停锁、文本导出与 MP3 提交、批处理选项、Android 取消/完成语义和 Whisper 长音频分块，并补充回归测试和分支 CI 试用产物。桌面取消外部子进程、队列增量刷新、正式签名安装包/实机完整流程以及多引擎/GPU 验证仍单独跟踪。以下代码链接固定到原始审查基线，不代表修复后行号。

## P0 · 优先修复

| 项目 | 代码证据与影响 | 验收标准 |
| --- | --- | --- |
| 桌面队列暂停会自锁 | [TaskQueue::pause](https://github.com/lymemm/EchoLRC/blob/39be36e1de1bebaafec81439cc776aac3d3b7eda/src/service/task_queue.cpp#L136) 持有 `mutex_` 时调用 [notify](https://github.com/lymemm/EchoLRC/blob/39be36e1de1bebaafec81439cc776aac3d3b7eda/src/service/task_queue.cpp#L376)，后者再次获取同一个非递归互斥锁；[Qt 暂停按钮](https://github.com/lymemm/EchoLRC/blob/39be36e1de1bebaafec81439cc776aac3d3b7eda/src/gui/mainwindow.cpp#L1447) 直接调用它，导致 UI 卡住。 | 在锁外通知；加入带超时的服务层测试，验证暂停不会卡住、暂停期间不启动下一项、继续后可消费待处理项。 |
| 同名导出可静默覆盖已有歌词 | [exportOutputs](https://github.com/lymemm/EchoLRC/blob/39be36e1de1bebaafec81439cc776aac3d3b7eda/src/core/export.cpp#L425) 用输入文件的 stem 生成目标名，[writeTextFile](https://github.com/lymemm/EchoLRC/blob/39be36e1de1bebaafec81439cc776aac3d3b7eda/src/core/timeline.cpp#L23) 直接截断。`song.mp3`、`song.wav` 输出到同一目录时会写同一个 `song.lrc`，也可能覆盖用户原有的校对稿。 | 定义清晰的覆盖策略；默认保留已有文件，显式确认或参数才覆盖。用临时文件写入替代直接截断；测试同名输入、已有手工歌词和失败写入。 |

## P1 · 正确性与发布可信度

| 项目 | 代码证据与影响 | 验收标准 |
| --- | --- | --- |
| 混合音频批处理的导出结果不一致 | [exportOutputs](https://github.com/lymemm/EchoLRC/blob/39be36e1de1bebaafec81439cc776aac3d3b7eda/src/core/export.cpp#L441) 先生成歌词/字幕，再因非 MP3 不支持内嵌而返回失败；Android [RecognizeService](https://github.com/lymemm/EchoLRC/blob/39be36e1de1bebaafec81439cc776aac3d3b7eda/android/app/src/main/java/com/lymemm/echolrc/RecognizeService.java#L552) 对非 MP3 则跳过并提示。MP3 写入直接修改原文件，[回读重试全部失败](https://github.com/lymemm/EchoLRC/blob/39be36e1de1bebaafec81439cc776aac3d3b7eda/src/core/export.cpp#L358) 时不回滚，即使开启备份也需要用户自行恢复。 | 对非 MP3 统一“保留正常导出并提示跳过”；对真正的标签失败保留已生成文件清单并给出独立状态。MP3 在副本上写入并回读通过后替换，保存失败时原文件不变；分别测仅 USLT、仅 SYLT、两者及失败恢复。 |
| Android 取消不会中止当前识别，且任务过早显示完成 | [取消操作](https://github.com/lymemm/EchoLRC/blob/39be36e1de1bebaafec81439cc776aac3d3b7eda/android/app/src/main/java/com/lymemm/echolrc/RecognizeService.java#L146) 只取消排队任务并设置标志；[JNI](https://github.com/lymemm/EchoLRC/blob/39be36e1de1bebaafec81439cc776aac3d3b7eda/android/app/src/main/jni/echolrc_jni.cpp#L99) 的取消回调始终返回 `false`。[服务](https://github.com/lymemm/EchoLRC/blob/39be36e1de1bebaafec81439cc776aac3d3b7eda/android/app/src/main/java/com/lymemm/echolrc/RecognizeService.java#L540) 在真正导出前就持久化 `DONE/100`，进程中断时可能遗留假完成。 | 在复制、解码、推理、写盘之间统一取消语义并传到 JNI；仅在所需产物提交后持久化完成。覆盖取消、导出失败、进程被杀/恢复，以及服务退出同时加入新任务的情形。 |
| Android 的长音频 Whisper 分块依赖桌面式 FFmpeg 可执行文件 | [Android JNI](https://github.com/lymemm/EchoLRC/blob/39be36e1de1bebaafec81439cc776aac3d3b7eda/android/app/src/main/jni/echolrc_jni.cpp#L99) 使用 `transcribeStandardWav`。[核心](https://github.com/lymemm/EchoLRC/blob/39be36e1de1bebaafec81439cc776aac3d3b7eda/src/core/transcriber.cpp#L209) 对超过 300 秒的 WAV 调 `runFfmpegToWav` 执行外部程序；[Android 打包脚本](https://github.com/lymemm/EchoLRC/blob/39be36e1de1bebaafec81439cc776aac3d3b7eda/scripts/android/build_jni.sh#L15) 提供的是 `libffmpeg.so`，不是可执行文件。正常 APK 缺少该执行路径，分块会失败；需要实机回归。 | 对标准 PCM 直接分块，或复用 Android 原生 FFmpeg 库；切块放任务私有临时目录。用 5 分钟边界前后和更长样本验证产物、取消、时间戳及临时数据清理。 |
| CLI `batch` 接受但忽略部分选项 | [参数解析](https://github.com/lymemm/EchoLRC/blob/39be36e1de1bebaafec81439cc776aac3d3b7eda/src/cli/main.cpp#L95) 接受 `--out` 和 `--prompt`，但 [batch 的 QueueOptions 构造](https://github.com/lymemm/EchoLRC/blob/39be36e1de1bebaafec81439cc776aac3d3b7eda/src/cli/main.cpp#L458) 未传入；`--out` 会落回源文件目录，与单文件命令不一致。 | 支持的参数真正生效，不支持的参数报错；指定批量输出目录时保留相对路径或采取显式命名方案，避免不同子目录的同名结果碰撞。CLI 集成测试覆盖单/批量的共同参数。 |
| 核心关键路径缺自动回归，CI 没验证正式产物 | [现有测试](https://github.com/lymemm/EchoLRC/blob/39be36e1de1bebaafec81439cc776aac3d3b7eda/tests/unit_tests.cpp#L296) 主要覆盖纯逻辑和普通导出，未覆盖队列暂停/取消、真实 MP3 标签失败回滚或长音频。CI 有 Linux 离屏图和 Android JNI/debug APK 构建，但 [Windows NSIS 步骤](https://github.com/lymemm/EchoLRC/blob/39be36e1de1bebaafec81439cc776aac3d3b7eda/.github/workflows/build.yml#L78) 缺 FFmpeg staging 时跳过，上传还写死 `0.4.0`；[Wayland 命令](https://github.com/lymemm/EchoLRC/blob/39be36e1de1bebaafec81439cc776aac3d3b7eda/.github/workflows/build.yml#L36) 容忍失败。 | 加无需模型的队列和文件回归，再加 tiny 模型的短音频识别、真实 MP3 回读。把打包产物检查与编译冒烟分开；用当前版本做 Windows 安装→启动→卸载，Linux RPM/ARM64 安装，Android arm64 完整 SAF→识别→校对→导出。把有合成器的 Wayland 测试与离屏测试分别记录。 |

## P2 · 性能、兼容性与维护

- **队列和界面响应：**[桌面队列](https://github.com/lymemm/EchoLRC/blob/39be36e1de1bebaafec81439cc776aac3d3b7eda/src/service/task_queue.cpp#L353) 的每次进度通知复制整个任务表（含所有 `segments`）；[Qt](https://github.com/lymemm/EchoLRC/blob/39be36e1de1bebaafec81439cc776aac3d3b7eda/src/gui/mainwindow.cpp#L1617) 随后清空重建列表。自动导出还在[队列锁内](https://github.com/lymemm/EchoLRC/blob/39be36e1de1bebaafec81439cc776aac3d3b7eda/src/service/task_queue.cpp#L461) 执行 I/O，清空与退出同步等待工作线程。给进度节流、按 ID 增量更新、按需读取结果；把导出移出锁并补 FFmpeg/外部适配器的取消和超时。以百项队列和长时间轴测 UI 响应。
- **Android 磁盘开销与持久化：**[每次进度](https://github.com/lymemm/EchoLRC/blob/39be36e1de1bebaafec81439cc776aac3d3b7eda/android/app/src/main/java/com/lymemm/echolrc/RecognizeService.java#L575) 都重写任务表并广播；[清理已完成项](https://github.com/lymemm/EchoLRC/blob/39be36e1de1bebaafec81439cc776aac3d3b7eda/android/app/src/main/java/com/lymemm/echolrc/RecognizeService.java#L163) 只移除记录，未清理私有工作文件和产物。将进度通知与持久化分开，关键状态可靠落盘；提供可预期的工作目录清理与空间不足提示，保留用户主动导出的副本。
- **Windows 路径兼容（待回归）：**[GUI 入队](https://github.com/lymemm/EchoLRC/blob/39be36e1de1bebaafec81439cc776aac3d3b7eda/src/gui/mainwindow.cpp#L923) 等入口混用 `QFile::encodeName` 和 `QString::toStdString`；[writeTextFile](https://github.com/lymemm/EchoLRC/blob/39be36e1de1bebaafec81439cc776aac3d3b7eda/src/core/timeline.cpp#L23) 的父目录与最终文件使用不同路径构造方式。统一边界，使用中文、空格、emoji 路径覆盖音频、模型导入、字幕写出和 CLI 调用。
- **长音频性能与质量（待量化）：**[每段](https://github.com/lymemm/EchoLRC/blob/39be36e1de1bebaafec81439cc776aac3d3b7eda/src/core/transcriber.cpp#L214) 单独进入 Whisper 推理，[每次调用](https://github.com/lymemm/EchoLRC/blob/39be36e1de1bebaafec81439cc776aac3d3b7eda/src/core/transcriber.cpp#L374) 重新加载模型。先记录模型加载次数、实时率、峰值内存和分块边界漏字，再评估同任务复用模型、少量重叠与去重；保持时间戳单调并避免重复片段。
- **发布版本与文档同步：**[Gradle](https://github.com/lymemm/EchoLRC/blob/39be36e1de1bebaafec81439cc776aac3d3b7eda/android/app/build.gradle.kts#L14) 是 `versionCode = 6`，[中文 README 验证表](https://github.com/lymemm/EchoLRC/blob/39be36e1de1bebaafec81439cc776aac3d3b7eda/README.zh-CN.md#L371) 记的是 `5`；该表记录了设备安装/冷启动，[Android 构建文档](https://github.com/lymemm/EchoLRC/blob/39be36e1de1bebaafec81439cc776aac3d3b7eda/docs/ANDROID_BUILD.md#L110) 则仍写未实机运行。分开记录源码版本、发布资产实测值、验证范围和环境；CI 校验 CMake、头文件、NSIS、Android、Linux 包元数据，并更新过时的[需求矩阵](REQUIREMENTS_MATRIX.md)。为 vendored/native 包记录来源、版本、构建参数和校验值。

## P3 · 验证后再考虑的功能

- 建立各平台的“能加载运行时 / 能用指定本地模型推理 / GPU 已验证”矩阵。先用代表性音频验证 sherpa-onnx、faster-whisper、Vulkan/CUDA；不能把依赖随包、`doctor` 检测或离屏渲染当作功能通过。
- 人声分离目前是外部命令钩子，词级时间戳未形成可用的编辑与导出功能。优先做一组歌曲对照数据（无伴奏 / 有伴奏 / 多语言），明确识别和对齐质量达到什么标准，再决定是否引入本地分离模型和词级对齐；保持默认离线。

建议首批拆成三个可独立验收的改动：**暂停死锁 + 超时回归**、**无损导出与覆盖策略**、**Android 当前任务取消及完成语义**。长音频分块及发布 CI 各自独立推进，避免把修复和大规模界面重构绑在一起。
