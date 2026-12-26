# EchoLRC 架构设计

> **当前实现基线：v0.6.5.3**。本文以下各节描述已经实现的架构（时间戳为秒级 `Segment`、文件名分类模型、whisper/Qwen/sherpa/faster 引擎等）。
>
> **目标架构（0.6.4–0.6.5.3 已实施前两期基础模块，其余仍规划）**：见 [DEVELOPMENT_ROADMAP.md](DEVELOPMENT_ROADMAP.md)（分层目标、八阶段路线、验收指标）、[MODEL_MANIFEST.md](MODEL_MANIFEST.md)（模型 Manifest 规范草案）、[AUDIT_0.6.3.md](AUDIT_0.6.3.md)（基线事实审计与 P0 补丁清单）。目标是把 ASR / Alignment / Audio Pipeline / Timeline / Vocal Event / Export 分离；0.6.5.2 已新增统一时间轴类型、Token/时间戳来源、Audio Pipeline/ChunkScheduler 模块与分层接口骨架，完整迁移见路线图。
>
> **v0.6.6 ModelRegistry Phase 1 审计/设计（未实现）**：[MODEL_REGISTRY_ARCHITECTURE.md](MODEL_REGISTRY_ARCHITECTURE.md)、[MODEL_REGISTRY_DATABASE.md](MODEL_REGISTRY_DATABASE.md)、[MODEL_REGISTRY_MIGRATION.md](MODEL_REGISTRY_MIGRATION.md)、[MODEL_REGISTRY_IMPLEMENTATION_PLAN.md](MODEL_REGISTRY_IMPLEMENTATION_PLAN.md)。


## 1. 分层（与开发说明书一致）

```
┌────────────────────────────────────────────────────────────────────────────┐
│ UI 层                                                                       │
│  · Qt6 Widgets 桌面（Windows / Linux 源码）                                  │
│  · Android Java（AppCompat + Material）                                     │
├────────────────────────────────────────────────────────────────────────────┤
│ 应用服务层                                                                   │
│  · TaskQueue（src/service）：单文件/批量、暂停/继续/取消/清空/重试、进度回调   │
│  · Android RecognizeService（前台服务）+ TaskModel 持久化                    │
│  · 配置（Config JSON）、模型目录管理                                         │
├────────────────────────────────────────────────────────────────────────────┤
│ 统一抽象核心层 libasrcore（include/echolrc/echolrc.h）                       │
│  · 时间轴：解析/生成 LRC、SRT、VTT、TXT；偏移、合并、拆分、归一化、长句切分     │
│  · 模型：分级（轻量/均衡/高精度/中文专属）、导入、扫描、设备建议               │
│  · 音频预处理：FFmpeg 独立进程（Windows/Linux）；Android 内嵌 libavformat 解码 │
│  · 多引擎调度：whisper.cpp（内置）/ 外部本地进程适配器（sherpa-onnx、faster）  │
│  · 标签：TagLib 2.1.1 ID3v2.4 USLT + SYLT 读写、备份                         │
├────────────────────────────────────────────────────────────────────────────┤
│ 本地资源层：用户本地模型、本地音频、本地输出文件（无云、无网络）                 │
└────────────────────────────────────────────────────────────────────────────┘
```

## 2. 公共 C++ 接口（`include/echolrc/echolrc.h`）

