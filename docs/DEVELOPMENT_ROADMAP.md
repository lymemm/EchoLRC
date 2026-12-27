# EchoLRC 目标架构与分阶段改造路线

> 状态：**v0.6.4–v0.6.5.3 已实施基础/一致性/发布工程改造**。v0.6.4：统一时间轴类型/Whisper Native Token/时间来源、Audio Pipeline/ChunkScheduler、接口骨架、内置模型 Manifest/Android/CI；v0.6.5–v0.6.5.2：TimelineClock/TimelineEditor、Token 编辑一致性、审查边界修复（不均匀 Token 边界/缺失时间戳保留/归一化来源降级/时钟防御）、Android 事务+crash recovery+cache、CI tag require-all + APK 校验；v0.6.5.2：固定 v0.6.3 Release 归档恢复大模型（prepare_release_models.py）、tag CI 真正执行完整门禁、Android 缓存调用链修正与原子完整性缓存、JVM 故障注入测试进入 CI。v0.6.5.3 补：Windows tag job 实际恢复 Qwen Q8 并在暂存后校验最终便携包模型+CLI 模型发现；Android versionCode 唯一映射强制校验。其余阶段仍为规划，详见 RELEASE_NOTES v0.6.5.2。审计历史基线为 v0.6.3（`d25884d`）。
> **v0.6.6 Phase 1 已完成（仅审计与设计，未开始 Phase 2）**：模型管理现状调用链、问题、目标架构、SQLite/迁移方案、测试与分阶段任务见 [MODEL_REGISTRY_ARCHITECTURE.md](MODEL_REGISTRY_ARCHITECTURE.md)、[MODEL_REGISTRY_DATABASE.md](MODEL_REGISTRY_DATABASE.md)、[MODEL_REGISTRY_MIGRATION.md](MODEL_REGISTRY_MIGRATION.md)、[MODEL_REGISTRY_IMPLEMENTATION_PLAN.md](MODEL_REGISTRY_IMPLEMENTATION_PLAN.md)。本阶段未修改 C++/Java，当时运行版本 0.6.5.3；现为 0.6.6。
> **v0.6.6 Phase 2 已实现（Domain Model & SQLite Repository）**：新增 `include/echolrc/model/`（ModelDescriptor/Instance/ModelCapabilities/ModelIntegrityStatus/Result/错误码、sqlite_migrations/sqlite_repository）、`src/core/model/`、vendored SQLite 3.45.0、`tests/model_registry/model_registry_tests.cpp`（256 checks）；CMake/CTest/Android NDK JNI 构建已接入。SQLite 3.55.0（vendored）；审查后已修复恢复安全（临时库校验→安全快照→替换/回滚）、preference 类型约束、terminal 全字段不可变/禁删、统一 bind 错误处理；Schema Fingerprint 完整结构校验与回滚失败测试；修复3：校验改为完整 canonical snapshot 逐字节比较（FNV 仅诊断 ID）。（此段为 Phase 2 完成时记录：当时 Phase 3 未开始、运行版本 0.6.5.3；当前已到 Phase 3 fix2、运行版本 0.6.6。）状态模型按审查修订：integrity 与 enabled 分离，DISABLED 不再是完整性问题；设计文档同步更新。
> **v0.6.6 Phase 3 已实现 + fix1 + fix2 + fix3（收尾）**：`ModelFileStore`/`ObjectStore`/SHA-256/import-delete journal recovery/引用安全 GC；fix1：同 root 生命周期事务锁、POSIX openat/O_NOFOLLOW/linkat 与 Windows reparse/独占创建、目录 fsync 错误分级、Repository 操作不变量；fix2：`.locks` 与 `store.lock` 防 symlink、真实跨进程锁测试（子进程 `--hold-store-lock`）、事件同步并发测试（移除 150ms 固定 sleep）、Windows 目录句柄 guard 阻止目录替换 + junction reparse 测试、Windows `MOVEFILE_WRITE_THROUGH` 持久化策略与移除被忽略的 syncDirectory、清理历史版本文档。fix3：新增 `lock:contention`/`lock:acquired` 观察事件并在真实 OS 竞争后断言；Windows staging/object/quarantine 改为句柄驱动校验、发布后核对身份+重读 SHA 并撤销失败发布、句柄 `DELETE` 删除；模型测试 285 checks。运行时 **0.6.6** / Android **versionCode 18**（尚未打 tag）。`tests/model_registry/model_file_store_tests.cpp` 265 checks（Windows 本地；Linux 额外执行文件 symlink 子场景）；保持旧 ASR/扫描/Resolver/UI 未改；Android 现有 Java ModelFileTransaction/SAF 未改，C++ 已通过 NDK 编译；真实 ModelLease、Android JNI/SAF adapter、Inspector、旧模型批量迁移仍为后续。
> 来源：用户提供的《EchoLRC 离线 ASR 项目完整改造计划、技术框架与实施方案》与《补充.md》，结合 0.6.5.2 源码核对后固化到仓库。原始方案中的外部链接为二手 OCR 文本，**不能作为模型/许可证的最终依据**；正式发布前必须锁定官方仓库、文件字节数、SHA-256 与许可证。

