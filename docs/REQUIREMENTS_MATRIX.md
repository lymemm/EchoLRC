# 开发说明书需求对照

> v0.6.5.1：新增 Qwen3-ASR-0.6B 引擎（Windows 内置 Q8_0 / Android 内置 Q4_K_M，transcribe.cpp + Silero VAD 句级估算时间）并设为带 Qwen 构建的默认引擎；whisper 仍为可选。详见 RELEASE_NOTES v0.6.5.1。
>
> v0.5.1 更新备注：已合并 PR #1（暂停死锁、导出不覆盖/原子写、MP3 事务写、Android 取消/完成语义、长音频 PCM 分块等）；默认中文/LRC+TXT/SYLT/GPU、模型分级过滤、USLT/SYLT 拆分见 RELEASE_NOTES。下表中部分旧验证状态未逐条重写。

对应 `C:\Users\asus\Desktop\离线跨平台音频转文字&歌词生成软件_开发说明书.docx`。✅ 已实现；⚠️ 部分实现/预留；❌ 未实现。

## 1. 项目总述

| 要求 | 状态 | 实现位置 / 说明 |
|---|---|---|
| 100% 本地离线，无云接口/账号/埋点/远程控制/内容过滤 | ✅ | 全代码无网络调用；Android 无 INTERNET 权限（aapt 验证）；无任何过滤/审核逻辑 |
| 桌面 Windows x64、Linux x64/ARM64 | ✅/⚠️ | Windows GUI+CLI 实测；Linux x64/ARM64 CLI 交叉编译并打 deb/rpm；x86_64 deb 在真实 Debian 13 虚拟机安装并实测 doctor/单文件/批量/标签/转换/配置（ARM64 与 RPM 未在实机运行）；Linux GUI 源码就绪未实测 |
| Android arm64-v8a，手机/平板 | ⚠️ | APK 构建并通过静态校验（arm64-v8a，minSdk 26，targetSdk 36）；0.5.0 release APK 已在小米平板（25079RPDCC / Android 17）覆盖安装并冷启动；0.5.1 release APK 仅做 apksigner/aapt 静态校验（当时 adb 无设备）；交互与多引擎仍待人工确认；布局用 dp/weight/ScrollView 适配多尺寸 |
| 零联网默认无网络权限 | ✅ | AndroidManifest 无 INTERNET；C++/Java 无 socket/HTTP 代码 |
| ASR/模型/开关用户手动选择，无强制默认/后台更新 | ✅ | 引擎/模型/语言下拉框；无自动切换/更新；未选模型时开始前提示 |
| 核心算法库三端通用 | ✅ | 同一 `libasrcore`（Windows/Linux 静态库，Android 共享 .so）用于 CLI、GUI、JNI |
| 模型/配置/生成文件存本地 | ✅ | 配置 `%APPDATA%`/`~/.config`；Android 私有目录；无下载逻辑，支持手动导入 |

## 2. 功能规范