| 组 | 主要 API | 说明 |
|---|---|---|
| 数据结构 | `Segment{start,end,text}`、`LrcMetadata` | 秒为单位；UTF-8 |
| 时间轴 | `toLrc/toSrt/toVtt/toTxt`、`parseLrc/parseLrcMetadata`、`shiftSegments`、`mergeSegments`、`splitSegment`、`splitSegmentByText`、`normalizeSegments`、`splitLongSegments` | 纯函数、可单测 |
| 模型 | `classifyModel`、`scanModels`、`importModel`、`tierLabel`、`recommendForDevice`、`parseEngine`、`listEngines` | 引擎完全解耦于 UI |
| 配置 | `defaultConfigPath`、`loadConfig`、`saveConfig` | nlohmann/json |
| 音频 | `runProcessArgs`、`findFfmpeg`、`findFfprobe`、`wavDurationSeconds`、`probeAudioDuration` | 跨平台进程捕获 stdout+stderr |
| 识别 | `transcribeFile`（完整管线）、`transcribeStandardWav`（已标准化 WAV）、`runWhisperEngine` | 回调 `ProgressFn(int,string)`、`CancelFn()` |
| 导出 | `exportOutputs` | 写 LRC/SRT/VTT/TXT；可选内嵌 MP3 标签 |
| 标签 | `writeMp3Lyrics`、`readMp3Lyrics` | USLT + SYLT，返回回读结构 |
| 诊断 | `diagnostics()` | 平台、线程数、FFmpeg、TagLib、whisper 是否启用 |

## 3. 识别管线

```
音频输入 (MP3/WAV/FLAC/M4A)
  │  [Android] MediaBridge.convertToWav（libavformat/libavcodec/libswresample → 16k mono s16 WAV）
  │  [桌面]   prepareAudio：
  │            可选 separationCommand（{input}/{output} 占位的本地人声分离命令）
  │            FFmpeg: -vn -map_metadata -1 -ac 1 -ar 16000 -sample_fmt s16 -c:a pcm_s16le -f wav
  │            可选 -af afftdn=nf=-25（--denoise） / loudnorm（--normalize）
  ▼
标准 WAV（16kHz mono 16-bit PCM，时长 = dataBytes / byteRate）
  │  [whisper.cpp 路径]
  │    时长 > 300s → FFmpeg 分块（5 分钟，无重叠）到 chunk_N.wav
  │    读取 WAV 的 PCM int16 → float [-1,1]
  │    whisper_full(ctx, params, pcm.data(), n)：
  │       beam search (beam_size=5), detect_language(语言=auto), token_timestamps=true,
  │       suppress_nst=true, max_len=0, initial_prompt(可选), abort_callback=取消,
  │       progress_callback → 10..97%
  │    取 whisper_full_n_segments / t0,t1（10ms 单位）/ text
  │    分块时间整体加 chunkStart；结果自动语言 whisper_lang_str(whisper_full_lang_id)
  │  [外部适配器路径]
  │    sherpa-onnx / faster-whisper：运行 ECHOLRC_*_CMD 指向的本地程序，
  │    追加 --input wav --model path --language lang --output-json tmp.json [--translate]
  │    读取 JSON [{start,end,text}]
  ▼
时间轴校正
  · start/end += offsetSeconds
  · 长句切分（maxSegmentChars>0）→ 按 UTF-8 码点时间比例切分
  · normalizeSegments：排序、去重叠、去被包含、零时长补 2 秒/顺延下一句、负值归零、裁剪到音频时长
  ▼
导出 / 校对 / 内嵌
```

`whisper_full` 的有效音频下限：代码要求 PCM 至少 1600 采样（0.1 秒），否则返回中文错误而非崩溃。

## 4. 时间轴语义

- LRC 时间码：`[mm:ss.cc]`（百分秒四舍五入）；`toLrc(offset)` 在元信息中输出 `[offset:毫秒]`（仅当 offset 非零）并同时显示平移后的时间。负偏移钳制到 `[00:00.00]`。
- SRT/VTT 毫秒精度（`std::llround(seconds*1000)`）；VTT 文本转义 `& < >`。
- LRC 解析器兼容：
  - `mm:ss`、`mm:ss.x`、`mm:ss.xx`、`mm:ss.xxx`
  - `mm:ss:xx`（旧式：最后一段为百分秒，按 2 位小数）
  - `h:mm:ss.xxx`（小时为第一段）
  - 一行多时间标签（同一文本出现在多个时间）