## 1. 产品定位

把 EchoLRC 从「以 whisper.cpp 为主、单一 ASR 路径的转写工具」演进为：

**跨平台、完全离线、多 ASR 引擎、可插拔 Alignment、支持语音与歌声、统一时间轴、多格式导出的音频识别工作台。**

平台范围：Windows x64（主开发/测试）、Linux x86_64、Android ARM64；iOS/macOS 仅架构预留，不是第一阶段交付目标。

### 四条设计原则

1. **ASR 与 Alignment 分离**：ASR 负责识别内容；Alignment 负责把已知文本对齐到音频。模型没有原生时间戳时，由独立对齐模型补齐；不能把估算时间伪装成对齐结果。
2. **模型与运行时分离**：统一 `IAsrEngine` / Adapter 接口；一个模型需要对应的 Runtime Adapter，但任何一款模型都不能绑死整个应用。Manifest 只描述模型，不负责执行。
3. **安装包与模型资源分离**：安装包最多内置一款 ASR 模型（候选：Whisper large-v3-turbo Q5_0）；Alignment 单独下载/导入；安装包目标 < 1.5 GB，硬上限 < 2 GB。
4. **统一数据结构、保留原始信息**：模型原始输出、规范化文本、用户编辑文本、时间戳来源、置信度、气音事件必须分别保存；内部时间以原始音频采样位置为准。

## 2. 目标分层

```
应用层       桌面 Qt6 UI / Android UI / CLI / 编辑器 / 导出 / 任务管理
                    ↓ 只调用业务接口，不直接调 ASR 底层 API
业务服务层   TranscriptionService / LyricsService / AlignmentService / ModelService / TaskManager
                    ↓
核心引擎层   Audio Pipeline（Decoder / Preprocessor / ChunkScheduler / TimelineMapping）
             ASR Engine（IAsrEngine）       Alignment Engine（ISpeechAligner / ISingingAligner）
             Vocal Event Engine             Timeline Engine
             Text Processor                 Export Engine
                    ↓
模型适配层   Whisper / Qwen3 / Fun-ASR / sherpa-onnx / ... Adapter + ModelRegistry / ModelStore
                    ↓
运行时       whisper.cpp / transcribe.cpp / ONNX Runtime / 经验证的其它后端
                    ↓
基础设施     FFmpeg / 文件系统 / 线程 / 日志 / 缓存 / 模型存储
```

关键边界：上层业务不依赖具体模型；模型 Adapter 不理解歌词/导出业务。不要为了「统一」把不同架构的模型强塞进一个推理框架。

## 3. 核心模块职责（目标）