| 要求 | 状态 | 实现 |
|---|---|---|
| 输入 MP3/WAV/FLAC/M4A | ✅ | Windows/Linux FFmpeg；Android libffmpeg.so；仅收这 4 种（CLI batch/队列校验） |
| 预处理 16kHz 单声道 16bit PCM | ✅ | FFmpeg 参数与 libavformat 重采样输出严格一致 |
| TXT 原始文本 | ✅ | UTF-8 BOM，每句一行 |
| LRC 标准同步歌词 | ✅ | `[mm:ss.xx]`、元信息、`[offset:]` |
| SRT / VTT | ✅ | 毫秒时间码；VTT 转义 |
| MP3 ID3v2 USLT 无时间轴歌词 | ✅ | TagLib 2.1.1，完整 LRC 文本，description EchoLRC |
| MP3 ID3v2 SYLT 同步歌词（核心） | ✅ | AbsoluteMilliseconds + Lyrics，回读验证 |
| 单文件识别 | ✅ | CLI transcribe、GUI 添加文件、Android 单/多选 |
| 批量文件夹识别 | ✅ | CLI batch 递归、GUI 文件夹/拖放、Android 队列 |
| 时间轴可视化 | ✅ 桌面 | TimelineView 自绘字幕块、刻度、悬停/点击 |
| 手动校对 | ✅ | 桌面双击编辑起止/文本；Android 逐句编辑 |
| 时间偏移 | ✅ | CLI/GUI `--offset`/整体偏移；配置 offsetSeconds；任务 shiftTask |
| 分句合并/拆分 | ✅ | 合并下一句、时间中点拆分、按文本位置拆分；长句自动切分 |
| 本地模型自由导入/管理/切换 | ✅ | importModel/ModelStore 复制/去重/列表/切换；分级提示 |
| 多 ASR 引擎手动切换 | ⚠️ | whisper.cpp 内置完整；sherpa-onnx、faster-whisper 外部本地进程适配器协议与文档（未捆绑推理程序，未实测真实推理） |
| 识别预览/导出/覆盖或备份原文件 | ✅ | 桌面表格预览与导出；MP3 写前自动 `.bak`；`--no-backup` 可关闭；"覆盖原文件"仅指写标签（可选备份） |
| 可选人声分离 | ⚠️ | `separationCommand` 配置钩子（`{input}/{output}`）；未捆绑 Demucs/MDX/UVR |
| 可选降噪预处理 | ✅ | FFmpeg `afftdn=nf=-25`（`--denoise`/配置） |
| 可选响度归一化 | ✅ | FFmpeg `loudnorm`（`--normalize`/配置） |
| 任务队列管理 | ✅ | TaskQueue + GUI 列表 + Android 前台服务 |
| 进度实时回调 | ✅ | `ProgressFn(percent,message)`；whisper progress_callback；GUI 进度条；Android 通知/卡片 |
| 异常捕获 | ✅ | 返回码/错误字符串；队列捕获监听器异常与任务错误；Android 捕获 Throwable |
| 全平台统一配置本地存储 | ✅ | Config JSON `%APPDATA%`/`~/.config`；Android SharedPreferences 未用——Android 参数保存在 UI Spinner 并在运行中通过 `options` 传入；配置不跨平台同步（本地各自存储） |
| 模型分级提示、设备适配推荐 | ✅ | `classifyModel`、`recommendForDevice`、`tierLabel`、GUI/Android 文案 |
| 批量暂停/继续/清空 | ✅ | TaskQueue pause/resume/clear；GUI 按钮；Android 暂停/继续/取消/清除（当前运行句不被中断，暂停后不领取新任务） |

## 3. 技术架构

| 要求 | 状态 | 实现 |
|---|---|---|
| 核心底层 C/C++ libasrcore | ✅ | `src/core` C++17，静态库/Android 共享库 `libasrcore`；公共 C++ API |
| 桌面 UI Qt 一套 | ✅ Windows / ⚠️ Linux | `src/gui` Qt6 Widgets + Multimedia，未用平台专属 API；Linux 未实测编译 |
| Android Java + JNI 调用 C++ 核心 | ✅ | Java UI、`echolrc_jni.cpp`、`MediaBridge`（JNI FFmpeg 解码） |
| 构建工具 CMake 统一 | ✅ | 根 CMake 构建核心/服务/CLI/测试/GUI；JNI 子工程复用根 CMake |
| 固定分层：UI→应用服务→统一核心→本地资源 | ✅ | 见 ARCHITECTURE.md；TaskQueue 属服务层 |
| FFmpeg 预处理模块 | ✅ | 桌面 FFmpeg 进程；Android libavformat/libavcodec/libswresample 进程内解码 |
| 多引擎 ASR 统一调度接口 | ✅/⚠️ | `transcribeFile`/`transcribeStandardWav` + Engine 枚举 + listEngines；两个扩展引擎为外部协议 |
| 时间轴处理模块 | ✅ | timeline.cpp |
| TagLib 标签封装 | ✅ | TagLib 2.1.1 静态链接，USLT/SYLT 读写、其他元数据接口 |
| 引擎完全解耦 UI | ✅ | UI 只依赖 engine id 与统一结果；新增引擎不需改 UI |
| 三端核心统一 | ✅ | 同一份源码/CMake，不同编译目标 |
| 接口标准化 | ✅ | `TranscribeOptions` / `TranscribeResult` / `Segment`；回调统一 |
| 用户手动选择引擎、设备建议、无自动切换 | ✅ | 无自动切换；建议文案；不可用原因显示 |

## 4. 引擎与模型

