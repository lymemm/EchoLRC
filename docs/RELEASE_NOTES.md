# EchoLRC v0.5.2 发布说明

发布日期：2026-12-25 · 许可：GPL-3.0-or-later

## 本轮更新（v0.5.2）

**主题：Windows 版 whisper.cpp 启用 Vulkan GPU 后端，修复「勾选 GPU 加速但仍由 CPU 推理」。**

### 根因

- v0.5.1 及更早的 Windows 发布包在 CMake 配置时 `ECHOLRC_WITH_VULKAN=OFF`、`GGML_VULKAN=OFF`，**没有编译任何 whisper.cpp GPU 后端**。
- GUI 勾选「GPU 加速」只是把 `TranscribeOptions.useGpu=true` → `whisper_context_params.use_gpu=true` 传入；whisper.cpp 的 `whisper_backend_init_gpu()` 只枚举到 CPU，日志为 `device 0: CPU (type: 0)` / `no GPU found`，随后 `whisper_backend_init()` 仍加入 CPU 后端完成推理（静默回退）。CLI `--gpu` 同样无效。
- 该复选框只对 whisper.cpp 引擎生效；sherpa-onnx / faster-whisper 不读取 `useGpu`。

### 修复与变更

- Windows GUI/CLI 现在以 **Vulkan SDK 1.4.370.0**、`-DECHOLRC_WITH_VULKAN=ON` 重新构建，ggml Vulkan 后端（含 SPIR-V 着色器）静态链接进 `echolrc-gui.exe` / `echolrc-cli.exe`。可执行文件约 50 MB（此前约 32 MB）。
- Windows CI 增加「安装 Vulkan SDK」步骤，并在 GUI 配置时传入 `-DECHOLRC_WITH_VULKAN=ON`（所以 CI 的 Windows 便携产物也带 Vulkan 后端）。
- CMake 选项默认值仍为 OFF（Linux/ARM/Android 与普通桌面构建不强制要求 Vulkan SDK）；正式 Windows 发布包显式 ON。
- `docs/BUILD.md` 新增「Windows GPU（Vulkan）构建」：Vulkan SDK 所需文件、为什么源码/构建路径必须是纯 ASCII（ggml-vulkan 的着色器生成命令在含 `&` / 中文的路径下会被 cmd 拆坏：`'歌词生成软件_开发说明书' is not recognized` / `Error opening file ... (Invalid argument)`，可用 `mklink /J` 建 ASCII 目录联接）、完整命令和验证方法。
- 版本升至 **0.5.2**（Android `versionCode 8 / versionName 0.5.2`）；功能/修复与 0.5.1 相同（合并 PR #1：暂停死锁、防覆盖+原子导出、MP3 事务写、Android 取消/完成语义、长音频 PCM 分块，以及维护者跟进）。

### 实机验证（Windows，RTX 3060 Laptop / NVIDIA 576.88 / Vulkan 1.4.x）

- 用启用 Vulkan 的 `echolrc-cli.exe transcribe tests\fixtures\speech-zh.mp3 --model ggml-tiny-q5_1.bin --language zh --gpu`（在临时副本上）运行，stderr 出现：
  - `ggml_vulkan: Found 2 Vulkan devices:` → `0 = NVIDIA GeForce RTX 3060 Laptop GPU`、`1 = Intel(R) Iris(R) Xe Graphics`
  - `whisper_model_load: Vulkan0 total size = 31.57 MB`
  - `whisper_backend_init_gpu: using Vulkan0 backend`
- 同一 4.85 秒样本：v0.5.1（CPU，45.33s）→ v0.5.2 Vulkan 冷启动（含着色器缓存初始化）11.16s → 缓存复用 0.55s。CPU 与 Vulkan 的 LRC 文本/时间戳一致（仅标题来自文件名不同）。
- 12 秒真实歌曲片段：`--gpu` 总耗时约 1.1s；其间 `nvidia-smi` 采样显示显存 526→738 MiB，GPU 利用率有活动。
- 没有 Vulkan 设备时，whisper.cpp 会打印 `no GPU found` 并回退 CPU（不会再假装使用 GPU）。需安装可用的 GPU/Vulkan 驱动；无需另行安装 SDK。
- 本地 MSVC 核心/CLI/测试、Qt Vulkan GUI/CLI 编译通过；完整单元测试通过（含 PR 新增测试）；Android/ Linux 产物按 0.5.2 重新打包。

