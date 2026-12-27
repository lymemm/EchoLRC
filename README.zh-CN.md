# EchoLRC

<p align="center">
  <img src="resources/windows/app.png" width="120" alt="EchoLRC icon" />
</p>

<p align="center">
  <b>100% 纯本地离线的音频转文字 & 歌词生成工具</b><br/>
  Windows x64 · Linux x64 / ARM64 · Android arm64-v8a
</p>

<p align="center">
  <a href="README.md">English</a> · <a href="README.zh-CN.md">简体中文</a> · <a href="docs/BUILD.md">详细构建文档</a> · <a href="docs/ARCHITECTURE.md">架构设计</a> · <a href="docs/DEVELOPMENT_ROADMAP.md">改造路线</a> · <a href="docs/AUDIT_0.6.3.md">0.6.5.2 审计</a> · <a href="docs/MODEL_MANIFEST.md">模型 Manifest</a>
</p>

![EchoLRC 桌面端主界面](docs/screenshots/gui-main.png)

> 截图：Windows 下 Qt6 桌面端（内置 4 句演示歌词）。实际识别完成后，时间轴与编辑表格会显示你的歌词分段。

---

## 目录

- [项目定位](#项目定位)
- [功能特性](#功能特性)
- [支持平台与架构](#支持平台与架构)
- [安装与快速开始](#安装与快速开始)
- [CLI 用法](#cli-用法)
- [桌面 GUI 用法](#桌面-gui-用法)
- [Android 用法](#android-用法)
- [模型管理与分级](#模型管理与分级)
- [ASR 引擎](#asr-引擎)
- [输出格式与 MP3 内嵌歌词](#输出格式与-mp3-内嵌歌词)
- [隐私与离线声明](#隐私与离线声明)
- [从源码构建](#从源码构建)
- [测试与验证状态](#测试与验证状态)
- [打包与发布](#打包与发布)
- [目录结构](#目录结构)
- [已知限制与路线图](#已知限制与路线图)
- [许可协议](#许可协议)

---

## 项目定位

EchoLRC 是一个**完全离线**的音频转写与歌词/字幕生成软件，目标是让用户在断网、无账号、无云端 API 的条件下，把 MP3 / WAV / FLAC / M4A 音频转换成本地可编辑的 TXT、LRC、SRT、VTT 文件，并能把同步歌词写入 MP3 的 ID3v2 标签。

产品定位是 **「AI 初稿 + 人工校对」**：识别结果提供带时间轴的分段初稿，桌面端与移动端都可以逐句修改时间与文字后再导出。识别质量取决于你选择的本地模型与音频质量，不夸大「全自动完美歌词」。

本项目遵循开发说明书的分层原则：

```
UI 层（Qt 桌面 GUI / Android Java+JNI）
        ↓
应用服务层（任务队列、批量调度、配置、进度回调）
        ↓
统一核心层 libasrcore（音频预处理、多引擎调度、时间轴处理、ID3v2 标签）
        ↓
本地资源层（用户本地模型、音频文件、输出文件）
```

## v0.6.6 更新（开发版本，尚未打 tag）

**Phase 2 冻结、Phase 3 核心文件存储落地；Phase 3 fix1 修复并发生命周期、符号链接、目录 fsync 与 Repository 操作不变量。运行时版本升至 0.6.6（Android versionCode 18）。**

- 新增 `ModelFileStore` / `ObjectStore` / 流式 SHA-256 / import-delete 操作日志恢复 / 引用安全 GC（147 checks，见 `docs/MODEL_REGISTRY_IMPLEMENTATION_PLAN.md` §13）。
- Phase 3 fix1：同一 models root 的 import/delete/recover/GC/reconcile 使用统一事务锁（进程内 + 跨进程 `.locks/store.lock`）；POSIX 用 `openat`/`O_NOFOLLOW`/`O_EXCL`/`linkat`，Windows 检查 reparse point 并独占创建；目录 fsync 区分不支持降级与真实 I/O 错误；Repository 校验操作类型、阶段和关联字段；测试 225 checks（§14）；fix2 后 265 checks、fix3 后 285 checks（Windows 本地，见 §15）。
- fix2 收尾：`.locks` 与 `store.lock` 防 symlink/reparse；真实子进程跨进程锁测试；并发测试改为显式 lock 事件等待（移除固定 sleep）；Windows 目录句柄 guard（不共享 DELETE）阻止目录替换，junction 实际覆盖目录 reparse 测试；Windows no-replace 发布改用 `MOVEFILE_WRITE_THROUGH` 并移除被忽略的目录同步调用；模型测试 265 checks（Windows 本地；Linux 额外执行文件 symlink 子场景）。
- fix3 收尾：跨进程/并发测试新增真实 OS 锁竞争观察事件（`lock:contention` / `lock:acquired`），等待竞争发生后才做负向断言；Windows staging/object/quarantine 改为句柄驱动校验（同 HANDLE 验 reparse/大小/SHA），发布后核对文件身份并重读 SHA、失败撤销，删除用 `DELETE` 权限句柄 + `FileDispositionInfo`；模型测试 285 checks（Windows 本地；Linux 额外执行文件 symlink 子场景）。
- 仍未接入：真实 `ModelLease`（目前仅门禁回调）、Android JNI/SAF 新文件存储 adapter 与真机 C++ 测试、旧模型库批量迁移、Inspector/格式识别、Resolver、模型管理 UI。Phase 3 核心库完成不等于用户可用模型管理流程完成。
- 版本统一为 **0.6.6**（Android versionCode 18），尚未打 tag / 正式打包。

## v0.6.5.3 更新（2026-12-26）

**v0.6.5.2 审查修复：Windows Tag Job 的大模型恢复与最终便携包校验；Android versionCode 严格映射。**

- **Windows Tag Job 恢复 Qwen Q8**：`windows` job 在暂存前（tag 构建）新增 `python scripts/prepare_release_models.py --platform windows`，从固定 v0.6.3 Release `setup`（归档 SHA 已固定）用完整 7z 解包到 `resources/models/Qwen3-ASR-0.6B-Q8_0.gguf`（850,423,456 bytes）与 Silero VAD，并逐文件按 Manifest 校验。
- **最终 Windows 便携包校验（Tag）**：暂存 `dist-win/EchoLRC/models/` 后，新增 `check_builtin_manifest.py --portable-dir dist-win/EchoLRC` 校验 Qwen Q8、Silero VAD、tiny 的实际大小/SHA-256；再运行暂存后的 `echolrc-cli.exe models` 断言列出 `Qwen3-ASR-0.6B-Q8_0.gguf` 与 `silero-vad-v6.2-F32.gguf`，`engines` 列出 `qwen3-asr`。GUI 与 CLI 共用 `scanModelLibraries(defaultBundledModelsDir())`，模型目录已确认被内置扫描发现。
- **prepare 脚本 Windows 适配**：`find_7z()` 除 PATH 外还查找 GitHub Windows runner 常见的 `C:\Program Files\7-Zip\7z.exe` 等位置。
- **Android versionCode 严格映射**：新增 `scripts/version_codes.json`（0.6.3→12 … 0.6.5.3→17）；`check_version_consistency.py` 要求当前 kVersion 必须在映射中、Gradle versionCode 必须等于预期值，并校验映射为非重复、随语义版本严格递增（禁止回退/复用）。本地已实测把 versionCode 临时回退时脚本会失败。
- **README 历史版本说明修正**：修正 v0.6.5.1 旧说明误写 `0.6.5.2（Android versionCode 15）`，恢复为 `0.6.5.1（Android versionCode 15）`。
- 版本统一为 **0.6.5.3**（Android versionCode 17）。

## v0.6.5.2 更新（2026-12-26）

**v0.6.5.1 审查修复：发布门禁资源恢复、Android 验证缓存调用链、JVM 故障测试入 CI。**

- **Tag CI 的大模型来源已落地**：`model-manifest/builtin-model.json` 新增 `releaseSources`，固定官方 `v0.6.3` Release 归档（APK 666,636,673 B / setup 1,025,295,521 B 的 pinned 归档 SHA-256）。新增 `scripts/prepare_release_models.py`：tag 构建时从固定归档恢复大模型（Android 从 APK `assets/models/*` 提取；Windows 从 NSIS setup 用完整 7z 递归提取），逐文件按 Manifest 校验 size+SHA，校验失败不覆盖目标；普通 main/PR CI 不下载。
- **Tag CI 流程**：Linux job 安装 `p7zip-full` → `prepare_release_models.py --platform all` → `check_builtin_manifest.py --require-all`；Android job 在 tag 构建前 `prepare_release_models.py --platform android`，构建后 `check_builtin_manifest.py --apk` 对最终 APK 内 Qwen Q4/Silero VAD/tiny 全量校验。至此 tag 门禁不再必然缺少大模型。
- **Android 验证缓存调用链修正**：`recoverBuiltinFile()` 仅在 `.bak` 存在时才进入恢复校验；正常启动无 `.bak` 不调用 `recoverBackup()`/不算完整 SHA。完整性统一由 `isIntactVerified()` 处理：优先读 `.verified` 缓存，缓存失效/缺失/损坏才完整计算 SHA-256 并写回；首次启动后 590MB 模型不再每次启动全量哈希。
- **缓存原子写与完整性保护**：`.verified` 格式改为版本化 `ELRC-VERIFY-1|sha256|size|mtime|<payload-sha256>`（截断/损坏/摘要不符即失效重算）；写 `.verified.tmp` → flush + `FileDescriptor.sync()` → ATOMIC_MOVE/REPLACE_EXISTING 替换，失败清理临时文件且旧缓存保持。
- **故障注入测试进入 CI**：Android job 在 Gradle 前用 `javac` 编译并用 `java` 实际执行 `ModelFileTransactionTest.java`（18 项检查）；测试失败直接导致 CI 失败。
- 版本统一为 **0.6.5.2**（Android versionCode 16）；`scripts/check_version_consistency.py` 继续全量校验。

## v0.6.5.1 更新（2026-12-26）

**v0.6.5.1 审查问题修复版**（按《0.6.5提交检查与下一步动作》），不改变总体方向，继续补齐时间轴一致性与 Android/CI 发布可靠性。

- **长句自动拆分优先 Token 原生时间**：切分点落在 Token 边界时使用 Token 边界时间（不再按字符比例均匀分配）；Token 内部才按比例插值估算，Segment/切出的 Token 标 `Estimated`；新增不均匀 Token 时长测试。
- **无时间戳 Token 不再丢失**：映射失败/时间缺失的 Token 有明确保留策略（归入首段/左段并标 `Unknown`）；新增无时间戳 Token 拆分测试。
- **归一化降级 Segment 来源**：Segment 边界被钳制、截断、补时长时，Native/ForcedAlignment 等来源降级为 `Estimated`，Token 边界同步裁剪。
- **TimelineClock / 偏移防御**：`secondsToSamples` 对 NaN/Inf/非法采样率返回 0、对超 int64 饱和；`shiftSegments` 对 NaN/Inf 不修改，负偏移/跨零整体钳到 0（Segment 与 Token 一致），极大偏移不溢出；新增边界测试。
- **Android 崩溃恢复与事务**：新增纯 Java `ModelFileTransaction`（`.part` → fsync → size/SHA 校验 → `.bak` → 原子替换 → 失败回滚/明确报告）；启动/安装前 `recoverBackup` 处理 `.bak`；`ModelStore` 重写为恢复/校验缓存/事务安装；marker 不再掩盖崩溃残留或损坏文件。修复 `copyAsset` 线程中断掩盖、回滚失败仍报成功的问题。
- **Android 启动验证缓存**：`<model>.verified` 缓存 `sha256|size|lastModified`，mtime/size 未变跳过 590MB 全量哈希；变更/缺失才重算并写回缓存。
- **故障注入测试**：`tests/android/ModelFileTransactionTest.java`（纯 JVM）覆盖复制中断、.part 哈希错误、备份后崩溃 → recover 回滚、before-swap 失败回滚、恢复失败保留备份并重试、swap 后崩溃保留新文件清 stale `.bak`、损坏 dest 回滚；18 项断言全部通过。
- **CI 发布门禁**：workflow `push.tags: ["v*"]`；tag 构建强制 `--require-all`；Android job 在 tag 构建对最终 APK 调用 `check_builtin_manifest.py --apk`（普通 PR/debug CI 仍允许缺本地大模型）。新增 `scripts/check_version_consistency.py` 校验 CMake/kVersion/app.rc/NSIS/Android Gradle/Linux 脚本/RELEASE_NOTES 标题，加入 CI。
- **版本一致性修正**：修正 README v0.6.1 历史注记被旧全局替换污染的错误、Android 构建文档/发布文档的过期 versionCode；版本统一为 **0.6.5.1**（Android versionCode 15）。

## v0.6.5 更新（2026-12-26）

**时间轴与编辑一致性（v0.6.5）**，继续按 [改造路线](docs/DEVELOPMENT_ROADMAP.md) 推进。

- **统一时间基准**：新增 `TimelineClock`、`kAsrTimelineSampleRate=16000`、`samplesToSeconds/secondsToSamples/clampSampleRange`；Token 采样位置明确为 ASR 标准化时钟（16kHz）坐标，后续 Alignment 等模块也遵循同一 clock。
- **TimelineEditor 统一编辑入口**：`TimelineEditor::shift/merge/split/splitByText/normalize/splitLong`；TaskQueue、transcriber、GUI 的编辑调用改走它（旧函数保留兼容）。
- **Token 全链路一致性**：
  - 合并：两组 Token 按顺序合并并保留各自时间，三态文本同步拼接。
  - 按文本/按 Token 拆分：精确映射时按 Token/码点边界切分，token 落在边界中间时按比例切分并标 `Estimated`；能对齐 token 边界时用原生 token 时间作为新边界。
  - 时间偏移：Segment 与 Token 采样位置一起平移，来源标 `Manual`。
  - 归一化：同步裁剪/修正 Token 采样区间到 Segment 范围。
  - 自动 `splitLongSegments`：不再静默丢失 Token/三态文本/confidence；切在 token 内部的片段标 `Estimated`。
  - 无法建立文本↔token 对应（例如用户改写文本）：原始 Token 仍按时间归属保留，但不再声称与新文本精确对应（降为 Estimated/Unknown）。
- **GUI 校对表**：回写时从当前任务原有 Segment 继承 Token/texts/confidence；只改时间不丢 Token，改文本时把 `editedText` 单独保存并把旧 token 来源降为 Unknown。
- **Android 模型复制加固**：`.part` 写入后 fsync → 校验大小/SHA-256 → 旧文件备份 → 原子替换；失败回滚旧文件；marker 存在但文件已损坏时仍会修复（不再只信 marker）。
- **CI 发布门禁**：`check_builtin_manifest.py --require-all` 用于 tag 构建（普通 PR 仍允许缺失本地大模型）；新增 `--apk <apk>` 可校验最终 APK 内 `assets/models/*` 的字节数与 SHA-256。
- 新增 `testTimelineClock`、`testTokenEditConsistency` 回归；更新 shift 来源断言及 Qwen 构建默认引擎断言。MinGW Vulkan+Qwen 构建的 `echolrc-tests.exe` 全部通过（含真实 Whisper tiny Native Token 推理）。

## v0.6.4 更新（2026-12-26）

**架构重构第一期（阶段1/P0 + 阶段2起步）**，详见 [改造路线](docs/DEVELOPMENT_ROADMAP.md) 与 [0.6.3 审计](docs/AUDIT_0.6.3.md)。

- **统一时间轴数据结构**：新增 `timeline_types.h`：`TimestampSource`（Unknown/Native/ForcedAlignment/Estimated/Manual）、`Token`、`TranscriptText`、`VocalEvent`、`TimelineItem`；`Segment` 追加 `timestampSource`/`tokens`/`texts`/`confidence`（旧 `{start,end,text}` 初始化与导出完全兼容）。
- **时间戳可信度标记**：Whisper 段/Token 标 `Native`；Qwen3-ASR 的 VAD/字符比例句级时间明确标 `Estimated`；校对表编辑标 `Manual`；长句自动切分与分块估时标 `Estimated`。
- **Whisper 原生 Token 时间戳进入统一结果**：开启的 `token_timestamps` 现会读取为 `Segment::tokens`（text、16k 采样位置起止、置信度、Native），自动加 300 秒分块偏移与 `--offset`；过滤控制/时间戳特殊 token。
- **Audio Pipeline / ChunkScheduler 模块化**：FFmpeg 滤镜链合并为单条 `-af`（修复 denoise+loudnorm 两个同名参数互相覆盖）；300 秒分块/尾块合并逻辑抽到 `echolrc/audio/chunk_scheduler.*` 纯函数，transcriber 通过新模块调用。
- **统一框架接口（骨架）**：新增 `echolrc/asr/i_asr_engine.h`、`echolrc/alignment/i_aligner.h`（ISpeechAligner / ISingingAligner）、`echolrc/text/i_text_processor.h`，由 `echolrc.h` 聚合；现有引擎仍通过兼容入口运行。
- **内置模型 Manifest**：新增 `model-manifest/builtin-model.json`（Android Qwen Q4、VAD、tiny；Windows Qwen Q8、VAD、tiny 的实际字节数/SHA-256）。Android `ModelStore` 从 asset 的 Manifest 读取文件名/大小/SHA，复制后校验；`MainActivity` 默认模型名也来自 Manifest；Gradle 合并 `model-manifest/` 到 assets；新增 `scripts/check_builtin_manifest.py` 并在 CI 执行。
- **回归**：新增统一类型、滤镜链、分块规划、Whisper Native Token 测试；MSVC 全部单元测试通过（含 tiny 模型真实推理）。后续阶段（完整 ModelRegistry、重叠分块/断点续识、Alignment 实际模型、六款 ASR 新适配器、OpenCC/VocalEvent）尚未实施，见路线图。

## v0.6.3 更新（2026-12-26）

- **修复：任务结束后首选项仍不可修改。** 根因是忙碌状态判断使用了 `QueueSnapshot.running = workerRunning_ && !paused_`：worker 线程首次启动后会一直存活等待新任务，即使所有任务已完成/队列空闲，`running` 仍为 true，导致首选项整页一直被禁用（同时开始/暂停/停止按钮与任务勾选判断也受影响）。
- 现改为按**真实任务状态**判断：只有存在 `TaskState::Running` 的任务时 `QueueSnapshot.running` 才为 true；GUI 统一以 `snap.active > 0`（存在运行中任务）判定忙碌。任务结束后首选项可编辑、任务勾选可点击，停止/暂停按钮正确禁用。
- `QueueSnapshot.running` 现在与任务状态一致（不再表示 worker 线程存活）；单元测试新增「任务结束、worker 空闲后 `running == false`」断言。workerLoop 对处理返回后仍为 Running 的任务做终态兜底（置 Failed），不会卡在「识别中」。
- **修复「全选」按钮取消全选后点击不生效**：三态复选框由 `st == Qt::Checked` 改为 `st != Qt::Unchecked`（Unchecked→PartiallyChecked 的点击也按全选处理）；实测两次点击 `checked 2→0→2`。
- **详细日志与崩溃记录**：「写入日志」从设置菜单移入「设置 → 首选项… → 日志」（默认仍关闭，开启后 Debug 级）。日志记录启动环境、界面操作、任务状态/进度、引擎/模型/耗时/分段、导出、Qt 消息、未处理异常码/地址/RVA/读写目标/原始栈；std::terminate 同样记录。崩溃仍交 WER；新增「打开日志文件夹」按钮。
- **导入模型入口移入设置菜单**：设置 → 导入模型… / 导入解压后的模型文件夹…；移除任务栏按钮与文件菜单旧入口，模型下载页路径文案同步更新。

## v0.6.2 更新（2026-12-25）

- **播放器进度条 UI 优化**：轨道加粗到 6px、滑块 14px，命中更舒适；宽度随播放器工具条自适应（长窗口更长、窄窗口自动缩短）。
- **点击/拖动跳转**：点击进度条任意位置立即定位，按住拖动实时预览、松开完成；位置/时钟/时间轴同步更新。
- **左右方向键快退/快进**：一次按键按「快进/快退步长」跳转；默认 5 秒，可在「设置 → 首选项… → 播放器」改为 1–120 秒。
- **长按倍速快进/快退**：可在首选项打开/关闭（默认开启），倍速默认 2.0×、可设 1.0–8.0×；按住约 0.45 秒后每 0.5 秒按「步长 × 倍速」连续定位，松开即停（不改变音频音调/播放速度）。
- 首选项新增「播放器」分类页；`config.json` 新增 `seekStepSeconds`、`longPressSpeed`、`longPressSpeedFactor` 并在关闭窗口时保存。
- 文本输入框聚焦时方向键仍用于移动光标；首选项/模型下载等对话框打开时不抢占方向键。

## v0.6.1 更新（2026-12-25）

- **修复拖入自动识别**：文件拖到任务队列/窗口后只入队，不再自动开始识别；需手动点击「开始识别」。
- **底部暂停生效**：点击暂停会中止当前正在运行的识别并把该任务退回待处理（显示已暂停）；再次点击「继续」从头重新识别。此前暂停只阻止领取下一个任务，当前任务仍在跑，所以看起来无效。
- **修复点击播放闪退**：`onPlayerPosition` 调用了恒为空指针的 `centralWidget()->findChild(...)`，播放一开始在 Qt6Core.dll `qt_qFindChild_helper`（偏移 0xc5404）访问冲突崩溃；现改为在 MainWindow 上 `findChild`。
- 版本升至 **0.6.1**（Android versionCode 10）；功能与 0.6.0 相同（Qwen3-ASR Q8_0/Q4_K_M + Silero VAD 句级时间等）。0.6.0 的 Release 已撤回，请使用 0.6.1。

- 界面：任务列表逐项勾选 + 全选（开始识别只跑勾选项，识别中禁止改勾选）；新增「停止」；「移除勾选」批量移除并去掉清空按钮；识别参数移入「设置 → 首选项…」左右分栏对话框（即时生效，运行中禁用）；默认布局播放器固定在右下；帮助 → 模型下载…页面。

## v0.6.0 更新（2026-12-25）

- **新增内置 Qwen3-ASR-0.6B 引擎 `qwen3-asr`**（transcribe.cpp / ggml，MIT）：桌面 Windows 内置 **Q8_0**（850 MB），Android 内置 **Q4_K_M**（590 MB）；简体中文 + 标点，30 语种自动检测。
- **句级时间**：Qwen3-ASR 自身不输出时间戳，本版本用 **Silero VAD v6.2** 按停顿切段（≤约 12 秒一段）、逐段识别，再按句末标点分句并按字符数比例分配该段时长。是 VAD 句级估算，不是逐词 ForcedAligner。
- 带 Qwen 的 Windows 构建新配置默认 `qwen3-asr`；旧配置自动迁移（若模型库有 Qwen 模型）；CLI 可 `--engine qwen3-asr`，默认取 Q8_0。模型目录需同时有 `silero-vad-v6.2-F32.gguf`。whisper.cpp（含 Vulkan GPU）仍为可选回退。
- 详见 [docs/RELEASE_NOTES.md](docs/RELEASE_NOTES.md) 的 v0.6.5.2 段与 [docs/BUILD.md](docs/BUILD.md) 的 Qwen3-ASR 构建说明。

## v0.5.2 更新（2026-12-25）

- **修复「已勾选 GPU 加速但 CPU 在干活」**：v0.5.1 的 Windows 构建没有编译任何 whisper.cpp GPU 后端（`ECHOLRC_WITH_VULKAN=OFF`），`use_gpu=true` 找不到 GPU 设备就被静默回退到 CPU。0.6.5.2 的 Windows GUI/CLI 用 Vulkan SDK 1.4.370.0 + `-DECHOLRC_WITH_VULKAN=ON` 重新构建，ggml Vulkan 后端静态链接进 exe。
- 实测（RTX 3060 Laptop / 驱动 576.88）：`whisper_backend_init_gpu: using Vulkan0 backend`，枚举到 Vulkan0=NVIDIA RTX 3060（Vulkan1=Intel Iris Xe）；4.85s 中文样本 `--gpu` 冷启动 11.16s、复用缓存 0.55s（v0.5.1 CPU 45.33s），转写文本与 CPU 一致；12s 歌曲片段 1.1s，期间 nvidia-smi 显存 526→738 MiB。
- 需要系统有可用的 Vulkan 驱动（GPU 驱动自带）；无 Vulkan 设备时仍自动回退 CPU。仅 whisper.cpp 引擎使用该开关，sherpa-onnx / faster-whisper 不受影响。
- 其余同 v0.5.1；版本升至 **0.5.2**（Android versionCode 8）。构建说明见 [docs/BUILD.md](docs/BUILD.md) 的 Vulkan 章节。

## v0.5.1 更新（2026-12-23）

- 合并社区贡献者 YMY873 的 [PR #1 · Fix/reliability audit](https://github.com/lymemm/EchoLRC/pull/1)（CI 三平台通过后合并）：
  - 修复任务队列**暂停死锁**；导出默认**不覆盖已有歌词**（自动编号，新增 `--overwrite`），文本写入改为临时文件 + 原子发布；
  - MP3 内嵌歌词改为**事务式**：写临时副本 → 回读校验 → 原子替换，失败时原文件保持不变；
  - Android：取消当前任务、完成时序（导出/内嵌后才 DONE）、`AtomicFile` 状态持久化、长音频改用 PCM 直接按 300 秒分块（不再依赖 ffmpeg.exe）；
  - CLI 批量 `--out/--prompt/--offset/--overwrite` 生效、Windows 宽字符 argv/路径修复、CI 增加 ctest 与 APK 校验；
- 维护者跟进：重编 Android JNI/核心 `.so`；`reexportTask`（校对后「重新导出」）只覆盖本任务上次产物、不动别人的同名手工歌词；Windows CI `vcvars64.bat` 改用 `vswhere` 定位（不再写死 Enterprise 路径）；版本升至 **0.5.1**（Android versionCode 7）。
- 详见 [docs/RELEASE_NOTES.md](docs/RELEASE_NOTES.md) 的 v0.5.1 段。

## 功能特性

| 能力 | 状态 | 说明 |
|---|---|---|
| 纯本地离线识别（Qwen3-ASR / whisper.cpp / sherpa-onnx / faster-whisper） | ✅ 引擎全内置 | **Qwen3-ASR-0.6B（transcribe.cpp ggml + Silero VAD 句级时间，Windows 内置 Q8_0 850MB / Android 内置 Q4_K_M 590MB）**；whisper.cpp 静态链接（Windows 含 Vulkan GPU）；sherpa-onnx C API 随包分发；faster-whisper 用嵌入式 Python 3.12 + CTranslate2（桌面）；无需任何网络请求 |
| 单文件识别 / 批量文件夹识别 | ✅ | CLI 批量递归扫描；GUI 拖拽与文件夹添加；Android 多选队列 |
| 支持 MP3 / WAV / FLAC / M4A 输入 | ✅ | Windows/Linux 使用 FFmpeg；Android 使用内置 libffmpeg.so |
| 预处理为 16 kHz 单声道 16bit PCM | ✅ | 统一 `-ar 16000 -ac 1 -sample_fmt s16` |
| 导出 TXT / LRC / SRT / VTT | ✅ | 全部带标准时间码；TXT 带 UTF-8 BOM |
| MP3 内嵌歌词 USLT + SYLT | ✅ | TagLib 2.1.1 写入 ID3v2.4；写前自动备份 `*.bak`；`inspect` 可读回 |
| 时间轴可视化、手动校对、整体偏移 | ✅ 桌面 / Android | Qt TimelineView + 可编辑表格；Android 逐句编辑 |
| 分句合并 / 拆分、长句自动切分 | ✅ | 合并/按时间中点拆分/文本位置拆分/`--max-chars` |
| 任务队列：暂停/继续/取消/清空 | ✅ | CLI 与桌面串行队列；Android 前台服务队列 |
| 模型手动导入、切换、分级提示 | ✅ | 不联网下载；导入复制到本地模型库 |
| 界面中/英文与深/浅主题、可停靠布局 | ✅ 桌面离屏渲染与停靠持久化自动化通过；Android 0.5.0 真机安装/冷启动通过；0.6.5.2 APK 签名/版本静态校验通过（当时 adb 无设备，未重新真机安装） | 菜单「设置」即时切换并持久化；顶栏冗余品牌区已移除；六个 QDockWidget 工具窗口可拖动停靠、标签合并、浮动；新增项目目录树；自绘下拉/勾选框；三端 JetBrains New UI 配色（深色 `#1E1F22/#2B2D30/#3574F0`，浅色 `#F7F8FA/#FFFFFF`） |
| 本地日志 | ✅ 设置项（默认关闭） | 桌面 设置→写入本地日志；CLI `echolrc config set logging=true`；Android 设置→本地日志；默认不创建日志目录 |
| 多引擎切换 | ✅ 已内置 | whisper.cpp；sherpa-onnx（C API 动态库，三端内置）；faster-whisper（嵌入式 Python 3.12 + CTranslate2，Windows/Linux 内置） |
| 可选降噪 / 响度归一化 | ✅ | FFmpeg `afftdn` / `loudnorm` |
| 可选人声分离 | ⚠️ 接口已留 | 配置 `separationCommand`，由用户提供本地 Demucs/MDX/UVR 命令 |
| 磁盘模型持久化、断点恢复 | ✅ Android | 前台服务 + 任务状态持久化；中断任务标记为失败可重试 |
| 零网络权限 | ✅ Android | Manifest 不含 `INTERNET`，无任何网络调用代码 |

## 支持平台与架构

| 平台 | 版本 | 交付物 |
|---|---|---|
| Windows x64 | Windows 10/11 | `EchoLRC-0.6.5.2-win64-setup.exe`（NSIS 安装包，含 GUI、CLI、tiny 模型、FFmpeg）、便携目录 `dist-win/EchoLRC/` |
| Linux x64 | glibc ≥ 2.28（Ubuntu 20.04+ / Debian 10+ 等） | `echolrc_0.6.5.2_amd64.deb`、`echolrc-0.6.5.2-1.x86_64.rpm`（CLI） |
| Linux ARM64 | glibc ≥ 2.28 | `echolrc_0.6.5.2_arm64.deb`、`echolrc-0.6.5.2-1.aarch64.rpm`（CLI，GLIBC 2.28） |
| Android arm64-v8a | Android 8.0（API 26）及以上，目标 API 36 | `EchoLRC-0.6.5.2-arm64-v8a-release.apk`（正式签名侧载） |
| Linux x64 桌面 GUI | Ubuntu 24.04+ / glibc 2.39 / Qt 6.4+ | `EchoLRC-0.6.5.2-linux-x64-gui`（CI 实际构建的 ELF，约 4.5 MB，便携可执行；见 `docs/LINUX_GUI_BUILD.md`） |

> Linux 桌面 GUI 与 Windows 共用 `src/gui/` 同一套 Qt6 Widgets 源码，已由 GitHub Actions 在 Ubuntu 24.04（Qt 6.4.2 + Qt Multimedia + Wayland 平台插件）上真实编译、运行 `--version` 并离屏渲染深/浅主题与中/英文截图（run 51035572038）；Wayland 适配与中文编译说明见 `docs/LINUX_GUI_BUILD.md`。真实 Wayland 合成器会话未实测。

## 安装与快速开始

### Windows

1. 运行 `dist/EchoLRC-0.6.5.2-win64-setup.exe`（**默认申请管理员权限 / UAC 提权**，安装到 `%ProgramFiles%\EchoLRC`，开始菜单、桌面与卸载注册表项均为全机级）。请在弹出的 UAC 对话框中选择“是”。
2. 选择组件（默认全选）：桌面应用、内置 tiny 模型、内置 FFmpeg、命令行工具、说明与许可证。
3. 双击桌面或开始菜单的 **EchoLRC**，拖入音频，点击「开始识别」。
4. 识别完成后点击时间轴字幕块或表格行进行校对，再点击「重新导出」。

> 权限说明：普通（非管理员）权限下安装到受保护目录可能写入失败并报「无法写入: …」，此前的写入失败已确认与缺少管理员权限有关。当前安装器已改为管理员模式（`RequestExecutionLevel admin`）；静默安装需从已提权的终端运行 `setup.exe /S [/D=目标目录]`。卸载在「设置 → 应用」或开始菜单中执行（会再次请求管理员权限）。

便携使用：直接解压/复制 `dist-win/EchoLRC/` 到任意目录，运行 `EchoLRC.exe` 或 `echolrc-cli.exe`。`ffmpeg/` 与 `models/` 与可执行文件同目录即可被自动发现。

### Linux

```bash
sudo apt install ./echolrc_0.6.5.2_amd64.deb      # Debian / Ubuntu
sudo dnf install ./echolrc-0.6.5.2-1.x86_64.rpm   # Fedora / RHEL 系
echolrc doctor
echolrc models
echolrc transcribe song.mp3 --language zh --formats all
```

Deb 会依赖系统 `ffmpeg`；RPM 需要先启用合适的第三方仓库（如 RPM Fusion）以获得 ffmpeg。安装脚本会提示。

### Android

```bash
adb install -r dist/android/EchoLRC-0.6.5.2-arm64-v8a-debug.apk
```

打开后首次启动会自动把内置 tiny 模型复制到应用私有目录；点「＋ 音频」用系统文件选择器（SAF）选 MP3/WAV/FLAC/M4A，选择模型和语言后点「▶ 开始识别」。详见 [Android 用法](#android-用法)。

## CLI 用法

`echolrc-cli`（Linux 上符号链接为 `echolrc`）：

```text
echolrc transcribe <音频文件> [选项]       识别单个文件并导出歌词/字幕
echolrc batch <文件夹> [选项]              批量识别文件夹（递归）
echolrc lrc <文件.lrc> [--out <dir>]       把已有 LRC 转成 SRT/VTT/TXT
echolrc embed <音频.mp3> <文件.lrc>        将 LRC 同步歌词写入 MP3 ID3v2（USLT+SYLT）
echolrc inspect <音频.mp3>                 读取 MP3 中已内嵌的 USLT/SYLT
echolrc models [--dir <models>]            列出模型及分级建议
echolrc import <模型文件> [--dir <models>]  导入本地模型（复制，不联网）
echolrc engines                            列出 ASR 引擎及可用状态
echolrc config show | set <key>=<value>    查看/修改本地配置
echolrc doctor                             显示环境信息与自检
echolrc --version
```

识别常用选项：

| 选项 | 说明 |
|---|---|
| `--model <path>` | 本地模型路径（whisper.cpp 使用 `ggml-*.bin`） |
| `--engine <id>` | `whisper.cpp`（内置）、`sherpa-onnx`（内置）、`faster-whisper`（内置嵌入式 Python/CTranslate2 运行时） |
| `--language <lang>` | `zh`、`en`、`yue`、`ja`、`ko`… 或 `auto` |
| `--formats <list>` | `lrc,srt,vtt,txt` 或 `all`，默认全部四种 |
| `--out <dir>` | 输出目录（默认与音频同目录；`batch` 保留输入子目录） |
| `--overwrite` | 显式覆盖已有文本产物；默认使用统一编号，保留原文件 |
| `--embed` | 同时把同步歌词写入 MP3（自动备份 `*.bak`） |
| `--no-backup` | 写入 MP3 前不创建备份 |
| `--offset <seconds>` | 整体时间轴偏移（可负） |
| `--translate` | whisper.cpp 翻译为英文 |
| `--denoise` | FFmpeg `afftdn` 降噪 |
| `--normalize` | FFmpeg `loudnorm` 响度归一化 |
| `--max-chars <n>` | 超过 n 个字符的句子按时间比例切分（UTF-8 码点计数） |
| `--threads <n>` | 推理线程数（默认全部逻辑线程） |
| `--prompt <text>` | initial prompt（可作为热词/上下文提示） |
| `--ffmpeg <path>` | 指定 FFmpeg 路径（或环境变量 `ECHOLRC_FFMPEG`） |
| `--gpu` | 使用 GPU；**Windows 0.6.5.2 发布包已内置 ggml Vulkan 后端**（实测 RTX 3060）；系统无 Vulkan 设备时自动回退 CPU；其他平台/引擎未启用 |
| `--quiet` | 不打印进度 |

示例：

```bash
# 中文歌曲识别，并写入 MP3 同步歌词
echolrc transcribe "夜曲.mp3" --model ggml-small-q5_0.bin --language zh --embed --out ./lyrics

# 整个专辑批量识别，输出全部格式，单句最多 26 个字符
echolrc batch "D:/Music/Album" --model ggml-small-q5_0.bin --language zh --formats all --max-chars 26

# 校对后的 LRC 转为字幕
echolrc lrc lyrics/夜曲.lrc --out lyrics/subs --formats srt,vtt,txt

# 仅把已有 LRC 写入 MP3（ID3v2.4 SYLT + USLT），然后回读验证
echolrc embed "夜曲.mp3" lyrics/夜曲.lrc
echolrc inspect "夜曲.mp3"
```

启用内嵌歌词时，非 MP3 仍会正常导出歌词和字幕，并提示跳过内嵌。MP3 先在临时副本写入和回读，成功后才替换原文件。桌面暂停仅阻止开始下一个任务；Android 取消可中止当前复制、解码或推理，不会在完成导出之前把任务标记为完成。

配置保存在：

- Windows：`%APPDATA%\EchoLRC\config.json`
- Linux：`$XDG_CONFIG_HOME/echolrc/config.json` 或 `~/.config/echolrc/config.json`

可用 `echolrc config set threads=8 embedMp3=true language=zh formats=lrc,srt` 修改。模型查找顺序：可执行文件旁 `models/` → `resources/models/` → 共享目录 → 当前目录 → 配置目录。

## 桌面 GUI 用法

- **项目目录（JetBrains Project 视图风格）**：左上「项目」工具窗口点「选择项目目录…」选一个文件夹作为项目根，懒加载目录树列出子目录与支持的音频（MP3 / WAV / FLAC / M4A）；双击音频或右键「添加到任务队列」，右键文件夹「递归添加此文件夹到队列」；支持刷新、全部展开，并记住上次项目。
- **可停靠工作区**：六个工具窗口（项目、任务队列、识别参数、播放器、时间轴、歌词校对）默认左列为「项目 / 任务队列」上下分栏、右列为四面板；**拖动面板标题栏可停靠到左/右/底部，拖到其他面板上合并为标签页，拖出窗口成为独立浮动窗口**；分隔线可自由拖动调整大小，菜单「窗口(&W)」可显隐各面板（`Ctrl+Alt+1..6`）或「恢复默认布局」。布局与窗口几何自动保存到 QSettings（`ui/dockState`、`ui/dockGeometry`），切换语言或重启后保持。
- **添加任务**：点击「＋ 音频文件」「文件夹」，或把文件/文件夹直接拖进窗口；也可以从项目目录树加入。
- **自动识别与重试（v0.6.5.2）**：添加/拖入/项目树加入音频后自动开始识别；失败或取消的任务再次点击「开始识别」会重新排队（按钮保持可用）；运行中的任务也可以先取消后移除。
- **导出与内嵌**：默认识别语言中文；默认勾选 LRC、TXT、GPU 加速、写入前备份；MP3 内嵌拆分为 **SYLT（同步时间轴，默认勾选）** 与 **USLT（纯文本，可选）** 两项，LRC/SRT/VTT/TXT 均有悬停与文字说明。降噪、响度归一化选项已从界面移除。写入后自动回读校验（SYLT 逐句时间+文本 / USLT 全文），不一致自动重试最多 3 次，仍失败报「往 *.mp3 文件中导入歌词失败，原因：“…”」。
- **导入 MP3 内嵌歌词**：歌词校对工具栏「导入 MP3 歌词」读取当前 MP3 的 SYLT（优先）或 USLT 并载入校对表格。
- **模型分级与引擎兼容**：识别参数新增「模型分级」；模型下拉框按当前推理引擎过滤（不再把 ggml 模型列给 sherpa-onnx / faster-whisper），没有匹配模型时会提示应导入的模型类型。映射见《模型.xlsx》：tiny/base=轻量级、small/medium=均衡主力、large=高精度，SenseVoiceSmall/Paraformer-zh=中文优化。
- **校对性能**：识别进度刷新不再重建整张歌词表格；单元格编辑只更新变化项；选中行不再解析整表；整体偏移等按钮与输入框统一高度并垂直居中，SpinBox 使用原生上下箭头。
- **识别参数**：手动选择推理引擎、本地模型、识别语言、CPU 线程；勾选导出格式、MP3 内嵌、备份、降噪、归一化、GPU、翻译。引擎下方显示说明与不可用原因，模型分级（轻量级/均衡级/高精度级/中文专属）与设备建议实时提示。
- **任务队列**：串行处理，进度条实时更新；支持暂停/继续（暂停后不再领取新任务）、清空、移除、失败重试（库层支持）。
- **播放器**：本地试听所选任务音频，拖动进度条定位。
- **时间轴**：每个分段绘制为字幕块；点击选中对应表格行，悬停显示时间与文本。
- **歌词校对**：双击「开始 / 结束 / 歌词文本」直接编辑；「合并下一句」「拆分」「整体偏移」按钮；修改保存在内存中，点「重新导出」写出所有已选格式。
- **导入模型**：选择任意本地 `ggml-*.bin`（或 `.onnx`/`.gguf`）复制到本地模型库；不联网、不删除已有同名冲突（自动改名为 `name-1.bin`）。
- **导入 LRC**：可把已有 LRC 作为「已完成任务」载入，继续校对并重新导出。
- **导出到其他文件夹**：只写文本文件，不修改原音频。
- **帮助 → 环境诊断 / 关于**：显示 FFmpeg、核心能力、模型目录。

界面为 JetBrains New UI 风格的深/浅双主题（Fusion + 样式表 + 自绘下拉框/勾选框/输入控件，不依赖系统主题），支持简体中文/English 即时切换，菜单「设置」可切换外观与写入本地日志（默认关闭）。在 Windows 下离屏渲染验证；新版截图见 `docs/screenshots/windows-gui-dock-*.png`。

## Android 用法

- **零权限导入**：使用系统 SAF（Storage Access Framework）选音频，不需要 `READ_MEDIA_AUDIO` 权限。
- **模型**：首次启动自动复制内置 `ggml-tiny-q5_1.bin` 到 `/data/data/com.lymemm.echolrc/files/models/`；点「导入模型」可多选 `ggml-*.bin` / `.onnx` / `tokens.txt` 散文件，或直接选模型包 ZIP 解压导入。内置 sherpa-onnx 引擎支持 ONNX 模型（SenseVoice / Paraformer / Whisper ONNX）；faster-whisper 仅桌面端。大型模型通过 `docs/MODEL_DOWNLOADS.md` 中的官方直链自行下载后一键导入。
- **识别**：点「▶ 开始识别」后在 `RecognizeService` 前台服务（常驻通知）串行处理队列；离开应用后仍继续，规避后台限制。Android 13+ 的通知权限为可选，拒绝不影响前台服务。
- **语音处理**：`MediaBridge.convertToWav` 通过内置 `libffmpeg.so` 解码 MP3/WAV/FLAC/M4A 并重采样为 16kHz 单声道 16bit PCM；`NativeCore.transcribeWav` 在 JNI 中调用 whisper.cpp。
- **歌词校对**：点击任务的「校对歌词」逐句编辑时间（`mm:ss.xx` 或 `hh:mm:ss`）与文本，保存后自动重新导出。
- **导出到文件夹**：点击「导出到文件夹」通过系统目录选择器（SAF）把 LRC/SRT/VTT/TXT 写入用户选择的文件夹；若启用 MP3 内嵌，还会把写入 USLT+SYLT 后的 MP3 副本（`<标题>.tagged.mp3`）导出到该文件夹（应用不会直接改写 SAF 中的原文件）。
- **任务控制**：暂停/继续、取消全部、清除已完成；应用被系统杀掉后重启，中断的「运行中」任务自动标记为失败并保留已完成结果。
- **语言与格式**：Spinner 选择 `auto/zh/en/yue/ja/ko` 与 5 组导出格式；勾选「写入 MP3 歌词」。
- **设备建议**：手机不推荐 large 系列；推荐 tiny/base 或 small-Q5；线程数上限默认 6。

> 注意：Android 安装包已内置 sherpa-onnx 引擎（`libsherpa-onnx-c-api.so` + `libonnxruntime.so`）；导入 SenseVoice/Paraformer/Whisper ONNX 模型即可在本地识别，无需联网。faster-whisper 仅 Windows/Linux 桌面端内置。

## 模型管理与分级

安装包内置全部推理引擎/运行时与 tiny 模型；**大型模型权重由用户从 Hugging Face 官方直链下载**（链接清单见 [docs/MODEL_DOWNLOADS.md](docs/MODEL_DOWNLOADS.md)），程序不包含任何下载代码。导入方式：

- whisper.cpp：`ggml-*.bin`（官方量化模型，如 `ggml-tiny-q5_1.bin`、`ggml-small-q5_0.bin`、`ggml-medium-q5_0.bin`、`ggml-large-v3-turbo-q5_0.bin`）
- sherpa-onnx：SenseVoiceSmall（`sherpa/sense-voice/`）、Paraformer（`sherpa/paraformer-zh/`）、Whisper ONNX（`sherpa/whisper-base/`）；官方原始目录名可直接导入并自动规范化；散文件 `model.int8.onnx` + `tokens.txt` 可多选导入
- faster-whisper（仅桌面）：CTranslate2 目录 `faster-whisper/<名称>/`，包含 `model.bin`、`config.json`、`tokenizer.json` 与 `vocabulary.txt`（large-v3 为 `vocabulary.json`）
- 其他：`.gguf` 等（仅提示，不保证兼容）

分级规则（`classifyModel`）：

| 文件名包含 | 分级 | 建议 |
|---|---|---|
| `tiny`、`base` | 轻量级 | 老旧设备、快速预览 |
| `small`、`medium` | 均衡级 | 全设备通用主力 |
| `large` | 高精度级 | 仅桌面高配；移动端不推荐 |
| `sensevoice`、`sense-voice`、`paraformer` | 中文专属 | 中文识别增强（内置 sherpa-onnx 引擎） |
| 其他/`.onnx` | 其他/均衡 | 提示用户确认 |

`importModel` 复制模型到模型库；如果同名文件已存在且不是同一文件，自动命名为 `name-1.ext`，不会覆盖用户已有模型。`scanModels` 列出 `.bin`、`.onnx`、`.gguf` 并跳过 tokenizer 文件。

内置 tiny 模型：`resources/models/ggml-tiny-q5_1.bin`（30.7 MB，来自 whisper.cpp 官方 Hugging Face 仓库；许可见 `THIRD_PARTY_NOTICES.md`）。该模型用于开箱即用的轻量快速识别，识别效果有限（实测中文带繁体输出，英文约 9 秒音频输出 1 段）。更高精度请导入 small/medium 等模型。

## ASR 引擎

| 引擎 | 状态 | 说明 |
|---|---|---|
| **whisper.cpp** | ✅ 内置真实推理 | MIT；Windows/Linux/Android 共用 C++ 核心；FFmpeg 预处理 → 16k 单声道 → 5 分钟分块 → whisper_full（beam search，带时间戳）→ 时间轴归一化。我们实测了 tiny Q5_1 模型对中英文 WAV/MP3/M4A 的本地识别 |
| **sherpa-onnx** | ✅ 已内置 | 随包分发 onnxruntime + `sherpa-onnx-c-api.dll/.so` 并动态加载；支持 SenseVoice、Paraformer 与 Whisper ONNX 模型（Windows/Linux/Android） |
| **faster-whisper / WhisperX** | ✅ 已内置（仅桌面） | Windows/Linux 安装包内置嵌入式 Python 3.12 + faster-whisper 1.2.1 + CTranslate2 4.9.4 + PyAV 15.1.0 及适配器；显式设置 `ECHOLRC_FASTER_WHISPER_CMD` 时仍可用外部命令覆盖 |

引擎完全解耦：UI 与服务层只调用 `transcribeFile` / `transcribeStandardWav` 标准接口。程序不会自动切换引擎，由用户手动选择；引擎不可用（如 Android 上的 faster-whisper）时 `echolrc engines` 会显示原因。外部命令 `ECHOLRC_SHERPA_CMD` / `ECHOLRC_FASTER_WHISPER_CMD` 仅在用户显式设置时覆盖内置实现。

## 输出格式与 MP3 内嵌歌词

- **LRC**：`[mm:ss.xx]文本`，可选元信息 `[ti:] [ar:] [al:] [by:] [offset:毫秒]`；解析支持一行多时间标签、`[mm:ss:xx]` 旧式百分秒、`hh:mm:ss.xxx`。时间单位精确到 10ms。
- **SRT**：标准 `序号 / hh:mm:ss,mmm --> hh:mm:ss,mmm / 文本`，空行分隔。
- **VTT**：`WEBVTT` 头 + `hh:mm:ss.mmm`，文本中 `& < >` 转义。
- **TXT**：UTF-8 带 BOM，每行一句。
- **MP3 内嵌**：TagLib 2.1.1 写入 ID3v2.4，同时写
  - `USLT`（UnsynchronizedLyricsFrame）：完整 LRC 文本（`description=EchoLRC`，UTF-8）
  - `SYLT`（SynchronizedLyricsFrame）：绝对毫秒时间戳 + 歌词（type=Lyrics）
  - 写前将原 MP3 复制为 `.bak`（不覆盖已有备份，自动编号）；写入失败会报错；旧 SYLT 会被替换。
  - 用 `echolrc inspect` 读取验证（本机实测中文 2 句 MP3：USLT 存在、SYLT 2 句，时间/文本正确）。

非 MP3 文件启用内嵌会返回中文错误；Android 导出时对非 MP3 会跳过并说明。

## 隐私与离线声明

- **无网络代码**：核心、CLI、Qt GUI、Android 均不调用 HTTP/socket；Android Manifest 不声明 `INTERNET`，只声明 `FOREGROUND_SERVICE`、`FOREGROUND_SERVICE_DATA_SYNC`、`POST_NOTIFICATIONS`（与 AndroidX 自动加入的内部权限）。
- **无账号、无遥测、无广告、无远程开关、无内容审查**。
- **数据只在本机**：Windows 配置在 `%APPDATA%\EchoLRC`，音频输出写在用户选择的目录；Linux 输出在 `--out` 或音频同目录，配置在 `~/.config/echolrc`；Android 全部在应用私有目录 `/data/data/com.lymemm.echolrc/files`，导出才经 SAF 写入用户选择的文件夹。
- **临时文件**：预处理 WAV 写在系统临时目录的 `echolrc-<pid>-<timestamp>` 目录，识别结束即删除；如果系统 TEMP 不可写，会回退到当前目录 `echolrc-tmp-<pid>`。Android 工作目录在 `files/work/<任务id>`。
- **模型**：只来自内置资产或用户手动导入；不下载。

## 从源码构建

**完整、逐步骤的环境/配置/编译/运行/测试/打包说明见 [docs/BUILD.md](docs/BUILD.md)。** 快速版本：

### 环境要求

| 平台 | 工具 |
|---|---|
| Windows 核心+CLI | Visual Studio 2022（MSVC 14.4x）、CMake 3.20+、Ninja、FFmpeg（PATH）；或者 Qt 自带 MinGW 13.1 工具链（我们最终交付使用 MinGW 构建 GUI 与 CLI） |
| Windows GUI | Qt 6.10+（实测 6.11.2 mingw_64，含 Widgets、Multimedia、Network）、MinGW 13.1、CMake 3.30+、Ninja、`windres`/`rc.exe`、`windeployqt` |
| Linux 构建 | GCC 11+ / Clang、CMake、Ninja、FFmpeg、Qt6（仅 GUI）；或 Windows 上用 Zig 0.15.1 交叉编译 CLI（本项目实际使用） |
| Android | JDK 17+（实测 JDK 25）、Android SDK（compileSdk 37，build-tools 36.0.0+）、NDK 27.2.12479018、Gradle 9.8.1（wrapper 自带）、CMake 3.30+、Ninja |
| 打包 | NSIS 3.x、nFPM 2.49.2、Python 3.10+（打包脚本仅标准库） |

第三方源码全部内嵌在 `third_party/`（whisper.cpp、ggml、TagLib 2.1.1、utfcpp、nlohmann/json）以及预编译 Android FFmpeg（`third_party/ffmpeg-android/`）。**无需联网获取源码依赖**。

### Windows 构建（实测路径）

```powershell
# 1) 核心库 + CLI（MSVC + Ninja）
cmake -S . -B build-win -G Ninja -DCMAKE_BUILD_TYPE=Release `
  -DECHOLRC_BUILD_GUI=OFF -DECHOLRC_BUILD_TESTS=ON
cmake --build build-win --target echolrc-cli echolrc-tests -j 8
build-win\echolrc-tests.exe
build-win\echolrc-cli.exe doctor

# 2) GUI（MinGW + Qt6）
cmake -S . -B build-gui -G Ninja -DCMAKE_BUILD_TYPE=Release `
  -DCMAKE_PREFIX_PATH=D:/Qt/6.11.2/mingw_64 `
  -DECHOLRC_BUILD_TESTS=OFF
cmake --build build-gui --target echolrc-gui echo-cli -j 8
```

Qt 的 MinGW 工具链需要把 `D:\Qt\Tools\mingw1310_64\bin`、`D:\Qt\6.11.2\mingw_64\bin`、`D:\Qt\Tools\CMake_64\bin`、`D:\Qt\Tools\Ninja` 加入 PATH。若路径含中文/`&`，Gradle、windres、CMake 子进程可能失败，建议把工程克隆到纯 ASCII 路径再构建（如 `E:\dev\echolrc`）。

### Android 构建

```bash
# 1) Gradle 源码 + Java + JNI
cd android
./gradlew --offline assembleDebug     # 或在线补齐 Maven 依赖后 assembleDebug
# 产物：android/app/build/outputs/apk/debug/app-debug.apk
```

JNI/原生库需要先由 Android NDK 的 CMake 构建，再把 `.so` 与模型复制到 `android/app/src/main/jniLibs/arm64-v8a/` 与 `assets/models/`（`android/app/src/main/jni/CMakeLists.txt` 通过 `add_subdirectory` 复用仓库根 `CMakeLists.txt` 构建 `libasrcore.so` 和 `libecholrc_jni.so`，链接 `third_party/ffmpeg-android/lib/libffmpeg.so`）。完整步骤见 [docs/BUILD.md](docs/BUILD.md) 与 [docs/ANDROID_BUILD.md](docs/ANDROID_BUILD.md)。

> 注意：Gradle wrapper 对含 `&` 的 Windows 路径会解析失败（`gradlew.bat` 引号问题）。把 `android/` 复制到 ASCII 路径（例如 `E:\android_build`）后运行即可，本仓库就是这样完成 APK 构建的。

### Linux（CLI 实测路径：Zig 交叉编译）

```powershell
# 在 Windows 上用 Zig 交叉编译（本机无 WSL/Docker 时的路径）
$env:ZIG_EXE = "C:\tools\zig\zig-x86_64-windows-0.15.1\zig.exe"
$env:ZIG_GLOBAL_CACHE_DIR = "C:\zig-cache\global"; $env:ZIG_LOCAL_CACHE_DIR = "C:\zig-cache\local"
$env:TEMP = "C:\zig-cache\tmp"; $env:TMP = "C:\zig-cache\tmp"
cmake -S . -B build-linux -G Ninja `
  -DCMAKE_TOOLCHAIN_FILE="$PWD/cmake/toolchains/zig-linux-x86_64.cmake" `
  -DCMAKE_BUILD_TYPE=Release -DECHOLRC_BUILD_GUI=OFF -DECHOLRC_BUILD_TESTS=OFF
cmake --build build-linux --target echolrc-cli -j 8
```

ARM64 用 `cmake/toolchains/zig-linux-aarch64.cmake`，并加 `-DGGML_CPU_REPACK=OFF`（Zig aarch64 下 ggml 的 ARM repack 内核与通用 repack 存在重复符号，已实测规避）。更推荐在真实 Linux 机器上用 GCC/Clang 原生编译。

### 生成安装包

```powershell
# Windows：先布置 dist-win/EchoLRC，再运行 NSIS
# （详见 docs/PACKAGING.md，脚本 scripts/windows/package.ps1）

# Linux：nfpm + Python 打包脚本
python scripts/linux/build_packages.py `
  --x86-cli build-linux/echolrc-cli `
  --arm64-cli build-linux-arm64/echolrc-cli `
  --models resources/models --out dist/linux --nfpm "C:\tools\nfpm.exe"
```

## 测试与验证状态

**已在本机实际验证：**

| 测试 | 结果 |
|---|---|
| 核心单元测试 `echolrc-tests`（时间格式 LRC/SRT/VTT/TXT、LRC 解析往返、偏移/合并/拆分/长句切分/归一化、模型分级、配置往返、模型导入、导出、诊断） | ✅ 全部通过（`全部单元测试通过`） |
| 真实 whisper.cpp 推理（Windows 内置源码，ggml-tiny-q5_1.bin） | ✅ 中文 MP3（4.85s）识别 2 句：「今天天氣很好」「我們一起去公園散步吧」；英文 M4A（9.35s）识别输出 1 段；**批量模式 7/7 全部成功**；修复 abort 回调 bug 后在 Debian 13 也通过 |
| MP3 ID3v2 USLT + SYLT 写入/读取 | ✅ `echolrc embed` 写入后 `echolrc inspect` 回读 USLT 全文 + SYLT 2 句时间/文本；生成 `*.bak` |
| Windows GUI 渲染 | ✅ v0.6.5.2 `--screenshot`（1420×880 深/浅、900×580 窄窗、标签页/自定义）：六个可停靠工具窗口（项目目录树、任务队列、识别参数、播放器、时间轴、歌词校对）全部渲染并可持久化；停靠/标签/浮动/隐藏布局经隔离 `ui/dockState` 往返恢复。无可用 vision 模型，未做人工观感评审；真实鼠标拖拽手感需人工确认 |
| Windows 安装包 | ✅ NSIS 3.11 编译成功 `EchoLRC-0.6.3-win64-setup.exe`（约 977 MiB / 1,025,295,521 字节，7-Zip 校验 `Everything is Ok`，5960 个文件；GUI/CLI 含 ggml Vulkan 后端 + Qwen3-ASR Q8_0），含 GUI/CLI、FFmpeg、sherpa-onnx DLL、嵌入式 Python 3.12 + faster-whisper 运行时、Qwen3-ASR-0.6B-Q8_0（850,423,456 字节）+ silero-vad-v6.2-F32.gguf + transcribe.cpp 运行时 DLL、tiny 回退模型、文档、卸载程序。⚠️ 本机为受限非管理员环境，未做静默安装自动化验证；建议在普通桌面双击完成安装→运行→卸载 |
| Android APK | ✅ v0.6.3 `EchoLRC-0.6.3-arm64-v8a-release.apk`（666,636,673 字节，正式签名 v2/v3，内置 Q4_K_M 590MB + Silero VAD + transcribe.cpp arm64 .so）；`aapt dump badging`：versionCode 12、versionName 0.6.3、arm64-v8a、无 INTERNET。⚠️ 0.5.0 APK 曾在真机（25079RPDCC / Android 17）覆盖安装并冷启动成功；0.6.3 打发布包时 `adb devices` 无设备，仅做 apksigner/aapt 静态校验，未在真机安装 |
| Linux x86_64 ELF | ✅ Zig 交叉编译成功，ELF64 x86_64，glibc 需求 ≤2.28 |
| Linux ARM64 ELF | ✅ Zig 交叉编译成功（`-DGGML_CPU_REPACK=OFF`），ELF64 AArch64（machine=183） |
| Linux deb/rpm | ✅ 4 个包生成成功；解析 deb 确认架构 amd64/arm64、依赖 ffmpeg、postinst、文件清单（`/usr/bin/echolrc-cli`、`/usr/bin/echolrc` 相对符号链接、`/usr/share/echolrc/models/ggml-tiny-q5_1.bin`、文档）；rpm 有合法 lead/header、x86_64/aarch64 字符串。✅ **在真实 Debian 13 (trixie) x86_64 虚拟机（SSH，4 vCPU / 2 GB）上 `sudo dpkg -i echolrc_0.6.5.2_amd64.deb` 安装成功**：`echolrc doctor`、中文 MP3 识别 2 句、显式 zh/en 识别、`batch` 混合 MP3/FLAC/M4A 且 `--language auto` 自动检测中/英文 3/3 并写入嵌套目录 LRC+SRT、`lrc` 转换、`config set/show`、`embed` + `inspect` 回读 USLT+SYLT 及 `.bak` 均通过。⚠️ ARM64 包与 RPM 未在对应真机安装运行 |

**未完成 / 未实测：**

- Linux GUI、ARM64 Linux 包、RPM 在真实 RPM 发行版上的安装运行（仅 x86_64 deb 在真实 Debian 虚拟机安装运行；详见上文）。
- Windows 安装器的静默安装/卸载自动化（见上）。
- Android 真机：0.5.0 已在小米平板（25079RPDCC / Android 17 / arm64-v8a）通过 `adb push` + `pm install -r -t` 覆盖安装并冷启动驻留前台；**0.6.5.2 打包时 adb 无设备**，只做了签名/版本/权限静态校验，未在真机安装。0.6.5.2 的取消/长音频 PCM 分块/自动重试/GUI 勾选 GPU 等交互需人工确认（Vulkan GPU 后端已由 CLI 实跑 RTX 3060 验证）。
- Linux/Android 上的 sherpa-onnx 真机推理与 Linux 上的 faster-whisper 真机推理（运行时与安装包已内置并做了归档/架构检查，但本机无可用 Linux/Android 真机环境，未实机运行）。
- 人声分离真实运行（仅接口/配置占位）。
- Linux GUI 真实 Wayland 合成器会话（窗口装饰/输入法/分数缩放）与音频试听（CI offscreen 无 PulseAudio）的实测；编译、启动、离屏渲染已由 CI 通过。

## 打包与发布

- Windows：`packaging/windows/installer.nsi`（NSIS MUI2），产物 `dist-win/EchoLRC-0.6.5.2-win64-setup.exe`；当前副本在 `dist/EchoLRC-0.6.5.2-win64-setup.exe`。
- Linux：`scripts/linux/build_packages.py`，产物在 `dist/linux/`：`echolrc_0.6.5.2_amd64.deb`、`echolrc_0.6.5.2_arm64.deb`、`echolrc-0.6.5.2-1.x86_64.rpm`、`echolrc-0.6.5.2-1.aarch64.rpm`、`SHA256SUMS-linux.txt`。
- Android：`dist/android/EchoLRC-0.6.5.2-arm64-v8a-debug.apk`（约 61 MB，debug 签名；发布前请换成自己的 release keystore）。
- 校验和见 `dist/SHA256SUMS.txt`。
- Git 标签：本地仓库有 `v0.4.0-src`（核心源码阶段）与 `v0.4.0`（完整交付）。发布脚本/CI 示例见 `.github/workflows/` 与 [docs/RELEASE.md](docs/RELEASE.md)。
- 已发布：GitHub 仓库 [lymemm/EchoLRC](https://github.com/lymemm/EchoLRC)，当前版本 [v0.6.5.2](https://github.com/lymemm/EchoLRC/releases/tag/v0.6.5.2)（Windows 安装器、Android 正式签名 APK、Linux GUI ELF、4 个 Linux CLI 包、模型直链清单与校验和）。

## 目录结构

```
├─ CMakeLists.txt                  顶层 CMake 构建入口
├─ include/echolrc/                公共 C++ 接口
├─ src/
│  ├─ core/                        识别核心、模型/配置、时间轴、FFmpeg、导出与标签
│  ├─ service/                     任务队列服务层
│  ├─ cli/                         命令行 echolrc-cli
│  └─ gui/                         Qt6 桌面端（主窗口、播放器、首选项、日志）
├─ android/                        Android Gradle 工程（Java UI + JNI）
├─ resources/
│  ├─ models/                      tiny 模型（入库）；本地 Qwen Q8_0 + Silero VAD（大文件不入库）
│  └─ windows/                     app.rc/app.res、图标
├─ packaging/                      Windows NSIS、内置引擎适配器与许可证
├─ scripts/                        各平台构建/打包脚本（windows/linux/android/macos）
├─ cmake/toolchains/               Zig Linux 交叉编译工具链
├─ tools/                          本机 Windows 构建批处理
├─ tests/                          单元测试、CLI smoke、fixtures 测试音频
├─ docs/                           架构/构建/打包/Android/模型/发布说明/截图
├─ third_party/                    第三方源码与预编译库（whisper.cpp/ggml/taglib/ffmpeg-android 等）
├─ model-manifest/                 内置模型 Manifest（builtin-model.json：文件名/大小/SHA；Android/桌面/CI 共用）
├─ dist/                           发布产物（不入库）：v0.4.0–v0.6.5.2 全部旧版本发布包 + 当前校验文件
│  ├─ android/                     各版本 APK
│  └─ linux/                       各版本 deb/rpm/GUI ELF + SHA256SUMS-linux.txt
├─ .github/workflows/build.yml    CI
└─ README.md / README.zh-CN.md / LICENSE / THIRD_PARTY_NOTICES.md / AGENTS.md
```

> `build*/`、`dist-win/`、`test-out/` 以及 `dist/linux/.work/` 是可由构建/打包脚本重建的临时产物，已清理且不入库。

## 已知限制与路线图

- `libasrcore` 以静态库提供（Android 上为共享库），公共 API 覆盖时间轴、识别、导出、标签；Qt GUI 直接调用核心库，未单独拆出脚本化 GUI 服务。
- 识别分段来自 whisper.cpp 的句级时间戳；词级对齐（WhisperX）尚未内置。
- 5 分钟分块目前无重叠；长音频时间戳依赖 whisper.cpp 每块的 10ms 精度时间戳与统一偏移，尚无跨块全局校准优化。
- 人声分离/热词词典（prompt 可用）仍需自行配置；whisper.cpp GPU 已在 Windows 0.6.5.2 内置 Vulkan 并实测（RTX 3060），CUDA 未内置；sherpa-onnx / faster-whisper 的 GPU 未验证。
- Linux deb/rpm 仅含 CLI；Linux GUI 以独立 ELF `EchoLRC-0.6.5.2-linux-x64-gui` 交付（CI 构建，依赖系统 Qt 6.4+），尚未打进 deb/rpm。
- Windows 内置 FFmpeg 为 GPL 共享构建（不是因为需要 GPL 组件，而是 BtbN 仅提供 GPL 预编译共享版）。如需要完全 LGPL，可自行替换同目录 DLL 与 ffmpeg.exe。
- Android 为 debug 签名、debuggable 构建（APK 约 61 MB，含未 strip 调试信息的本地库）；发布到应用商店前需要 release 签名与 `assembleRelease`。
- 发布前修复：`onWhisperAbort` 误把 `std::function::operator bool` 当取消结果（非空回调恒真），导致 GUI/批量队列在 whisper 编码阶段返回 `-6`——已改为真正调用回调；`whisper_full` 的 `detect_language` 是“仅检测语言”开关，正常 auto 识别必须为 `false`，已修正；deb 的 `postinst` 必须 LF 换行且 `echolrc` 符号链接必须包内相对。详见 [docs/RELEASE_NOTES.md](docs/RELEASE_NOTES.md)。
- 未在真实手机/平板、真实 Linux 桌面测试。
- 模型质量：tiny 模型输出可能为繁体中文或漏句，请导入更大的模型并人工校对。

## 许可协议

- EchoLRC 本体：**GPL-3.0-or-later**，见 [LICENSE](LICENSE)。
- 第三方组件与许可证见 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)。
- 本软件仅提供本地技术工具能力，用户使用行为、音频内容责任归用户本人。