| 要求 | 状态 | 说明 |
|---|---|---|
| whisper.cpp 默认通用引擎，全平台 | ✅ | 内置；MIT 源码内嵌；CPU 后端已实测 |
| 支持 Vulkan/CUDA 加速 | ✅/⚠️ | Windows 0.5.2 发布包启用 ggml Vulkan（`-DECHOLRC_WITH_VULKAN=ON`），本机 RTX 3060 实测 `using Vulkan0 backend`、GPU 显存有活动、相同样本比 CPU 快约 4–80×（冷/热缓存）；CUDA 未内置、其他平台/其他引擎未验证 |
| whisper.cpp 量化模型/自带时间戳 | ✅ | ggml Q5_1 等通用；`whisper_full_get_segment_t0/t1` 10ms，`token_timestamps=true` |
| sherpa-onnx（中文增强）全平台 | ⚠️ | 适配器协议+状态检测；示例脚本；未内置运行时/未实测 |
| faster-whisper/WhisperX 桌面 N 卡 | ⚠️ | 外部适配器（仅桌面，Android 标记不可用）；示例脚本；未实测 |
| 模型分级：tiny/base 轻量 | ✅ | classifyModel |
| small/medium 均衡 | ✅ | 同上 |
| large-v3-turbo 高精度桌面 | ✅ | 同上，mobileFriendly=false |
| SenseVoiceSmall/Paraformer 中文专属 | ✅ | 名称含 sensevoice/sense-voice/paraformer |
| 模型跟随引擎动态展示 | ⚠️ | GUI 显示模型目录全部模型；未按引擎过滤（提示分级，不强制）；Android 同 |
| 无网络下载逻辑 | ✅ | 无任何下载代码；离线自检 |
| 支持内置基础模型包 | ✅ | tiny Q5_1 在 resources 与 Android assets/安装包中 |
| 手动导入任意本地合规模型 | ✅ | importModel/ModelStore；复制重名保护 |
| 手机端不推荐 large | ✅ | 提示「不推荐移动端/易内存不足」；未强制屏蔽（说明书：自动屏蔽推荐，实际为提示） |

## 5. 模块技术规范

| 要求 | 状态 | 说明 |
|---|---|---|
| FFmpeg 全格式音频解码、统一 16k/mono/16bit | ✅ | 4 种目标格式支持（另 Android 支持 aac/ogg 等实际解码扩展）；输入扩展名白名单 4 种 |
| 响度归一化/降噪可选 | ✅ | loudnorm / afftdn |
| Demucs/MDX/UVR 本地人声分离可选 | ⚠️ | 命令模板钩子，无内置模型 |
| 解析字级/句级时间戳 | ⚠️ | 句级起止（句级边界到 10ms）；`token_timestamps=true` 提升时间戳精度但不暴露词级 UI/输出 |
| 自动生成 LRC/SRT/VTT/TXT | ✅ | 4 种全实现并实测 |
| 人工编辑：分行、整体偏移、单句微调、合并拆分 | ✅ | GUI/Android/服务层，全部实现 |
| 标签跨平台纯 C++，无 Python 依赖 | ✅ | TagLib 2.1.1 静态库 |
| ID3v2 标准 USLT/SYLT | ✅ | v4，UTF-8，AbsoluteMilliseconds |
| `transcribe(audioPath, modelPath, language, engine, progressCallback)` 唯一接口 | ✅ | `transcribeFile` 对应 C++ API；`TranscribeOptions` 替代了散参数；返回 `std::vector<Segment>` 在 `TranscribeResult.segments` |
| TextSegment{start,end,text} | ✅ | `struct Segment { double start,end; std::string text; }` |

## 6. 平台适配

| 要求 | 状态 | 说明 |
|---|---|---|
| Windows MSVC/MinGW、x64 | ✅ | MSVC 14.44 + MinGW 13.1 均构建成功 |
| N 卡 CUDA（faster-whisper） | ⚠️ | 外部适配器示例（device="auto"）；未测试 CUDA |
| whisper.cpp CPU/Vulkan | ✅ | CPU 实测（0.5.1 回退）；Windows 0.5.2 启用 Vulkan 并实测 RTX 3060 GPU 推理成功、日志/显存/耗时三项证据见 RELEASE_NOTES |
| Linux GCC+CMake，x64/ARM64 | ⚠️→✅ x64 / ⚠️ ARM64 | Zig 交叉构建 CLI；x86_64 版本在 Debian 13（GCC 实际运行，非在该机编译）实测安装与功能；ARM64 仅 ELF/包结构校验 |
| Linux 全引擎兼容 | ⚠️ | whisper.cpp 静态编译进 ELF；外部适配器为平台无关的 shell 调用（Linux `sh -c`）；未在 Linux 实测 |
| Android Java UI + JNI、arm64-v8a | ✅ | 构建通过、静态校验 |
| Android 前台 Service 常驻批量 | ✅ | RecognizeService + 通知；未在真机验证 |
| Android SAF 文件选择/私有目录模型 | ✅ | OpenMultipleDocuments/OpenDocument/OpenDocumentTree；ModelStore 私有目录 |
| Android 自动屏蔽 large 高精度模型推荐 | ⚠️ | 仅提示不推荐；模型仍可手动选择；未做自动禁用（符合"仅做适配提示，不强制"的安全解释） |

