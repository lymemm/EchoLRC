# EchoLRC v0.6.3 基线审计与 P0 改造补丁清单

> **2026-12-26 v0.6.4 进度**：P0-1（TimestampSource + Qwen Estimated）、P0-2（Whisper Native Token）、P0-3 第一版（shared builtin Manifest + Android ModelStore 校验 + CI）、P0-4 类型骨架、FFmpeg 单滤镜链、AudioPipeline/ChunkScheduler 纯逻辑已在 v0.6.4 实施；完整 ModelRegistry/Alignment/六模型等仍为后续阶段。以下保留 0.6.3 审计原文与行号基线。
>
> **v0.6.5 进度**：P0-1/P0-2 已升级为 TimelineClock + TimelineEditor + Token 全链路编辑一致性；P0-3 增加 Android 事务式模型复制、CI tag `--require-all` 与 `--apk` 校验。后续 ModelRegistry/EngineSession/Alignment/新 ASR 仍待实施。

> 审计日期：2026-12-26 · 基线：`main` 提交 `d25884d`（`kVersion = "0.6.3"`，`include/echolrc/echolrc.h:13`）。
> 性质：**只读代码审计 + 后续补丁计划**，本轮没有修改任何 C++/Java 代码。行号对应当前基线。
> 依据：用户提供的《改造方案，涉及框架》与《补充.md》；所有判断已用当前源码重新核对。

## 1. 基线摘要（已核实）

- C++17 核心库 + Qt6 Widgets GUI + CLI + Android Java/JNI；任务队列在 `src/service/task_queue.*`。
- `Engine` 枚举当前为 `WhisperCpp=0 / SherpaOnnx=1 / FasterWhisper=2 / Qwen3Asr=3`（`include/echolrc/echolrc.h`）；实际字符串 ID 由 `engineId()` 返回：`whisper.cpp`、`sherpa-onnx`、`faster-whisper`、`qwen3-asr`。**没有名为 `transcribe.cpp` 的 engine ID**（transcribe.cpp 是 Qwen3-ASR 的底层运行时库）。
- 公共结果 `Segment { double start; double end; std::string text; }` 只有秒级起止与文本，无 Token、置信度、时间戳来源、raw/normalized/edited 文本、声音事件。
- 当前 0.6.3 Windows 官方包实际内置 Qwen3-ASR-0.6B-Q8_0 + Silero VAD + tiny 回退；Android 发布包内置 Q4_K_M + Silero VAD + tiny。目标方案建议改为安装包只内置 Whisper large-v3-turbo Q5_0，这是**待决策变更**，不是现状。
- 大模型不入 git：`git ls-files android/app/src/main/assets/models` 只有 `ggml-tiny-q5_1.bin`；工作目录/打包时额外存在的 `Qwen3-ASR-0.6B-Q4_K_M.gguf` 与 `silero-vad-v6.2-F32.gguf` 被 `.gitignore` 忽略。Windows 端 `resources/models/` 同理：git 只跟踪 tiny 与 silero，Qwen Q8 是本地忽略文件。
- `CMakeLists.txt:17` 的 `ECHOLRC_WITH_QWEN3_ASR` 默认 OFF；官方 Windows 构建需显式 ON 并提供 `ECHOLRC_TRANSCRIBE_LIBRARY`。`models.cpp` 中「无 Qwen 运行时的构建默认 whisper，编译了 Qwen 的构建默认 qwen3-asr」是编译期能力分支，但构建矩阵需要统一文档化（见 §4）。

## 2. P0：影响核心质量/可信度的问题（已核实）

### P0-1 Qwen3-ASR 的时间戳是估算，当前公共结构无法区分来源

- 证据：`src/core/qwen3_asr.cpp:4-9` 注释明言「句级估算」「不是逐词 forced-alignment」；`qwen3_asr.cpp:282-286` 在一个 VAD 片段内按 UTF-8 码点数把片段时长分给各标点句。
- 影响：`Segment` 无 `TimestampSource`，导出/UI 无法告知用户这是 `Estimated`；不能把它当逐字歌词时间。
- 建议补丁（P0-1）：先给 `Segment` 尾部追加带默认值的 `TimestampSource` 枚举（保持旧三字段聚合初始化兼容）；Qwen 输出全部标 `Estimated`，Whisper 段级标 `Native`，外部引擎按真实来源或 Unknown；GUI/LRC/导出标注来源；估算仍作为无 Alignment 时的回退，不立即删除 VAD 分段。真正替换为 Word/Character 时间需等阶段 5 Alignment。