| 模块 | 职责 |
|---|---|
| AudioDecoder | 解码 MP3/WAV/FLAC/M4A/OGG 等为分析/识别可用的音频 |
| AudioPreprocessor | 重采样、声道映射、音量处理；歌曲模式避免激进降噪 |
| ChunkScheduler | 按任务类型、模型限制与音频情况分块、重叠与时间映射 |
| AsrEngine | 统一 ASR 生命周期：loadModel → recognize(audioChunk) → unloadModel |
| ModelRegistry / ModelStore | Manifest 发现、校验（SHA-256/大小/必需文件）、安装、升级、删除 |
| SpeechAligner / SingingAligner | 语音/歌声强制对齐与字词级时间定位（两个接口） |
| VocalEventDetector | 吸气、叹气、笑声、哼唱等非语言事件（独立于歌词文本） |
| TimelineEngine | 合并、偏移、重叠去重、统一时间轴；保留编辑记录 |
| TextProcessor | 规范化、中文简繁转换（OpenCC，仅中文）、保留口语词/重复词 |
| ExportService | LRC/Enhanced LRC/SRT/VTT/ASS/TXT/MP3 SYLT·USLT |
| TaskManager | 取消、进度、断点续识，任务 checkpoint 持久化 |
| RuntimeManager | 运行时可用性、版本、平台能力检查 |

## 4. 关键数据与接口（目标草案）

### 4.1 统一时间轴

- `Token { text; startSample; endSample; confidence; }`
- `Segment { id; startSample; endSample; rawText; normalizedText; editedText; tokens; confidence; timestampSource; }`
- `RecognitionResult { success; engineId; modelId; detectedLanguage; sampleRate; segments; vocalEvents; error; }`
- `TimestampSource { Unknown, Native, ForcedAlignment, Estimated, Manual }`
- `VocalEvent { id; type; startSample; endSample; confidence; }`
- 内部时间单位用 `int64_t` 采样位置 + `sampleRate`，显示/导出时才转为秒、毫秒或 LRC 百分秒。旧 `Segment{double start,end; string text;}` 保留为兼容入口，通过转换器迁移。

### 4.2 核心接口（草案，正式实现需补错误码/进度/取消/生命周期）

- `IAsrEngine`：`info()`、`loadModel()`、`recognize(audioChunk, options, progress, cancel)`、`unloadModel()`。
- `ISpeechAligner` / `ISingingAligner`：`align(audio, tokens/text)`。先接 Qwen3-ForcedAligner；歌声对其不能直接假定准确。
- `IModelAdapter`：`adapterId()`、`canLoad(manifest/descriptor)`、`capabilities()`、`createAsr()/createAligner()`。
- `ITextProcessor`：`normalize()`、`convertChinese()`。
- 统一错误至少覆盖：MODEL_NOT_FOUND、MODEL_INVALID、MODEL_HASH_MISMATCH、MODEL_UNSUPPORTED、RUNTIME_NOT_AVAILABLE、AUDIO_DECODE_FAILED、AUDIO_FORMAT_UNSUPPORTED、ASR_INFERENCE_FAILED、ALIGNMENT_FAILED、INSUFFICIENT_STORAGE、TASK_CANCELLED、OUT_OF_MEMORY。

## 5. 模型与 Alignment 规划（目标，未锁定发布）

### 5.1 六款 ASR（三个家族）

| 模型 | 参考体积 | 运行时 | 定位 |
|---|---:|---|---|
| Whisper large-v3-turbo Q5_0 | ~574 MB / 547 MiB | whisper.cpp | **建议的内置默认模型**（通用语音、原生时间信息） |
| Qwen3-ASR-0.6B Q8_0 | ~805–850 MB | transcribe.cpp | 歌词/歌曲/多语言重点验证（无原生时间戳，需 Alignment） |
| Fun-ASR-MLT-Nano Q4_K | ~897 MB | Fun-ASR Adapter（待验证） | 多语言备选（31 语言） |
| Whisper large-v3 Q5_0 | ~1.1 GiB | whisper.cpp | 高精度语音备选 |
| Fun-ASR-MLT-Nano Q8_0 | ~1.27 GB | Fun-ASR Adapter（待验证） | 高精度多语言备选 |
| Qwen3-ASR-1.7B Q4_K | ~1.49 GB | Qwen3 Adapter（待验证） | 高参数量备选；**实测文件 < 1,500,000,000 bytes 才进入 Release** |

> 以上是待落地的选定范围，不是当前 0.6.5.2 的发布事实。当前 0.6.5.2 安装包内置 Qwen3-ASR-0.6B Q8_0（Windows）/ Q4_K_M（Android，local 打包时加入 assets）以及 tiny 回退；若改为只内置 Whisper Turbo Q5_0，需要单独下载/验证/锁定 SHA 与许可，且会改变安装包内模型与默认引擎，必须在后续阶段明确决策与迁移方案。
> Fun-ASR、Qwen3-1.7B 的第三方 GGUF 转换及所有体积必须先验证，不承诺未测试模型可运行。