## 7. 分阶段计划

| 阶段 | 状态 | 备注 |
|---|---|---|
| 阶段 0 技术验证 | ✅ | CMake 跨平台环境、FFmpeg 标准化、whisper.cpp 真实识别、LRC 转换、TagLib 写入 MP3 均实测；合成语音集（SAPI 中英文）性能记录（约 0.8s 识别 4.85s 音频） |
| 阶段 1 CLI MVP | ✅ | 全部命令、批量、模型、进度、备份；Linux deb/rpm 打包 |
| 阶段 2 Qt 桌面正式版 | ✅ Windows | GUI 全部功能；时间轴可视化/校对面板；Windows 安装包；Linux 源码支持 |
| 阶段 3 Android | ✅ 构建 / ⚠️ 未设备实测 | JNI 库移植打包、前台服务、SAF、歌词编辑导出；APK 构建成功 |
| 阶段 4 高级功能 | ⚠️ 部分 | 人声分离钩子、whisper.cpp token 时间戳、prompt 热词、Vulkan 构建开关（Windows 0.5.2 已启用并实机验证）、模型管理；词级对齐/其他平台 GPU/ONNX Android 运行时未完成 |

## 8. 开源与合规

| 要求 | 状态 | 说明 |
|---|---|---|
| whisper.cpp MIT、TagLib MPL/LGPL、FFmpeg LGPL/GPL 声明、sherpa-onnx Apache/MIT | ✅ | `THIRD_PARTY_NOTICES.md`；源码内嵌/licenses；FFmpeg Windows 为 GPL 共享构建，Android 为 LGPL 2.1+ |
| 隐私：零联网、零上传、零外发日志 | ✅ | 代码无网络；仅本地 stderr 进度/诊断；Android 无 INTERNET |
| 无内容审查/敏感词 | ✅ | 无任何过滤 |
| 用户行为责任声明 | ✅ | LICENSE 第 15/16 条与 README「定位」 |
| 无远程风控/功能封禁 | ✅ | 无联网机制 |
| 开源许可 | GPL-3.0-or-later | 兼容 GPL FFmpeg；同时满足 MIT/MPL/LGPL 依赖 |

## 9. 已知风险与缓解

| 风险 | 缓解现状 |
|---|---|
| 歌曲识别准确率低 | 定位「AI 初稿+人工校对」；内置 tiny 仅作演示，建议导入 small/medium；提供 prompt/降噪/归一化 |
| 长音频时间戳漂移 | 5 分钟分块 + 每块 whisper.cpp 时间戳 + 统一偏移；**无重叠/全局校准上限**（未发现明显漂移，但未做长时压力测试） |
| 多播放器 SYLT 兼容差异 | 同时写 USLT+SYLT；实测 inspect 可读回；未在多种播放器（PotPlayer/foobar2000 等）人工检查显示 |
| Android 后台限制 | 前台服务+常驻通知；未在真机验证系统内存清理 |
| 安装包体积过大 | 模型独立外置可选装；Windows 安装包 94.6 MB 因捆绑 FFmpeg ~185 MB 原始/压缩；Linux 每包约 36 MB 含 30.7MB tiny 模型（作为独立组件可后续拆分） |
| 量化模型精度损耗 | 多档位模型分级；建议用户选择 |
| 未完成：Android 真机运行验证、ARM64 Linux/RPM 实机安装、Windows 安装器自动验证、Linux GUI | 在 README/PACKAGING 中如实列出，不掩盖；x86_64 deb 已在 Debian 虚拟机实测 |