### P0-2 Whisper 原生 Token 时间戳被丢弃

- 证据：`src/core/transcriber.cpp:397` 设置 `params.token_timestamps = true`；结果读取循环只取 `whisper_full_n_segments`、`t0/t1` 与整段文本（`transcriber.cpp` 约 446 行起）；公共 `Segment` 无 Token 字段。全仓无 `whisper_full_get_token_data` 等 token 读取。
- 影响：底层能力没有进入统一结果，无法为字幕/逐词定位提供原生时间。
- 建议补丁（P0-2）：新增 `Token { text; startSample; endSample; confidence; }`（可与新 `Segment` 追加字段或旁路结构并存）；在 Whisper 分支按段读取 token 文本与 `t0/t1`，统一到 16k 采样位置；过滤特殊 token；旧 `Segment` 仍可只取文本/段级时间。加中英测试与 LRC/SRT 旧输出回归。

### P0-3 Android 内置模型定义与资源存在不一致风险

- 证据：`android/app/src/main/java/com/lymemm/echolrc/ModelStore.java:34-35` 写死 `BUILTIN_QWEN_MODEL = "Qwen3-ASR-0.6B-Q4_K_M.gguf"`、`VAD_MODEL = "silero-vad-v6.2-F32.gguf"`；`ensureBuiltinModel()` 第 57-67 行从 assets 复制这两份文件。git 仓库的 tracked assets 只有 tiny，Q4 与 silero 是本地忽略文件；干净 clone 直接构建 Android 会缺资源；本地打包目录/实际 APK 中又确实有这些文件（0.6.3 APK 曾在真机启动并显示默认 Qwen Q4）。
- 纠正《补充》的表述：不是「APK 里实际只有 tiny」；实际问题是 **git/本地/打包输入/硬编码文件名之间缺少统一事实源**，CI 无法发现缺资源。
- 建议补丁（P0-3）：先落 `model-manifest/builtin-model.json`（Android/desktop 共用的 builtin id、asset 名、大小、SHA-256）；`ModelStore.java` 常量/文档从 manifest 生成或启动时校验；CI 增加「manifest 声明资源存在/大小/SHA/APK 内包含」检查。新增/切换内置模型时先锁 bytes 与许可证。

### P0-4 `Segment` 无法表达歌词编辑所需完整语义

- 证据：`include/echolrc/echolrc.h` 的 `Segment` 只有 `start/end/text`；`src/core/timeline.cpp`/导出/UI 均以它为核心。
- 建议补丁：不要直接删旧 `Segment`；先新增 `Token`、`TranscriptText { rawText; normalizedText; editedText; }`、`TimestampSource`、`VocalEvent`、`TimelineItem`，在旧 Segment 与新结构间加 `TimelineConverter`；旧 LRC/SRT/VTT/TXT/SYLT 回归全通过后再迁 UI/导出。

## 3. P1/P2 问题（已核实或方案提出，待逐项做）