### 5.2 Alignment

- 首选 **Qwen3-ForcedAligner-0.6B**，单独下载/导入，不进安装包；候选 GGUF Q4_K/Q5_0/Q8_0 与 ONNX INT8 均为第三方转换资产，须先验证 tokenizer、音频前端、算子、动态长度与 Android arm64。
- 优先评估 ONNX Runtime Adapter 做跨平台 Alignment；ASR 仍按家族使用 GGUF/GGML/ONNX。
- 语音对齐 ≠ 歌声对齐：`ISpeechAligner` 先接 ForcedAligner；`ISingingAligner` 先做歌词文本/声学边界修正与人工校准，专用歌声对齐与 CTC 留后续研究。
- 无 Alignment 时：Whisper 用 Native；Qwen 用 VAD 边界并明确标记 Estimated；Fun-ASR 用可用原生/分块边界。**估算必须标为 Estimated / ForcedAlignment / Native 等来源。**

### 5.3 歌曲/气音/文本

- 歌曲模式默认：关闭激进降噪、默认关闭 VAD 切分、保留原始立体声与原始识别文本、不自动删重复/口语词；人声分离可选，仅辅助 ASR，原始音频仍为时间轴基准。
- 气声唱法保留在音频中；独立声音事件（吸气/叹气/笑声/哭泣/哼唱/清嗓等）单独 `VocalEvent` 存储，不混入歌词。
- `TextProcessor`：中文才做简繁转换；日语汉字不套中文规则；保留 `rawText` / `normalizedText` / `editedText`；OpenCC 作为后续依赖。

### 5.4 长音频与任务

- `ChunkScheduler` 按场景配置：普通语音 45–90 秒 / 2–4 秒重叠 / VAD 开；歌曲 20–40 秒 / 2–4 秒重叠 / VAD 默认关；Rap 15–30 秒；会议 60–90 秒。初始值须测试调整。
- 不丢失边界文字、不重复输出、不误删歌曲重复歌词、恢复原音频全局时间轴；支持断点续识（已完成分块不重复推理、失败分块单独重试、用户修改不被自动覆盖）。
- 原始音频/ASR 单声道/可选人声分离轨与时间映射均保留；长音频一次任务尽量只加载一次模型上下文（EngineSession）。

## 6. 八阶段实施路线

主线依赖：**统一数据结构 → 统一模型管理 → 统一音频调度 → 模型接入 → Alignment → 歌词增强**。阶段可部分并行，但这条主线不能打乱。

| 阶段 | 内容 | 主要交付/验收 |
|---|---|---|
| 1. 现状审查与基础修复 | 以最新 main 为基准确认文件/类/依赖；修 Android 模型定义与资源不一致、FFmpeg 多 `-af` 合并、Qwen 估算时间标记、Whisper token 提取准备、明确 CMake 开关与默认引擎 | 审计报告、P0 补丁（可逐项编译/测试/回滚） |
| 2. 统一数据结构和 Timeline | Token/TimelineItem/TranscriptText/TimestampSource/VocalEvent；旧 Segment 保留并加转换器；GUI/导出逐步迁移 | 旧 LRC/SRT/VTT/SYLT 回归通过；采样位置时间轴 |
| 3. ModelRegistry + Manifest | Manifest 规范/校验/JS；`model-manifest/{asr,alignment,runtime}`；SHA-256、多文件模型、能力查询；桌面/Android 共用 | 六款模型识别为正确类型；未知模型明确报错；Manifest 驱动文档/CI 检查 |
| 4. AudioPipeline + ChunkScheduler | AudioDecoder/Analyzer/Preprocessor/ChunkScheduler/PipelineExecutor；移除固定 300 秒/无重叠假设；统一进度/取消；断点续识 | 语音/歌曲不同分块；长音频无明显时间漂移；可中断恢复 |
| 5. Alignment Engine | ISpeechAligner/ISingingAligner；Alignment Model Manifest/任务；ONNX INT8 优先评估，再验证 GGUF | 中英日韩对齐测试；失败可回退且不产出错误时间戳 |
| 6. 接入六款 ASR | 按表顺序逐个接入；每款须过桌面与 Android arm64 验收才进 Release | 统一接口下可切换模型库；固定 SHA/许可 |
| 7. 文本处理与声音事件 | OpenCC；VocalEvent；歌曲模式/气音保留；人声分离可选；增强 LRC/ASS 等 | 简繁混用/日语不被破坏；重复歌词和口语词不被清理 |
| 8. 跨平台验收与 Release | 安装包只内置一款 ASR；Alignment 单独；六模型独立打包；Windows/Linux/Android 实测；体积、内存、许可证审查 | < 1.5 GB 目标、< 2 GB 硬上限；全程断网导入/识别/对齐/导出 |