- 解析时对相邻分段：`end = 下一句起点`（最后一句 +5s）。元信息 `[ti:] [ar:] [al:] [by:]`。
- TXT 以 UTF-8 BOM 开头，便于旧版 Windows 记事本识别。
- `normalizeSegments` 策略：空文本删除、负时间归零、超时长裁剪、稳定排序、包含关系去重、部分重叠时截断前一句末尾到后一句起点（间隔 <0.05s 时顺延后一句起点）、零时长时 `end = min(下一句起点或+2s, start+2s)`（无下一句时 +2s；最终保证 > start）。

## 5. 模型分级与设备建议（`src/core/models.cpp`）

- 分级判断顺序：`sensevoice/sense-voice/paraformer` → chinese（sherpa-onnx）；`.onnx` → balanced/sherpa-onnx；`large` → high（desktop only）；`medium`、`small` → balanced；`base`、`tiny` → light；`.gguf` → other；其余 unknown。
- `mobileFriendly=false` 仅 large；Android 文案提示不要 large。
- `recommendForDevice()`：线程数 ≥8 的桌面建议 light/balanced/high；否则 light/balanced；Android 建议 light/balanced 且明确不推荐 large。
- `importModel` 对目录递归复制，若同名目标已存在且不是同一路径 → 自动改名 `name-1.ext`，永不覆盖。
- `scanModels` 只列非递归的 `.bin/.onnx/.gguf` 且跳过 `tokenizer`/`tokens.txt` 相关文件。

## 6. MP3 标签写入（`src/core/export.cpp`，v0.5.1 起事务化）

- 自定义 `Utf8FileStream : TagLib::IOStream`：Windows 用 `_wsopen_s`/`_wsopen` 宽字符路径 + 64 位块读写与 fsync（POSIX 用 `open/fsync`）；修复大块写入截断与错误检测。
- `writeMp3Lyrics(mp3, segments, meta, backup, error, writeUslt, writeSylt)`：两个标签可独立开关。替换时只移除 description=`EchoLRC` 的 USLT 帧与（当 writeSylt）全部 SYLT 帧；新建 USLT（UTF-8，LRC 全文）与 SYLT（`AbsoluteMilliseconds`，每个分段一个 `SynchedText(ms, text)`，文本换行→空格）；标签缺失时补 title/artist（不覆盖已有）。
- 写入不再直接改原文件：`ScratchDirectory` 在原 MP3 同目录建临时目录并复制原件；在副本上写 → **回读校验**（USLT 对比整段 LRC 文本；SYLT 对比句数、每句毫秒与文本）→ 通过后 `copyBackup` 生成 `<path>.bak` 再 `publishFile` 原子替换（Windows `MoveFileExW`；Linux `renameat2(RENAME_NOREPLACE)`/rename）。失败/不一致则重试，最多重试 3 次（共 4 次尝试），原文保持不变；最终错误为用户文案 `往 <文件> 文件中导入歌词失败，原因：“…”`。
- `readMp3Lyrics`：读 USLT 文本与 SYLT 原始列表（不再在内部 `normalizeSegments` 填 end；导入编辑器时再按音频时长 normalize）。
- 纯文本导出同理：`writeTextFile(..., overwrite)` 经临时目录 + `publishFile` 原子发布；`ExportOptions.overwrite` 默认 false（同名已存在时所有格式统一用 `name (2)` 编号），`--overwrite` / `reexportTask` 显式覆盖。`reexportTask` 从本任务 `outputFiles` 反推上次基名（如 `song (2)`）后覆盖该基名，绝不覆盖目录里别人预先存在的同名歌词。新增 `src/core/file_transaction.h`（`ScratchDirectory`/`publishFile`）。

## 7. 任务队列（`src/service/task_queue.*`）