| 项 | 证据/现状 | 改造方向 |
|---|---|---|
| transcriber.cpp 职责过重 | 单文件承担 FFmpeg 预处理、人声分离、临时目录、Whisper 分块/推理、时间轴校正、进度、取消 | 先新增 `audio_pipeline/chunk_scheduler/pipeline_executor`，`transcriber.cpp` 留兼容入口 |
| 固定 300 秒无重叠分块 | `src/core/transcriber.cpp:55` `kChunkFrames = 300*sampleRate`；循环按固定块 | ChunkScheduler 按模型/任务配置分块+重叠+全局偏移；不删重复歌词 |
| 每分块重建 Whisper 上下文 | `transcriber.cpp:380` 在 `runWhisperPcm` 内 `whisper_init...`，然后释放；长音频多块反复加载 | EngineSession 一任务一次加载，多块 recognize；保持取消/异常释放 |
| 重复 `-af` 滤镜 | `transcriber.cpp:85-86` 分别追加 `afftdn` / `loudnorm`；FFmpeg 同名参数后者可能覆盖前者 | 合并为单条滤镜链（先 denoise 再 loudnorm 需重新测）；歌曲模式默认禁用激进降噪 |
| 标准化音频成为唯一数据源 | `prepareAudio` 生成 16k mono s16 WAV 后 ASR 只读它；原始立体声不保留为对象 | 保留 Original/Asr/Vocal 轨道与采样时间映射；原始立体声用于后续分离/对齐 |
| separationCommand 经 shell | Windows `cmd.exe /c`、Linux `/bin/sh -c`（`transcriber.cpp`） | 高级功能；改 ProcessSpec(exe,args)，保留 shell 需风险提示与文档 |
| models.cpp 依赖文件名 | `parseEngine`、`classifyModel` 以文件名/扩展名推断 family/tier | Manifest 优先，文件名仅 legacy fallback，未知架构不静默默认引擎 |
| model_pack.cpp 导入结构 | 单文件 .bin/.onnx/.gguf 为主，多文件 ONNX/tokenizer/VAD/Alignment 不完整 | 分 ASR/Alignment/Vocal/Runtime package；导入前 Manifest/路径/哈希/必需文件校验 |
| Android 模型存储/导入 | 私有目录 + 单文件复制；缺多文件/SAF 目录/大文件进度/空间预检/回滚/卸载/升级（ModelStore.java） | 见目标方案 §模型 Manifest：SAF、临时文件、原子移动、SHA-256、失败回滚 |
| Engine 枚举扩展 | `enum class Engine` 4 项；新模型需改枚举/switch | 保留旧枚举；内部字符串 EngineId + registry；Adapter 注册 |
| 运行时边界/构建开关 | CMake 有 WHISPER ON、VULKAN OFF、QWEN3 OFF；Android jni 强制某些选项；faster-whisper 依赖 Windows 内嵌 Python | 明确 platform/build-type 默认；faster-whisper 桌面可选；不进 Android；对齐统一能力查询 |
| 公共头文件过重 | `echolrc.h` 承担 Segment/Engine/模型/Config/转写/导出/标签全部 API | 逐步拆 common/audio/asr/alignment/timeline/model/export 子头，旧头保留兼容 |
| 测试不足 | 主要中英语音、基础功能；无日军韩/歌曲/气声/逐字标注/长音频真实集 | 分类 fixtures + ground truth；加时间 MAE/P95、重复歌词、气声、恢复等指标 |
| 许可证/模型来源 | 现有 THIRD_PARTY_NOTICES 有运行时清单，但模型权重与第三方转换许可未统一 Manifest | 每个 Manifest 列 code/weights/conversion/source/revision；未验证不宣称支持 |
| 文档人工多份 | README/README.zh/MODEL_DOWNLOADS 多处模型/大小/SHA 手工维护 | 由 manifest 生成；CI 对照 Release |

## 4. 构建/默认配置事实核对

- `CMakeLists.txt:14` `ECHOLRC_WITH_WHISPER` 默认 ON；`:16` Vulkan 默认 OFF；`:17` Qwen3-ASR 默认 OFF。
- `src/core/models.cpp:540` 附近：无配置文件且编译了 Qwen 时默认 `qwen3-asr`；`:600-610` 旧配置 `rev<3` 且有 Qwen 模型时把 `whisper.cpp` 迁到 `qwen3-asr`。所以「CMake 默认 OFF」与「已启用 Qwen 的发行版默认 qwen」并存，必须用 Release 构建矩阵/原子构建脚本明确，不能仅凭 CMake 默认断言最终内置模型。
- 正式 0.6.3 发布说明记录：Windows Vulkan+Qwen 构建在本地用显式 `ECHOLRC_WITH_QWEN3_ASR=ON` 完成；CI 的默认窗口通道并不等同发行二进制。后续把构建选项矩阵写入 BUILD/CI 并在 Release 产物内写入 Manifest，避免同名构建产物能力不一致。

## 5. P0 实施顺序（每一补丁独立编译/测试/可回滚）

1. **文档固化**（本轮）：`DEVELOPMENT_ROADMAP.md`、`MODEL_MANIFEST.md`、本审计。
2. **P0-1 时间戳来源**：`Segment` 尾部追加 `TimestampSource` + Qwen 标 Estimated + 旧代码兼容；单元测试断言来源字段；不改 LRC/SRT 文本格式默认行为。
3. **P0-2 Whisper Token**：新增 Token/Timeline 转换旁路，Whisper 提取；保持旧 `Segment` 输出逐字节回归通过。
4. **P0-3 Manifest/内置资源**：先只落 builtin manifest 与 CI 校验，不切换内置模型；确认是否改为 Whisper Turbo 是单独决策。
5. **FFmpeg 单滤镜链**（小且独立）：先加测试覆盖 denoise+normalize 同时启用的参数只出现一个 `-af`；再评估歌曲模式默认关闭降噪。

后续阶段见 [DEVELOPMENT_ROADMAP.md](DEVELOPMENT_ROADMAP.md)。以上工作不改变 0.6.3 已发布的安装包与 Git tag。