**最先做的五项基础工程**：统一 Timeline → ModelRegistry → AudioPipeline → Alignment → 六款 ASR。不要先接六个模型。

## 7. 验收目标（工程目标，不是厂商保证）

| 指标 | 目标 |
|---|---:|
| 中文普通语音 CER | ≤ 8% |
| 英文普通语音 WER | ≤ 10% |
| 中文逐字时间 MAE | ≤ 100 ms |
| 时间戳 P95 误差 | ≤ 250 ms |
| 长音频累计时间漂移 | ≤ 100 ms |
| 任务取消响应 | < 2 s |
| 模型 SHA-256 校验/损坏识别/已支持模型加载 | 100% |
| 已完成分块恢复 | 不重复推理 |

歌曲另设：歌词 CER、漏字率、重复歌词保留率、逐字时间误差、气音事件召回率、弱音保留率、Rap 连读识别率。测试集按语种×语音/歌曲×气声×长音频×噪声分类，需人工标注 Ground Truth；不能以普通语音 CER 代替歌曲质量。

设备测试基线：Windows x64 16GB RAM 起、Linux x86_64 16GB RAM 起、Android ARM64 8GB RAM 起（优先 12/16GB）；GPU 按后端分别验证。模型大小不等于运行时内存峰值，必须实测加载/推理/并发 RAM。

## 8. 待明确决策 / 风险

- **是否把默认内置模型从当前 Qwen3-ASR-0.6B Q8 换为 Whisper large-v3-turbo Q5_0**：需要锁定下载来源/实际字节/SHA/许可证、实测准确率与速度、重做安装包体积及升级迁移。未确认前不删除当前可用的 Qwen/tiny 路径。
- Fun-ASR-MLT-Nano、Qwen3-ASR-1.7B、Qwen3-ForcedAligner 的第三方 GGUF/ONNX 兼容性、许可证、实际大小均待验证；不得在未验证前宣称官方支持或放入 Release。
- Qwen3-ASR 当前「按字符数分配句内时间」仅是 **Estimated** 回退；不能当作逐字对齐。替代它需要 Alignment 引擎，属于后续阶段。
- 公共头文件拆分、Engine 字符串注册、`transcriber.cpp` 拆分、模型上下文复用、FFmpeg 滤镜合并等涉及 ABI/行为变更，必须按 P0/P1 小补丁推进并保留旧接口兼容；详见 [AUDIT_0.6.3.md](AUDIT_0.6.3.md)。
- 目录重组是目标结构，不要求一次搬完。优先在现有 `src/core` 内建立新模块，再加兼容 shim，最后物理迁移。

## 9. 关联文档

- [AUDIT_0.6.3.md](AUDIT_0.6.3.md)：0.6.5.2 事实审计、已核实问题与 P0 补丁顺序。
- [MODEL_MANIFEST.md](MODEL_MANIFEST.md)：模型 Manifest 规范草案与兼容等级。
- [ARCHITECTURE.md](ARCHITECTURE.md)：当前实现架构（基线）与目标架构入口。
- [MODEL_DOWNLOADS.md](MODEL_DOWNLOADS.md)、[BUILD.md](BUILD.md)、[RELEASE_NOTES.md](RELEASE_NOTES.md)：当前 0.6.5.2 的下载、构建与发布事实。