- `TaskQueue`：`worker_` 线程 + `mutex_`/`cv_`；`paused_` 为 true 时 `cv_.wait` 不领取新任务（当前运行的任务不被中断）；`cancelActive_` 由 transcribe 的 `CancelFn` 查询（whisper.cpp `abort_callback` 每步检查）；`stopping_` 用于 `clear(true)` 停止。v0.5.1：`pause()/cancelAll()` 等所有 `notify()` 都在锁外调用（此前 pause 持锁重入 mutex 会死锁卡死 UI）；`start()` 仅在没有 worker 时新建线程；`exporting` 标志阻止产物提交期间移除/取消；`TaskItem.warning` 保留非 MP3 跳过内嵌等提示。
- 任务完成后的导出在锁外执行（`exporting=true` 仅在提交产物期间置位），带 USLT/SYLT 独立选项；导出失败/重试只影响该任务。
- 队列状态：Pending / Running / Done / Failed / Cancelled / Paused（Paused 枚举保留，pending 任务统一显示「已暂停」文案）。
- 任务完成后用 `exportOutputs` 按队列选项写所有格式；可用的 `embedUslt`/`embedSylt` 独立控制 MP3 标签。`QueueOptions`（v0.5.1）新增 `initialPrompt/offsetSeconds/outputDir/inputRoot/overwrite`：CLI batch 保留输入子目录并应用这些选项。
- `splitTask/mergeTask/shiftTask/setTaskSegments` 修改内存中的分段；`reexportTask` 重新写文件（覆盖本任务上次产物）；`retryTask` 把 Failed/Cancelled 改回 Pending。`clear(true)` 取消运行并 join。新增 `src/core/standard_wav.h`：Android 直接按 300 s PCM 帧分块走 `runWhisperPcm()`（不再调用 ffmpeg.exe）。
- GUI 通过 `setListener` 接收 `QueueSnapshot`（`QMetaObject::invokeMethod(..., Qt::QueuedConnection)` 投递主线程）。
- 快照复制所有 `TaskItem` 以脱离锁。

## 8. 桌面 GUI（`src/gui`）

- 引擎列表（v0.6.5.2）：whisper.cpp / qwen3-asr / sherpa-onnx / faster-whisper。`qwen3-asr` 由 `src/core/qwen3_asr.cpp` 实现：transcribe.cpp 共享运行时 + Silero VAD（VAD 段为句级边界，段内按标点/字符比例分时），不读取 `useGpu`、`translate`；GPU 仅 whisper.cpp Vulkan。
- `MainWindow`：QMainWindow + 六个 QDockWidget 工具窗口（项目/任务队列/识别参数/播放器/时间轴/歌词校对），默认左列项目+队列、右列四块；可停靠/合并标签/浮动，`ui/dockState` 持久化。模型按引擎 family 与「模型分级」过滤；任务队列支持自动识别/失败重试/移除运行中任务。
- `TimelineView`：自绘 QWidget（QPainter），两条 lane 交错排布字幕块，悬停/点击事件，选中同步表格行；绘刻度尺（根据总时长自适应 1/5/15/60/300 秒步长）。
- 参数控件（v0.5.1）：引擎/本地模型/模型分级/语言/CPU 线程，格式 LRC/SRT/VTT/TXT、SYLT/USLT 独立内嵌开关、备份/GPU/翻译；降噪/响度归一化已从界面移除；`QListWidget` 任务列表、可编辑 `QTableWidget`、`QMediaPlayer + QAudioOutput` 本地试听。
- 菜单：文件（添加文件/文件夹、导入 LRC、导入模型、导出、退出）、编辑（合并/拆分/偏移 ±0.5s）、帮助（诊断/关于）。
- 异步：`TaskQueue` 工作线程 → `applySnapshot`（主线程 QueuedConnection）。
- 截图/测试入口：`--screenshot <png>`（0.9 秒后 `grab().save` 退出）、`--audio <file>`（加入任务列表）。`loadAudioForTest` 添加音频，`prepareScreenshotForTest` 添加演示分段（不写磁盘）。
- 样式：`appStyleSheet()` 内联 QSS（深色）。应用图标由 `makeAppIcon()` 运行时绘制（QPixmap/QPainter），Windows exe 图标与版本来自 `resources/windows/app.res`。

## 9. Android