### 已知限制

- `useGpu` 仍只影响 whisper.cpp；sherpa-onnx / faster-whisper 的 GPU 路径未实现/未验证。
- GPU 设备由 whisper.cpp 默认选第 0 个 Vulkan 设备（本机为 RTX 3060 独显）；暂不提供设备选择 UI。
- Vulkan 首次运行需要编译/缓存着色器（本机约 11s，之后约 0.55s 同一样本）。
- 仅 Windows 发布包启用 Vulkan；Linux 发行包、Android 仍为原后端。
- Android 0.5.2 APK 仅静态校验（签名 v2/v3、versionCode 8、versionName 0.5.2、arm64-v8a、无 INTERNET）；真机交互/多引擎/GPU 仍待人工确认。

---

# EchoLRC v0.5.1 发布说明

发布日期：2026-12-23 · 许可：GPL-3.0-or-later

## 本轮更新（v0.5.1）

在 v0.5.0 基础上合并社区贡献者 YMY873 的 [PR #1 · Fix/reliability audit](https://github.com/lymemm/EchoLRC/pull/1)（3 个 commit，经维护者批准 CI 后三平台全部通过），并追加维护者跟进提交：

1. **修复桌面队列“暂停”死锁**：`TaskQueue::pause()` 曾在持有 `mutex_` 时调用 `notify()`（再次锁同一非递归互斥量）→ 点击暂停会让 UI 卡死。现在在锁外通知；新增带超时的队列暂停/恢复单测。
2. **导出不再静默覆盖已有歌词**：默认不覆盖——目标文件名已存在时统一采用 `song (2).lrc/.srt/...` 编号；新增显式 `--overwrite` 与 `ExportOptions::overwrite`。文本写出改为临时文件 + 原子发布（`src/core/file_transaction.h`），避免截断损坏；修复 `writeTextFile` 的路径/目录替换等边界。
3. **MP3 内嵌歌词改为事务式**：先在原 MP3 同目录的临时目录对副本写入，回读校验（USLT 全文 / SYLT 每句毫秒+文本）通过后才备份并用原子替换发布；各次重试都从原件重新复制，失败时原文件保持不变（不再需要用户手工恢复 `.bak`）；`Utf8FileStream` 修复 64 位大块读写、错误检测、`fsync`；Windows 改用宽字符 `_wsopen`。
4. **非 MP3 的混合导出**：启用 MP3 内嵌但输入不是 MP3 时，改为正常导出 LRC/SRT/VTT/TXT 并给 `ExportResult::warning`（“已跳过 MP3 内嵌歌词”），不再让整个任务导出失败。
5. **Android 取消/完成语义**：`cancelAll()` 现在通过 JNI `CancelListener` 真正中断当前任务（复制音频、FFmpeg 解码 interrupt_callback、Whisper 推理）；中途取消标 `CANCELLED` 并清理临时 WAV/输入副本；仅在导出/内嵌完成后才置 `DONE`（此前会提前写 DONE/100）。`TaskModel.saveAll` 改用 `AtomicFile`，RUNNING 状态先落盘，`START_NOT_STICKY`，并用主线程 Handler 串行化 worker 退出与新的启动请求，避免“退出时吃掉一次开始”。
6. **Android 长音频分块不再依赖 ffmpeg.exe**：新增 `src/core/standard_wav.h`，直接解析 16kHz/单声道/16-bit PCM WAV，按 300 秒 PCM 帧分块进入 `runWhisperPcm()`；`runWhisperEngine` 同用此读取器。修复 Android 上 >5 分钟音频分块因外部可执行文件不存在而失败。
7. **CLI / 路径修复**：`batch` 现在真正应用 `--out`（保留输入子目录结构）、`--prompt`、`--offset`、`--overwrite`；Windows 从 `CommandLineToArgvW` 取 Unicode argv；`findFfmpeg`/`findExecutable`/`defaultConfigPath` 使用宽字符环境；Qt 侧 `QFile::encodeName` 改 `toUtf8`（中文/emoji 路径），新增带非 ASCII 路径的回归测试。
8. **CI / 测试**：`ctest`（单元测试 + `tests/cli_smoke.cmake` 的 tiny 模型真实批量识别、--out 子目录、防覆盖/偏移）；Linux `ldd` 缺库检查、移除假的 Wayland 冒烟；Windows CI 补 `qoffscreen.dll`、GUI 离屏冒烟；Android CI 用 apksigner/aapt 校验 arm64、无 INTERNET 权限；MSVC 加 `/utf-8`。新增 `docs/MAINTENANCE_AUDIT.md`、`AGENTS.md`、`file_transaction.h`、`standard_wav.h`、`jni_helpers.h`、`cli_smoke.cmake` 与多项单测。
9. **维护者跟进（合并后同一 0.5.1 中）**
   - 以 PR 源码用 NDK 重新编译 `libecholrc_jni.so` / `libasrcore.so` 并更新 `android/app/src/main/jniLibs/arm64-v8a/`（PR 原提交只改 JNI C++，未更新预编译 `.so`，直接出包会在运行时找不到 `transcribeWavCancellable` / `convertToWavCancellable`）。
   - `reexportTask()` 覆盖语义：校对后点击「重新导出」只覆盖**本任务上一次导出的产物**（从其 `outputFiles` 推导基名，如 `song (2)`），不会生成新的 `song (3)`，也绝不覆盖目录里预先存在的手工同名歌词；新增回归测试。
   - Windows CI 的 `vcvars64.bat` 不再写死 `VS 2022 Enterprise` 路径：用 `vswhere -latest -products * -requires …VC.Tools.x86.x64 -property installationPath` 找到安装，再走相对子路径 `VC\Auxiliary\Build\vcvars64.bat`（Enterprise/Professional/Community 通用）。
   - 版本统一升至 **0.5.1**：CMake、`echolrc.h`、`app.rc/app.res`（windres -O coff）、NSIS `APP_VERSION`、Android `versionCode 7 / versionName 0.5.1`、Linux 打包脚本与文档/截图。

## 验证摘要（v0.5.1）

- **PR #1 CI**（已由维护者批准 `action_required`）：run [51232475120](https://github.com/lymemm/EchoLRC/actions/runs/51232475120) 的 Linux / Windows / Android 三个 job 全部 **success**（含 ctest、Linux GUI 离屏、Windows GUI 离屏、Android debug APK 签名/权限校验）。
- **本地**：MSVC 重编核心 + CLI + tests 通过，`echolrc-tests` 输出「全部单元测试通过」（含 PR 新增的暂停/防覆盖/MP3 事务/WAV 分块测试以及本轮的 reexport 覆盖回归测试）；MinGW Qt GUI 重编 `BUILD_OK`；NDK 重编 JNI 成功且新 `.so` 含新增 Cancellable 符号。
- **0.5.1 资产**：Windows 安装器、Android 0.5.1 release APK（versionCode 7 / 0.5.1，真机覆盖安装冷启动）、Linux GUI ELF（main push CI）、4 个 Linux deb/rpm 重打；SHA256 见 `dist/SHA256SUMS.txt` 与 Release 资产。

## 已知限制

- 贡献者的审计明确未做真机/多引擎验证：sherpa-onnx / faster-whisper 实际推理、GPU 加速、正式安装器的全部交互仍需人工确认。
- Android release APK 仍需使用仓库外 release keystore 重签；debug APK 不可覆盖正式版。
- v0.5.0 的界面行为在合并后保持不变（默认中文 / LRC+TXT / GPU+Syt 勾选、USLT/SYLT 拆分、模型分级等）；本次 PR 另外改了“不覆盖已存在导出文件”的默认策略，需要覆盖时使用 CLI `--overwrite` 或删除/改名旧文件；GUI 的「重新导出」按上述语义覆盖本任务上次产物。
- 其余 P2/P3（进度通知全量复制、分块重复加载模型、Wayland 实机、模型下载、多引擎矩阵）仍待后续版本。

---

# EchoLRC v0.5.0 发布说明

发布日期：2026-12-22 · 许可：GPL-3.0-or-later

## 本轮更新（v0.5.0）

针对 Windows 端实际使用反馈的 10 类问题逐项修复，并同步到共享核心、CLI 与 Android 端代码：

1. **任务队列可用性**
   - 导入音频（文件 / 文件夹 / 拖拽 / 项目目录）后**自动开始识别**，无需再手动点「开始识别」。
   - 点击「开始识别」时会把所有 **Failed / Cancelled** 任务自动重新排队（此前失败后按钮被禁用，无法重试）；按钮文字变为「▶ 开始识别 / 重试失败」。
   - 「移除」可删除失败、完成或运行中的任务（运行中的任务会先请求取消当前识别）；选中任务后即可移除。
   - 修复 Windows 可执行文件没有图标的问题：windres 必须用 `-O coff` 生成 COFF 资源对象；CMake 现将资源对象复制到构建目录并以相对路径传给 MinGW 链接器（规避中文路径问题）。`EchoLRC.exe` 的 FileVersion/ProductVersion 现正确显示 **0.5.0** 与图标。
2. **导出格式说明与 USLT / SYLT 拆分**
   - 为 LRC / SRT / VTT / TXT 增加 tooltip 及一行格式说明：「LRC=带时间标签歌词（可导入继续校对）；SRT=视频字幕；VTT=网页字幕；TXT=纯文本歌词」。
   - 「MP3 内嵌歌词」拆成两个独立勾选项：**SYLT（带时间轴同步歌词，默认勾选）** 与 **USLT（无时间轴纯文本歌词，默认不勾选）**；CLI 新增 `--embed-uslt` / `--embed-sylt`（`--embed` 仍同时写入两者），配置新增 `embedUslt` / `embedSylt` 字段并兼容旧 `embedMp3`。
3. **默认语言**：识别语言默认改为 **zh（中文）**；旧配置（language=auto 或缺失）首次升级时迁移为 zh。
4. **默认选项与精简参数**：默认勾选 **GPU 加速 / 写入前备份 / LRC / TXT / SYLT**；移除对转文字无用的「降噪」与「响度归一化」界面选项（固定关闭）。旧配置首次升级时应用以上 v0.5.0 默认值（`defaultsRevision` 2）。
5. **对导入 MP3 内嵌歌词的支持与写入校验**
   - 歌词校对工具栏新增「**导入 MP3 歌词**」按钮：读取当前 MP3 的 ID3v2 标签并载入校对表格；优先 **SYLT**（带时间轴），无 SYLT 时回退 **USLT**（LRC 文本；若为无时间轴纯文本则按行平均分配时长）。
   - 核心 `writeMp3Lyrics()` 现在每次写入后都**回读校验**：SYLT 比对句数、每句开始毫秒与文本；USLT 比对整段歌词文本。任一不一致即重试，**最多重试 3 次**（总尝试 4 次）；仍失败返回带用户指定文案的错误：`往 <文件>.mp3 文件中导入歌词失败，原因：“<原因>”`。该逻辑同时覆盖桌面导出、CLI `embed`、Android 原生写入与 Android 任务完成/重新导出路径。
   - 写入 USLT 时只替换 description=`EchoLRC` 的旧 USLT，避免重复帧；未勾选的标签保持原状；失败重试不会重复备份。
6. **SpinBox 上下箭头与对齐**：去掉 Qt 不支持的 QSS 边框三角形 hack（它会渲染成小方块），恢复 Fusion 原生上下箭头；「整体偏移(秒)」标签、输入框与同排按钮统一 28px 高度并垂直居中。
7. **歌词校对性能**：进度刷新不再每次重建整张歌词表格（仅在任务状态/句数/时长/错误变化时加载）；修改一句只更新发生变化的单元格并阻止信号递归；选中行不再全表解析时间。大幅降低识别进行中与编辑时的卡顿。
8. **其他推理引擎模型选择修复**：模型下拉框现在**只列出与当前推理引擎兼容的模型**（按 engine family 过滤），切换引擎会自动选该引擎可用的默认模型（whisper→tiny，sherpa→SenseVoice/Paraformer，faster-whisper→base）。不再把 `ggml-tiny-q5_1.bin` 显示给 sherpa-onnx / faster-whisper 并在运行时才报错；没有兼容模型时给出明确的导入指引（sherpa 需 `model.onnx` 或 `model.int8.onnx` + `tokens.txt`；faster-whisper 需 `model.bin`）。GPU 仅 whisper.cpp 生效。
9. **模型分级（依据《模型.xlsx》）**：识别参数新增「**模型分级**」下拉：全部分级 / 轻量级 / 均衡主力 / 高精度 / 中文优化，与「推理引擎 → 本地模型」两级联动过滤。映射：whisper.cpp 与 faster-whisper 的 tiny/base=轻量级、small/medium=均衡主力、large-v3-turbo=高精度；sherpa-onnx 的 SenseVoiceSmall、Paraformer-zh=中文优化，Whisper ONNX=均衡主力。分级文案同步为「轻量级 / 均衡主力 / 高精度 / 中文优化」。
10. **跨端同步与版本 0.5.0**
   - Windows 桌面、CLI 与 Android 共享核心的 USLT/SYLT 拆分、回读校验与重试、新默认值全部生效；Android 同步：默认中文、默认 LRC+TXT 格式项、默认勾选 SYLT 并新增 USLT 独立复选框、加入音频后自动开始识别、失败/取消任务点击「开始识别」自动重试（`RecognizeService.retryFailed`）。
   - `kVersion`、CMake 工程版本、Windows 资源（app.rc / app.res）、NSIS `APP_VERSION`、Android `versionCode 6 / versionName 0.5.0`、Linux 打包脚本全部升至 **0.5.0**。

## 验证摘要（v0.5.0）

- **构建**：`tools\build-win-gui.cmd` 与 `tools\build-win-core.cmd` 通过（Qt 6.11.2 MinGW / MSVC）；核心单元测试全部通过；GUI 内嵌资源生效（`FileVersion=0.5.0`、`ProductVersion=0.5.0`、`FileDescription=EchoLRC offline audio transcription and lyric generation`）。
- **默认值（离屏、全新隔离配置）**：`language=zh`、`formats=1001`（LRC+TXT）、`embedSylt=1`、`embedUslt=0`、`gpu=1`、`backup=1`（由界面/配置核对），模型下拉不再显示不兼容的 ggml 模型。
- **模型分级过滤（离屏，带测试模型库）**：whisper.cpp 全部 5 个分级模型；`light` → base+tiny；`balanced` → small+medium；`high` → large-v3-turbo；`chinese` → 无匹配（提示）；sherpa-onnx → paraformer-zh/sense-voice（中文优化）+ whisper-base（均衡主力）；faster-whisper → base（轻量级）、small/medium（均衡主力）、large-v3-turbo（高精度）。
- **真实音频端到端（用户提供的桌面《金主3.mp3》截取的 12 秒片段）**：经 GUI 测试钩子把两段音频加入队列 → **自动开始**、依次完成 2/2（含演示任务共 3 done / 0 failed）；生成 `clipA/B.lrc`、`clipA/B.txt`、`clipA/B.mp3.bak`；`clipA.mp3` 内嵌标签 `USLT: 无 / SYLT: 有（1 句）`（默认只 SYLT）并回读校验成功。
- **内嵌读写（真实 MP3 样本）**：`embed`（USLT+SYLT）、`embed --embed-uslt`（仅 USLT）、`embed --embed-sylt`（仅 SYLT）均“写入并回读校验成功”；`inspect` 能读出对应标签。
- **失败重试路径**：损坏 MP3 任务失败后由 onStart（模拟点击「开始识别」）重新排队并可再次进入识别；按钮在 failed>0 时保持可用。
- **布局回归**：既有 6 面板 QDockWidget 停靠布局测试（默认/标签页/浮动/隐藏 + 重启恢复）仍通过。

## 已知限制与说明（如实）

- **真实鼠标拖拽/双击停靠**仍依赖 Qt 原生 QDockWidget 标题栏，离屏无法验证真实交互手感；需要 Windows 桌面人工确认。
- **Android 真机**：0.5.0 的 APK 将重新构建并覆盖安装；未在真机上完整点测新增 UI（自动开始/重试/USLT 复选框/内嵌回读）；`libecholrc_jni.so` 已用 NDK 重新构建以暴露 `writeMp3LyricsEx`。
- **Linux**：核心与 CLI 由同一套源码构建；Linux GUI 由 CI 重新构建；未在真实 Linux 桌面/Wayland 环境实测 v0.5.0。
- **sherpa-onnx / faster-whisper 需要各自格式的模型**：安装包只内置 whisper.cpp 的 tiny（ggml）。界面现在不会把该模型显示给这两个引擎；要使用它们，需要按《模型.xlsx》/`MODEL_DOWNLOADS.md` 导入对应模型（如 SenseVoiceSmall / Paraformer-zh ONNX 或 faster-whisper CTranslate2 目录）。本轮没有额外下载或内置这些大模型。
- 模型分级中「中文优化」只在 sherpa-onnx（SenseVoice/Paraformer）有匹配模型；whisper.cpp / faster-whisper 下选择该分级会提示无匹配（符合《模型.xlsx》）。
- Windows 静默安装自动化验证仍受本机非管理员环境限制；实际安装请在本机 UAC 确认。
- 旧配置迁移只发生一次（`defaultsRevision` < 2）；迁移后你仍可在界面中改回任意默认项。

## 亮点

EchoLRC 0.5.0 是**纯本地离线**的音频转文字 / 歌词 / 字幕工具，覆盖 Windows x64 桌面端、Linux CLI 包与 Android arm64-v8a 应用。

- **可停靠工作区**：项目目录、任务队列、识别参数、播放器、时间轴、歌词校对六个 QDockWidget 工具窗口，可拖动停靠、合并标签、浮动、隐藏与布局持久化。
- **项目目录树**：选择文件夹作为项目根，懒加载目录树，双击/右键把音频加入队列。
- **多引擎全本地推理**：whisper.cpp、sherpa-onnx、faster-whisper（嵌入式 Python + CTranslate2），按引擎/分级筛选模型。
- **多格式输入、导出**：MP3/WAV/FLAC/M4A；LRC/SRT/VTT/TXT；USLT/SYLT 独立开关，写入后回读校验与重试。
- **离线隐私**：无账号、无遥测、无广告、无联网代码。

## 下载（待发布资产）

| 平台 | 文件 |
|---|---|
| Windows x64 | `EchoLRC-0.5.0-win64-setup.exe` |
| Linux x64 GUI | `EchoLRC-0.5.0-linux-x64-gui` |
| Linux x64 deb/rpm | `echolrc_0.5.0_amd64.deb` / `echolrc-0.5.0-1.x86_64.rpm` |
| Linux ARM64 deb/rpm | `echolrc_0.5.0_arm64.deb` / `echolrc-0.5.0-1.aarch64.rpm` |
| Android arm64-v8a | `EchoLRC-0.5.0-arm64-v8a-release.apk` |
| 模型直链清单 | `MODEL_DOWNLOADS.md` |

校验值见 `dist/SHA256SUMS.txt`。

## 快速开始

```text
echolrc transcribe song.mp3 --language zh --formats lrc,txt --embed-sylt
echolrc embed song.mp3 song.lrc --embed-sylt
echolrc inspect song.mp3
```

## 第三方与许可

GPL-3.0-or-later（EchoLRC 本体），whisper.cpp/ggml (MIT), sherpa-onnx (Apache-2.0), ONNX Runtime (MIT), faster-whisper (MIT), CTranslate2 (MIT), PyAV (BSD-3-Clause), miniz (MIT), TagLib (MPL-2.0 / LGPL-2.1), utfcpp (Boost-1.0), nlohmann/json (MIT), Qt (LGPL-3.0/GPL-3.0), FFmpeg (Windows GPL build; Android LGPL-2.1+), AndroidX/Material (Apache-2.0)。模型权重的许可由各自上游仓库决定，详见 `THIRD_PARTY_NOTICES.md`。