- 见 [ANDROID_BUILD.md](ANDROID_BUILD.md)：Java 层（`MainActivity`、`RecognizeService`、`LyricsEditActivity`、`TaskAdapter`、`TaskModel`、`ModelStore`、`NativeCore`、`MediaBridge`、`LrcUtils`、`WavInfo`）与 JNI（`echolrc_jni.cpp`、`media_ffmpeg.cpp`）。
- 线程模型：UI 线程读 `RecognizeService.snapshot()`（深拷贝），工作线程在 `GLOBAL` + 每任务 `t.lock` 下读写；文件持久化写 `tasks.json`（原子 rename）。
- 前台服务：`startForeground` + 通知渠道 `echolrc_recognize`；`START_STICKY`；结束时 `stopForeground(DETACH)` + `stopSelf()`。Manifest 仅声明 `FOREGROUND_SERVICE`、`FOREGROUND_SERVICE_DATA_SYNC`、`POST_NOTIFICATIONS`。

## 10. 对开发说明书阶段 4（高级功能）的落实

| 项 | 现状 |
|---|---|
| 本地人声分离 | `Config.separationCommand` / `--separation` 对应配置项 `separationCommand`：执行用户提供的命令，将 `{output}` 作为人声 WAV 输出并送入识别；成功使用，失败回退原音频。未内置 Demucs/MDX/UVR |
| 词级精准对齐 | whisper.cpp `token_timestamps=true`（用于提高时间戳精度）；未暴露词级界面与 WhisperX 对齐 |
| 自定义热词 | CLI `--prompt` 透传 whisper.cpp initial_prompt（用于领域词汇/上下文提示）；未做本地词典文件管理 |
| GPU 加速 | CMake `-DECHOLRC_WITH_VULKAN=ON`（ggml Vulkan，默认 OFF；**Windows 0.5.2 发布包已启用**并实测 NVIDIA RTX 3060 `Vulkan0 backend`，见 RELEASE_NOTES）；`--gpu`/`useGpu` 只传 `whisper_context_params.use_gpu`，无 GPU 后端时 whisper.cpp 打 `no GPU found` 回退 CPU；CUDA 未内置 |
| 完整模型管理 | 模型分级、目录导入、重名保护、设备建议、GUI/Android 模型列表；无联网下载 |

## 11. 构建系统（`CMakeLists.txt`）

- 所有 C++ 目标与选项见 [BUILD.md](BUILD.md) §2/§4。
- `whisper.cpp`、`ggml`、`taglib` 作为 `EXCLUDE_FROM_ALL` 子目录，只构建被依赖目标。
- TagLib 2.x 的分散头文件被 `file(GLOB_RECURSE taglib/*.h;*.tcc)` + `configure_file(COPYONLY)` 扁平化到 `build/taglib-include/taglib/`，`asrcore` 以私有 include 目录引用；`taglib_config.h` 取自 `build/taglib/taglib_config.h`（TagLib 2.1.1 输出位置），`taglib_export.h` 来自源码目录。
- `ECHOLRC_TAGLIB_VERSION` 从 `toolkit/taglib.h` 的宏解析（2.1.1），作为 CLI `doctor` 显示的编译期字符串。
- 编译选项关闭第三方警告（`WHISPER_ALL_WARNINGS=OFF`、`GGML_ALL_WARNINGS=OFF`、`GGML_OPENMP=OFF`、`GGML_NATIVE=OFF`、`GGML_VULKAN` 跟随 `ECHOLRC_WITH_VULKAN`），保证可移植二进制（不假设构建机 CPU 特性）。
- Windows 定义 `_WIN32_WINNT=0x0A00`、`WINVER=0x0A00`、`NOMINMAX`。
- Android：JNI 子工程 `add_subdirectory(repoRoot)` 并强制 `ECHOLRC_ANDROID_SHARED=ON`、关闭 GUI/CLI/测试，并链接 `third_party/ffmpeg-android/lib/libffmpeg.so`。
