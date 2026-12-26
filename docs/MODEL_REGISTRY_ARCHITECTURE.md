# EchoLRC v0.6.6 Phase 1 — 模型管理审计与目标架构

> 状态：**Phase 1 已审查；Phase 2 已冻结；Phase 3 已实现 LocalModelFileStore / ObjectStore / SHA-256 / import-delete journal recovery / GC，并完成 fix1 生命周期锁/符号链接防护/Repository 不变量（见 IMPLEMENTATION_PLAN §13/§14）；运行时 0.6.6（未打 tag）**。基线 `main` `9bec5bd`，运行时 `kVersion = 0.6.5.3`（按审查要求尚未升版本）。Phase 1 审计时的“未实现”结论描述的是 `9bec5bd` 基线；本轮 Phase 2 已新增 `include/echolrc/model/`、`src/core/model/`、`third_party/sqlite/` 与 162-check 测试。Phase 4+（ModelLease/Resolver/UI）仍未实现，本文件相应部分为设计；Phase 3 实际实现范围见 IMPLEMENTATION_PLAN §13。
> 依据：《0.6.6详细开发方案》十六节 Phase 1、`docs/MODEL_MANIFEST.md`、`docs/DEVELOPMENT_ROADMAP.md` 与当前源码。
> 状态图例：**已实现 / 部分实现 / 未实现 / 仅文档声明 / 未经测试**。代码引用格式为 `路径:行号`，行号对应基线 `9bec5bd`。

## 0. 审计结论（先给答案）

| 方案中的问题 | 结论 | 实际证据 |
|---|---|---|
| 是否已有 ModelRegistry？ | **未实现** | 全仓库无 `IModelRegistry` / `model_registry` 实现；仅路线图文字（`docs/DEVELOPMENT_ROADMAP.md:50,121`）、Manifest 草案提及。 |
| 哪些类实际承担模型管理？ | 仅 legacy 扫描/分类：`ModelInfo`、`classifyModel`、`scanModels`、`importModel`、`importModelPack`、`scanModelLibraries`、`resolveModelPath`；Android 另有 `ModelStore` + `ModelFileTransaction` | `include/echolrc/echolrc.h:79-107`，`src/core/models.cpp:136-474`，`src/core/model_pack.cpp:101-287`，`android/.../ModelStore.java:23-387` |
| 是否已有数据库/迁移？ | **未实现**；全仓库无 SQLite 依赖或 schema | `CMakeLists.txt:106-142` 仅链接 whisper/taglib/threads；`android/app/build.gradle.kts:89-93` 无 SQLite；`git grep sqlite` 无源码命中 |
| 是否有多个模型状态来源？ | **有，均为派生状态，且互不一致** | 桌面：每次 `scanModelLibraries()` 从文件系统重建下拉框（`src/gui/mainwindow.cpp:1398-1438`）；CLI 自己按文件名找默认（`src/cli/main.cpp:136-157,382-404`）；Android：`ModelStore.list()` 每次 `listFiles()`（`ModelStore.java:340-371`），选中项只在 `MainActivity` 字段（`MainActivity.java:60,447-490`）；任务仅复制路径（`task_queue.h:29-40`、`task_queue.cpp:453-480`）。 |
| 是否有 ModelDescriptor / ModelInstance 分离？ | **未实现** | 只有 `ModelInfo { path, fileName, family, tier, note, bytes, mobileFriendly }`（`echolrc.h:79-87`）；无 instanceId、sha256、status、enabled、时间戳。 |
| 是否有 ModelCapabilities / TimestampCapability？ | **未实现**（仅方案文档） | `echolrc.h` 无相关枚举/结构；引擎描述是 `EngineInfo.description` 的硬编码文本（`models.cpp:67-134`）。 |
| 是否有 ModelValidator / ModelFileStore / ModelResolver / ModelLease？ | **未实现**；只有可复用零件 | Android `ModelFileTransaction`（`.../ModelFileTransaction.java:38-173`）与 `.verified` 侧车缓存（`ModelStore.java:110-176`）只覆盖 Android 内置模型的复制/缓存；C++ 没有 sha256 校验、租约或 resolver。 |
| 现有模型→引擎关系是否强耦合？ | **是**；靠文件系统扫描 + 文件名/扩展名/父子目录名 + 固定 `Engine` 枚举 | `models.cpp:136-259`、`models.cpp:41-65`、`gui/mainwindow.cpp:1407`（`m.family != eng`）、`transcriber.cpp:180-287`（四路 if/else 硬编码）。 |
| Manifest 是否进入 C++ 核心？ | **未实现** | 仅 `scripts/check_builtin_manifest.py`、`prepare_release_models.py`、Java `ModelStore.manifestModel()` 读取（`ModelStore.java:82-94`）；C++ 没有 JSON Manifest 解析器；Manifest 字段只有 `role/fileName/assetPath/sourcePath/sizeBytes/minSizeBytes/sha256/tracked`（`model-manifest/builtin-model.json:22-`），无 `version/name/format/modelType/architecture/languages/capabilities/engine`。 |
| 旧 `.verified` 缓存能否复用？ | **部分可复用** | 格式/读取/原子替换在 `ModelStore.java:110-176`；是 Java 私有实现且只用于内置模型。C++ 尚未实现，不能直接说“已验证”通用模型。 |

**一句话判断：v0.6.6 开始前，EchoLRC 只有“模型文件扫描器 + 文件名分类 + 引擎分派 + 若干复制/缓存工具”，不是模型管理体系。目标不是包装现有 `scanModels`，而是让 core ModelRegistry 成为模型身份/生命周期/校验/解析的唯一入口，并让现有 ASR 通过兼容 Resolver 继续工作。**

---

## 1. 现有模型管理调用链（逐函数追踪）

### 1.1 C++ 地表 / 公共数据

| 层 | 对象/函数 | 实际职责 | 状态 |
|---|---|---|---|
| 公共数据 | `echolrc.h:63-73`：`enum class Engine { WhisperCpp, SherpaOnnx, FasterWhisper, Qwen3Asr }`、`EngineInfo { id,name,description,available,desktopOnly,unavailableReason }` | 引擎仅 4 个硬编码枚举值；无模型类型/能力/架构声明 | **已实现（legacy）** |
| 公共数据 | `echolrc.h:79-87`：`struct ModelInfo { path,fileName,family,tier,note,bytes,mobileFriendly }` | 一个“扫描条目”，不是 descriptor/instance；没有 id/sha256/status/enabled | **部分实现，语义不等价于 ModelDescriptor/Instance** |
| 公共接口 | `echolrc.h:89-107`：`classifyModel/scanModels/importModel/importModelPack/scanModelLibraries/resolveModelPath` | 扫描、路径解析、导入、分级；无注册/注销/lease/validator | **legacy 已实现；目标接口未实现** |
| 公共数据 | `echolrc.h:117-142`：`Config { engine, language, modelDir, ... }` | 只保存 `engine` 和 `modelDir`；**没有 modelId/modelPath/defaultModelInstanceId**；`saveConfig` 也就写不出模型选择 | **现实现（有缺口）** |

### 1.2 扫描、分类、推荐流程（桌面/CLI/Android 共享部分）

```text
调用方（CLI cmdModels / GUI rebuildModelCombo / TaskQueue / transcribe）
  → scanModelLibraries(extraDir)
      [model_pack.cpp:263-287]
      → addDir(extraDir) → addDir(defaultUserModelsDir()) → addDir(defaultBundledModelsDir())
      → scanModels(dir) [models.cpp:277-326]
          → DFS 最多 4 层；目录包含 model.bin/tokens.txt/base-encoder*.onnx → classifyModel(dir)
          → 文件后缀 .bin/.onnx/.gguf（排除 tokenizer/tokens/tokens.txt）→ classifyModel(file)
      → 按完整 path 去重（同名不同目录都保留），返回 vector<ModelInfo>
  → classifyModel(path) [models.cpp:136-259]
      → 目录命名/内容：model.bin → faster-whisper；tokens.txt/base-encoder.onnx → sherpa-onnx
      → 文件名：silero → vad；qwen3-asr → qwen3-asr；*.onnx → sherpa-onnx；
                large/medium/small/base/tiny → whisper.cpp；最后 *.gguf 也归为 whisper.cpp（:249-252）
      → 仅 stat 文件大小（:142），不读 GGUF/ONNX 元数据、不算 SHA-256、不检查完整性/可加载性
```

关键后果：

- `*.gguf` 未知架构会被归为 `family="whisper.cpp"`（`models.cpp:249-252`），但真实 GGUF 可能不可加载；这直接违反“未知 GGUF 不能一律视为可推理”。
- 目录型模型（`sherpa-onnx` / `faster-whisper`）是路径型扫描；没有多文件 manifest、逐文件哈希或统一 identity（`models.cpp:150-196,291-294`）。
- `scanModelLibraries` 只按 path 去重（`model_pack.cpp:280-285`），不按内容/描述/实例 id 去重；同一文件通过不同路径可见两次。
- `listEngines()`（`models.cpp:67-134`）：`whisper.cpp`/`sherpa-onnx` 永远 `available=true`；Qwen 由编译宏决定；faster-whisper 看环境变量或内置 Python 文件存在。引擎“可用”只是硬编码/探测结果，不来自 Registry 或 EngineDescriptor。

### 1.3 导入链

#### C++ `importModel`（桌面 CLI/GUI 共用）

`src/core/models.cpp:357-412` `planModelImport`：仅按目录里是否有 `model.bin`、`tokens.txt` 或 `*-encoder.onnx` 等启发式判断是否把“选中的单个文件”升级为整个目录；无格式安全检查。`models.cpp:416-474`：

1. `fs::exists(src)` → `fs::create_directories(modelsDir)`；
2. 文件直接 `fs::copy_file(src,dst)`（`:461-466`），目录递归 `fs::copy`；
3. 同名文件不覆盖：自动改名 `stem-1.ext`；同名目录若关键文件同名同大小就幂等返回（`:436-458`）；
4. **不写 `.part`、不 fsync、不算 SHA-256、不校验目标、不比对 manifest、无 journal/回滚**；
5. 成功仅返回 `classifyModel(dst)`（`:472`）。若复制中断可能留半截最终文件（尤其大文件），下一次扫描仍会把它当模型列出。

`importModelPack`（`src/core/model_pack.cpp:175-261`）：miniz 流式解压、校验 zip CRC，单文件写 `<target>.part` 后 `fs::rename`（`:225-253`）；但整个 ZIP **没有事务边界**：多文件时前面的文件已落盘、后面失败不回滚；未校验 manifest size/SHA；不备份既有目标（`fs::rename` 在 Windows 遇到已存在目标会失败或依赖平台行为）；仍按后缀/命名由 `classifyModel` 判断。Android `importModelPack` 另有 SAF 路径（`MainActivity.java:519` 起），不属于 C++ 导入。

#### Android `MainActivity` 导入/内置模型

- 启动时后台线程 `ModelStore.ensureBuiltinModel()` → 复制/校验内置 Qwen Q4 + Silero VAD（`MainActivity.java:329-332`；`ModelStore.java:253-267`）。
- 文件选择 `modelPicker`（`MainActivity.java:97-180`）：ZIP → `importModelPack`；`ggml-*` → `importSafFiles`；ONNX/Sherpa 文件 → 复制到 `sherpa/<name>` 目录；`preferredModelName` 只在内存设置（`MainActivity.java:60,116,170,466`）。
- `importSafFiles`（`MainActivity.java:182-214`）从 `ContentResolver.openInputStream` 流式写 `.part`；若 `dest.exists()` 直接 `dest.delete()`，再 `part.renameTo(dest)`（`:208-209`）；无备份回滚、无 fsync、无 SHA-256/Manifest 校验、无重复内容检测。
- `ModelStore.importFrom`（`ModelStore.java:374-386`）直接 `FileOutputStream(dest)` 覆写，异常返回 `null`，可能截断旧模型。
- `ModelStore.list/collect`（`ModelStore.java:340-371`）每次从目录重建；`ModelEntry`（`:271-338`）用 Java 再写一份文件名/扩展名分类逻辑，与 C++ `classifyModel` 不一致（如 `.gguf` 未知/多文件、VAD 的过滤条件只在 Java 端 :364；桌面端依赖 C++）。
- **没有** `deleteModel` / `removeModel` / 重新验证 / 设为默认的 Java 或 C++ 实现；只有任务删除（`MainActivity.java:294`，`TaskAdapter.java:19`），与模型删除无关。

### 1.4 默认模型选择与持久化链

| 平台 | 选择逻辑 | 持久化 | 证据 |
|---|---|---|---|
| CLI | `runSingle`: `engine = a.engine.empty() ? config.engine : ...`；未给 `--model` 时按引擎走 `defaultQwenModelInDir`、`defaultModelInDir`、`"sense-voice"`、`"base"`；先 bundled 再 user | 只有 config `engine/modelDir`；每个进程重新按文件扫描挑默认 | `src/cli/main.cpp:382-404`、`:136-157`、`Config` `echolrc.h:117-142` |
| Qt GUI | `rebuildModelCombo` 每次调用重新 `scanModelLibraries(defaultBundledModelsDir())`；`m.family != eng` 过滤；按文件名含 tiny/sense/base/q8_0 等启发式选默认（`:1417-1423`）；`selectedModelCompatible` 只看 `classifyModel(p).family == engineId(selectedEngine())`（`:1442-1445`） | `saveCurrentConfig` 只保存 engine/language/threads/...，**不保存 model combo 的当前路径**（`:1525-1547`）；重启后重新启发式选中 | `src/gui/mainwindow.cpp:1365-1388,1398-1462,1525-1547` |
| Android | `loadModels`: `ModelStore.list()` → 过滤 faster-whisper → spinner 标签；`preferredModelName`（仅内存）→ base/faster、sense-voice/sherpa、builtin Asr 名称、tiny 的顺序（`:447-485`）；`selectedModelPath` 返回当前 spinner 的绝对路径；`syncOptions` 把 engine/modelPath 拷给 `RecognizeService.TaskOptions`（`:487-516`） | 不存 SharedPreferences 的模型选择；只有内存 `preferredModelName`；应用重启重新从 list 顺序挑 | `MainActivity.java:60,447-516`；`Prefs.java` 无模型选择键（grep 结果仅本地化字符串） |
| TaskQueue | `options_.modelPath` 在一个 `TaskItem` 领取时复制为 `local`/`TranscribeOptions`（`task_queue.cpp:439-480`）；`workerLoop` 单线程顺序（`:611-631`）；无模型 lease/refcount | 任务只复制路径 | `src/service/task_queue.h:19-61,130-139`；`src/service/task_queue.cpp:611-654` |

结论：目前没有“选中的默认模型”可持久化状态；三个入口各自推导默认，且文件名/顺序不同。任何 Resolver 接入前，必须先把默认模型选择变成 Registry 的持久偏好（见 DATABASE.md `model_preferences`）。

### 1.5 识别时的模型—引擎绑定

`src/core/transcriber.cpp:170-287` `transcribePrepared`：

```text
parseEngine(options.engine)                // models.cpp:41-55：字符串→固定 enum
  WhisperCpp → 检查 options.modelPath 存在（transcriber.cpp:190-195），
               runWhisperPcm(..., options.modelPath, ...) → whisper_init_from_file_with_params (transcriber.cpp:405)
  Qwen3Asr   → runQwen3Asr(wav, options.modelPath, ...)   (transcriber.cpp:256-267)
  SherpaOnnx → runSherpaEngine(... )                       (transcriber.cpp:268-277)
  else       → runExternalEngine(... )                     (transcriber.cpp:278-286)
```

- 只对 Whisper 分支做 `fs::exists` 预检（`:192-195`）；Qwen/Sherpa 把 modelPath 交给各自引擎检查；校验来自引擎加载失败，而不是统一 Validator。
- 引擎绑定完全来自 `options.engine` + 调用方给的 modelPath；`parseEngine` 只看字符串前缀/别名，不认识模型格式、架构或所需运行时（`models.cpp:41-55`）。
- `runQwen3Asr` 实际需要同目录 Silero VAD（`echolrc.h:200-203`；`qwen3_asr.cpp`），但 `ModelInfo` 没有依赖关系字段；在 UI 提示里仅文字说明（`mainwindow.cpp:1431-1432`）。
- Android：`RecognizeService.TaskOptions` 持有 `modelPath`（`RecognizeService.java:51`），`RecognizeService` 传给 JNI（`:558`）；`echolrc_jni.cpp:44-68,105-118` 只按传入路径/引擎调用 `transcribeStandardWav`；**没有 JNI 模型查询/导入/状态 API**。
- 没有 EngineRegistry / Resolver / 固定实例快照：如果运行中文件被替换/删除（Android 导入路径会 `dest.delete()`），正在执行的任务会看到文件变化；没有 lease 阻止。

### 1.6 Android 文件事务与验证缓存（可直接复用的现有能力）

| 能力 | 位置 | 复用判断 |
|---|---|---|
| 流式安装 `.part` + `FileDescriptor.sync()`（不忽略失败）+ size/SHA-256 校验 + `.bak` 备份 + rename + 失败回滚 + 明确失败原因 | `ModelFileTransaction.java:114-182`（`install`） | **保留并适配**：作为 Android `IModelFileStore` 的底层事务原语；当前只面向单个 `dest` 的覆盖安装，无数据库 journal、无对多目录流式输入支持。 |
| 启动恢复 `recoverBackup`：dest 无效/缺失且 .bak 有效才恢复；dest 有效清 stale `.bak` | `ModelFileTransaction.java:73-107` | **保留并适配**：与 `model_operations` 崩溃恢复结合，不能重写一套。 |
| 验证缓存 `ELRC-VERIFY-1|sha|size|mtime|digest`、`.verified.tmp` fsync + 原子 move | `ModelStore.java:110-176` | **可抽象复用**：给通用 Validator 用；但方案要求跨平台，不应只留 Java 内私有实现。缓存只保护“未变化的正常私有目录文件”，不是绝对防篡改（同 size+mtime 的刻意替换可能命中；方案文档已允许此性能折中，需要在 UI/文档说明）。 |
| 故障注入测试（18 checks）：write interrupted、bad part SHA、backup crash、before-swap failure、recovery failure retry、after-swap crash、damaged rollback | `tests/android/ModelFileTransactionTest.java`；CI `.github/workflows/build.yml:186-188` | **保留**；新 `ModelFileStore` 适配后必须继续通过；还要增加 DB/journal/recovery 场景。 |
| 危险缺口 | `ModelStore.importFrom:374-386`、`MainActivity.importSafFiles:182-214` | 不走现有事务；迁移时统一替换为 `IModelFileStore` + journal。 |
| C++ 轻量事务工具 | `src/core/file_transaction.h:22-77`（`ScratchDirectory`、`publishFile`） | 可用于导出/文本；**不含 fsync、哈希、备份和持久化日志**，不可直接冒充模型事务。 |

### 1.7 Manifest、打包、CI 与现有测试

- `model-manifest/builtin-model.json:1-21`：schemaVersion 1；`releaseSources` 记录 Android/Windows 归档带 SHA-256（供 tag CI 恢复）；`models` 每条是 `{id,platform,role,fileName,assetPath,sourcePath,sizeBytes,minSizeBytes,sha256,tracked}`（`:23-` 起）。**只有 6 条**：Android/Windows 各 asr Qwen、vad Silero、fallback tiny；无 Alignment/其他 ASR，无 engine/capability/modelType/architecture/version。
- 读取/校验脚本：`scripts/check_builtin_manifest.py:30-...`（--require-all/--apk/--portable-dir）；`scripts/prepare_release_models.py:173-...`（按 `releaseSources` 恢复）。原生 C++ 不读 Manifest；Android 仅 `ModelStore.manifestModel()`（`:82-94`）读取 fileName/assetPath/size/sha 用于内置复制；桌面设置/引擎选择不会读 Manifest。
- CMake：`CMakeLists.txt:75-93` `ASRCORE_SOURCES` 包含 `models.cpp/model_pack.cpp`，链接 whisper/taglib/Threads（`:106-142`）；**无 SQLite、无 JSON Schema、无模型校验库**。Android Gradle：`android/app/build.gradle.kts:67-71` 合并 `model-manifest` 为 assets；依赖列表 `:89-93` 无 SQLite/Room。
- CI（`.github/workflows/build.yml`）：tag 时恢复模型（Linux `:24-29`、Windows `:115-120`、Android `:219-222`）；`--require-all`、`--portable-dir`、`--apk` 校验（`:31-38,141-155,242-245`）；Android JVM 文件事务测试（`:186-188`）。这些只验证**内置模型文件**，不验证 Registry。

#### 现有测试覆盖（`tests/unit_tests.cpp`）

- `testModels()`（`:180-270`）：`classifyModel` 的 tier/family 分类、`parseEngine`、`listEngines` 数量、`loadConfig/saveConfig` 往返、`importModel` 正常复制 + 同名自动改名 + 不存在路径失败、`scanModels` 计数。**没有** sha256/内容损坏/未知 GGUF/未知模型不可推理、Manifest 驱动、schema 迁移、enable/disable/delete、lease、并发、数据库异常、C++ zip pack 校验/回滚测试。
- `tests/android/ModelFileTransactionTest.java`：覆盖内置复制事务 18 项，但**不涉及** SQLite/数据库提交失败/导入/删除模型并发/数据库记录与文件不一致。
- 其他 `testQueuePauseAndResume`、`testTimeline*` 等与本模块无关。

---

## 2. 当前代码问题清单（按严重度，含证据）

| ID | 问题 | 级别 | 代码证据 | 影响 / 状态 |
|---|---|---|---|---|
| MR-A01 | 无模型身份/实例/生命周期持久化；扫描结果就是全部模型状态 | P0 | `ModelInfo` `echolrc.h:79-87`；`scanModelLibraries` `model_pack.cpp:263-287`；GUI 每次重建 `mainwindow.cpp:1398`；Android `ModelStore.list:340-371` | 无法可靠回答“同一模型哪个实例、是否校验、是否禁用、是否缺失”；**未实现** |
| MR-A02 | 类型/能力靠文件名后缀 heuristics；未知 `.gguf` 被归 whisper.cpp | P0 | `models.cpp:136-259`，尤其 `:249-252`；Android `ModelEntry` `ModelStore.java:279-328` 另写一套 | 错误模型可能进入推理；无法按语言/时间戳/任务能力匹配；**部分实现仅 legacy** |
| MR-A03 | 无 SHA-256/格式校验的统一 Validator；C++ 导入直接复制 | P0 | `models.cpp:461-470`；`model_pack.cpp:225-253`；`echolrc.h:79-87` 无 sha；只有 Android `ModelStore` 检查内置模型（`ModelStore.java:166-176,214-247`） | 损坏/同尺寸篡改/错架构可能被当成可用；导入中断留半截；**未实现（通用）** |
| MR-A04 | 导入/替换非事务：桌面普通导入直接 copy；Android SAF 导入先删旧 dest；无 DB journal/备份 | P0 | `models.cpp:461-470`；`MainActivity.java:208-209`；`ModelStore.importFrom:374-386`；可复用 `ModelFileTransaction` 未覆盖这些路径 | 导入失败/崩溃可能丢旧模型或留下孤儿文件；**部分实现（仅内置复制）** |
| MR-A05 | 无删除/禁用/启用的模型生命周期 API 和 UI；无使用中保护 | P0 | 全仓库无 `deleteModel`/`unregister`；`TaskQueue` 只锁 task 状态 `task_queue.cpp:611-654`；Android `RecognizeService` 仅持 `TaskOptions.modelPath` | 模型无法安全卸载/替换；未来并发删除会破坏正在进行的任务；**未实现** |
| MR-A06 | 选择模型不持久化、各端默认策略不一致 | P1 | `Config` 无模型字段 `echolrc.h:117-142`；CLI `main.cpp:382-404`；GUI `rebuildModelCombo:1417-1423` 未在 `saveCurrentConfig:1525-1547` 保存；Android `preferredModelName` 只在内存 `MainActivity.java:60,447-485` | 重启后行为不可预测、用户不能真正“设为默认”；**未实现统一 Resolver/偏好** |
| MR-A07 | 模型与引擎仅字符串/枚举 + family 相等判断；无 engine descriptor/runtime 兼容检查 | P1 | `models.cpp:41-55,67-134`；`mainwindow.cpp:1407,1442-1445`；`transcriber.cpp:180-287` | 无法判断 Qwen+VAD 依赖、引擎版本、平台/运行时是否兼容；**未实现**，现有 if/else 必须保留作 adapter |
| MR-A08 | Manifest 只覆盖内置 6 条且 C++ 不可读；字段不含 format/modelType/capabilities/version/engine；同一 manifest 只供 Python/Java | P1 | `builtin-model.json:1-21` + models；`ModelStore.java:82-94`；无 C++ parser | 官方模型进入 Registry 困难；`role`/扩展名不足以描述能力；**部分实现** |
| MR-A09 | 无 SQLite/Schema/Migration；无迁移失败恢复 | P0 | CMake/Gradle 无 SQLite；无 migration 代码 | 无法持久化/升级；需要 Phase 2 新基础设施；**未实现** |
| MR-A10 | Android Java 与 C++ 分类/发现状态重复且将来可能分叉 | P1 | `ModelStore.java:279-328,340-371` vs `models.cpp:136-326`；Android `ModelStore.list` 在 UI/Service 各取一份；无 JNI registry API `echolrc_jni.cpp:44-118` | 两套 `ModelEntry/ModelInfo` 可能给不同 engine/tier；**部分实现/需收敛为单一 authority** |
| MR-A11 | 无验证缓存通用实现；仅 Android `.verified` 覆盖内置复制，且缓存依赖 size+mtime | P1 | `ModelStore.java:110-176`；C++ no cache | 每次校验 C++ 大模型会昂贵；需抽象成 Validator cache；安全边界需说明；**部分实现** |
| MR-A12 | 测试缺口：无 registry/repository/migration/validator/resolver/lease/崩溃/并发测试 | P0（测试门禁） | `tests/unit_tests.cpp:180-270`；`tests/android/ModelFileTransactionTest.java` 仅事务；CI 只跑这些 | 无法验收“真实状态管理”；**未实现** |
| MR-A13 | 无引用计数/lease；TaskQueue 单 worker 只是巧合，Android/未来并发无模型保护 | P1 | `task_queue.h:131-139` `mutex_` + `worker_`；`task_queue.cpp:611` 单循环；模型操作直接读写文件 | 删除/替换/验证与推理竞态；**未实现** |
| MR-A14 | 多文件目录模型（sherpa/faster）仍依赖 legacy 扫描；v0.6.6 单文件范围需保留兼容，不能强行纳入 object store | P1 | `models.cpp:150-196,291-294,381-404`；`model_pack.cpp:122-157` | 迁移若只做单文件会回归现有 sherpa/faster；必须 legacy adapter 保留；**部分实现（legacy）** |

### 现有功能分类总结

- **已实现（可保留/复用）**：`ClassifyModel` 等 legacy 扫描兜底；`parseEngine`/`listEngines` 的引擎 id 兼容；`importModel/pack` 的路径安全/同名不覆盖惯例；Android `ModelFileTransaction` 事务；Android `.verified` 缓存思路；Manifest `releaseSources` 和 CI gate；TaskQueue 单线程任务执行/取消语义。
- **部分实现**：Manifest（仅内置 role/sha，无 capabilities）；校验（仅 Android内置 size/sha）；导入（有 .part 但不完整）；UI（有列表/导入，无详情/删除/设置默认）；测试（基础分类/导入/文件事务，无 Registry）。
- **未实现**：ModelDescriptor/Instance/Capabilities/Status、SQLite Repository+Migration、通用 Validator、IModelFileStore、ModelRegistry、ModelLifecycle/Lease、EngineRegistry、ModelResolver、模型管理页面、模型删除/默认设置。
- **仅文档声明**：`docs/DEVELOPMENT_ROADMAP.md:50,121`、`docs/MODEL_MANIFEST.md:3` 的目标方案；不能当作现状。
- **未经测试**：任何尚未实现的上述领域对象；现有 Android 内置校验缓存也只在 JVM 文件事务/单测中有间接验证，没有真实 Android 设备生命周期/进程杀死测试。

---

## 3. 新旧模块映射表（目标文件与现有资产）

| 目标模块（方案目录） | 现在对应内容 | 处置 |
|---|---|---|
| `include/echolrc/model/model_descriptor.h`（或 `include/echolrc/model_registry/...`） | 无；只有 `ModelInfo` `echolrc.h:79-87` | **新增**；`ModelInfo` 保留为 legacy/output view；新增 `ModelDescriptor` 不替换旧结构一次性破坏调用方 |
| `model_instance.h` / `model_status.h` / `model_capabilities.h` | 无 | **新增**；枚举/值对象单独头，不塞进 `echolrc.h` |
| `model_validator` | Android `ModelStore.isIntactVerified/hash` `ModelStore.java:110-176`；`ModelFileTransaction.matches` java | **提取为 C++ Validator**；Java 适配复用算法/缓存格式 |
| `model_file_store` / Windows/Linux/Android adapter | C++ `file_transaction.h:22-77`（ScratchDirectory/publishFile）；Android `ModelFileTransaction.java:73-107,114-182`；`ModelStore.ensureBuiltinFile` `:214-249` | **新增接口 + 平台适配**；Android 复用 transaction；桌面复用临时目录+原子 rename，补 fsync/hash/journal |
| SQLite repository / migrations | 无 | **新增**；vendored SQLite/C API 或系统 lib（决策见 DATABASE.md） |
| `model_registry` | 无；`scanModelLibraries` `model_pack.cpp:263-287` 取代其查询 | **新增**；legacy scan 降为 `LegacyModelScanner` / migration fallback，不再被 UI 直接作为权威 |
| `model_lifecycle` / `ModelLease` | 无；`TaskQueue` 状态锁不是模型 lease | **新增**；在 `TaskQueue::processTaskById`（`task_queue.cpp:439-480`）和 Android `RecognizeService` 取用模型处接入；先定义锁序，再实现 |
| `model_resolver` / `engine_registry` | `parseEngine/listEngines` `models.cpp:41-134`；CLI defaults `main.cpp:136-157,382-404`；GUI `rebuildModelCombo` `mainwindow.cpp:1398-1462`；Android `loadModels` `MainActivity.java:447-485` | **新增**；现有启发式只做 legacy adapter，不再直接决定可用性 |
| `model_importer` / inspectors | `importModel` `models.cpp:416-474`；`importModelPack` `model_pack.cpp:175-261`；`MainActivity.importSafFiles:182-214`；`ModelStore.importFrom:374-386` | **新增 Orchestrator**；旧函数保留兼容并通过新 store/journal 重写路径逐步替换 |
| UI 模型管理页面 | 桌面 `onImportModel:1953`、`onImportModelFolder:2024`、无删除/详情；Android `MainActivity` model spinner/import | **新增** Qt 页面 + Android Activity/Fragment；禁止直接 scan 文件系统作为状态源 |
| Manifest v2 reader | Python `check_builtin_manifest.py`/`prepare_release_models.py`；Java `ModelStore.manifestModel:82-94` | **新增 C++ Manifest loader**；schemaVersion 1 兼容读取，v2 增加 name/version/modelType/format/architecture/languages/capabilities/engine/runtime；旧字段继续保留 |
| Tests | `tests/unit_tests.cpp:180-270`、`tests/android/...` | 新增 `tests/model_registry_*`（见 IMPLEMENTATION_PLAN）；旧 test 保留回归 |

### 必须保留的现有行为/边界

1. 现有引擎调用路径（Whisper/Qwen/Sherpa/faster）的 `run*` 和 `TranscribeOptions` 不能重写；Resolver/Registry 只是前置选择与租约，不替代推理实现（方案十四红线）。
2. Android `ModelFileTransaction` 的 `.part/.bak/fsync/SHA/恢复` 与现有 18 项 JVM 故障测试必须保留；只能在其上做 `IModelFileStore` 适配。
3. 内置模型 Manifest / `releaseSources` / tag CI 的 `--require-all`、`--portable-dir`、`--apk` 门禁不能取消（v0.6.5.2–0.6.5.3 已证明有效）。
4. 多文件目录模型（sherpa-onnx、faster-whisper）在 v0.6.6 仍要可用；本期只把 **单文件模型**纳入新 object store/Registry，目录模型留在 legacy read-through adapter（标 legacy/unmanaged），不能强行只做新模型导致旧模型消失。
5. 离线原则：不下载模型、不新增联网；`source` 只保存来源字符串/元数据；`source` 不可包含凭据。

---

## 4. 目标架构（分层与职责）

```text
┌──────────────────────────────────────────────────────────────────────────┐
│ Presentation Layer                                                      │
│ Qt: Model Management page / CLI: echolrc models import / Android UI     │
│ 只调用 Application Service；不直接扫描目录、不猜 family、不拼路径        │
└───────────────────────────────┬──────────────────────────────────────────┘
                                │ list/get/import/remove/enable/setDefault
┌───────────────────────────────▼──────────────────────────────────────────┐
│ Model Application Service (C++ core, cross-platform)                   │
│ ModelManagementService / ModelImporter / ModelResolver application     │
│ - 组合 Registry + Validator + FileStore + EngineRegistry；唯一写入口   │
└───────┬───────────────────┬─────────────────────┬───────────────────────┘
        │                   │                     │
┌───────▼────────┐  ┌───────▼─────────┐  ┌────────▼──────────────────┐
│ Model Domain   │  │ Model Infra     │  │ Engine Domain             │
│ ModelDescriptor│  │ IModelRepository│  │ EngineDescriptor          │
│ ModelInstance  │  │ └ SQLiteRepo    │  │ IEngineRegistry           │
│ ModelIntegrity │  │ IModelFileStore │  │ (legacy adapters:        │
│ ModelCapability│  │ ├ Desktop FS    │  │  whisper.cpp/qwen3-asr/   │
│ ModelLifecycle │  │ └ Android/JNI   │  │  sherpa/faster)           │
│ ModelLease     │  │ ModelValidator  │  │                           │
│ ModelResolver  │  │ ModelImporter   │  │ ModelRequest → Resolved   │
└────────────────┘  │ Manifest v2     │  └───────────────────────────┘
                    └─────────────────┘
Filesystem: models/{registry/registry.db, objects/sha256/ab/<sha>, staging, quarantine, backups}
            + read-only bundled models (legacy bundled path / official manifest)
```

### 4.1 职责边界（方案明确要求的 6 个部分）

| 模块 | 唯一职责 | 不负责 |
|---|---|---|
| `ModelRegistry` | 模型身份注册/查询/注销；把 Application Service 的已验证请求写入 Repository；协调 Lifecycle 状态转换 | 不推理、不下载、不直接复制文件、不猜扩展名 |
| `ModelValidator` | 对给定文件做格式/大小/SHA-256/能力可接入性校验；维护验证缓存；返回 typed error | 不写 Registry 状态（由 Lifecycle/Service 写）、不推理 |
| `ModelLifecycle` | 校验状态机、`enabled`/`default`、lease 计数与删除前置条件 | 不读 UI 状态、不直接锁整个系统 |
| `ModelResolver` | 根据 `ModelRequest` 查 Registry+EngineRegistry，返回 `ResolvedModel`/`ResolvedCapability` 或明确错误 | 不扫描文件名、不编辑模型/文件 |
| `IModelFileStore` | 单文件对象/目录的导入、删除、存在、解析、校验；staging/commit/rollback；复用平台事务 | 不决定模型类型/能力、不改 DB 业务状态（写 journal 协调由 Service/Repository 负责） |
| `IModelRepository`（SQLite） | 事务持久化 descriptor/instance/engine compatibility/meta/operations/preferences；schema migration | 不存模型二进制；不复制/读取大模型内容 |
| `IModelFormatInspector`（Phase 5 才完整） | 读 GGUF/ONNX/Whisper/Safetensors 元数据，产出 ModelInspection；**识别格式 ≠ 可推理** | 不决定是否 READY；必须再经 EngineAdapter 兼容查询 |

### 4.2 领域对象（Phase 2 已实现的命名/字段以此为准）

> **Phase 2 设计修订（审查后）**：`ModelIntegrityStatus` 与用户偏好 `enabled` 彻底分离；`DISABLED` 不再是完整性状态。`IMPORTING`/`DELETING` 等操作过程只在 `model_operations`/Lifecycle 协调层出现，不进入 `model_instances.integrity`。实际头文件：`include/echolrc/model/model_descriptor.h`、`model_capabilities.h`、`model_instance.h`、`model_error.h`。

```cpp
enum class ModelType { Asr, Vad, Alignment, Diarization, Punctuation, Unknown };
enum class ModelFormat { Unknown, Gguf, Onnx, WhisperGgml, Safetensors, Ct2Directory };
enum class TimestampCapability { None, Segment, Word, Token };

enum class ModelIntegrityStatus { Verifying, Ready, Corrupted, Incompatible, Missing, Error };
// 可用性判定： isModelUsableForInference(integrity, enabled) == (integrity==Ready && enabled)
// READY + enabled=false = 已校验但用户禁用；CORRUPTED/MISSING/INCOMPATIBLE + enabled=true = 保留用户启用偏好但不可推理。
// 不再有 DISABLED 枚举，不允许 READY+enabled=0 与 DISABLED+enabled=0 两个重叠状态。

struct ModelDescriptor {
    std::string id, name, version;
    ModelFormat format = ModelFormat::Unknown; ModelType modelType = ModelType::Unknown;
    std::string architecture; std::vector<std::string> languages;
    ModelCapabilities capabilities; std::uint64_t sizeBytes = 0; std::string sha256;
    std::string source = "user"; std::string description;
};
struct ModelCapabilities {
    bool supportsTranscription = false, supportsTranslation = false;
    TimestampCapability timestampCapability = TimestampCapability::None;
    bool supportsStreaming = false, supportsSpeakerDiarization = false;
    bool supportsLongAudioNative = false; // 应用层 chunk 后的长音频不是 native 能力
};
struct ModelInstance {
    std::string instanceId, modelId, localPath;
    std::uint64_t actualSizeBytes = 0; std::string actualSha256;
    ModelIntegrityStatus integrity = ModelIntegrityStatus::Verifying;
    bool enabled = false;
    std::int64_t importedAt = 0, lastVerifiedAt = 0;
    ModelOrigin origin = ModelOrigin::Imported; // Bundled / Imported / Legacy
    std::string errorMessage;
};
```

**关键语义（已进入 Phase 2 代码/测试）：**

- `ModelDescriptor` 是静态身份/声明；`ModelInstance` 是本地文件实例。`ModelInfo` 仅保留为 legacy 输出，不再是内部模型。
- `ModelCapabilities` 只描述静态声明；`ModelCapabilities` 的语言列表不重复保存——语言以 `ModelDescriptor.languages` 为唯一值。运行时组合结果用 `ResolvedCapability`（provider/modelInstanceId/nativeCapability），不能写回本结构。
- 模型能力不允许由文件名推断；未经过适配测试的能力一律 false/NONE（Qwen3-ASR `timestampCapability=None`、`supportsTranscription=true`、`supportsLongAudioNative=false`）。
- **expected SHA 与 actual SHA**：`ModelDescriptor.sha256` 是预期/内容摘要（官方模型来自 Manifest，用户模型可先空，导入后由真实计算写入）；`ModelInstance.actualSha256` 是本地文件真实摘要。只有 `integrity=READY` 且 `actualSizeBytes>0` 且 actualSha256 合法 64-hex 才允许；未知 expected 不能当成已验证。完整规则见 `MODEL_REGISTRY_DATABASE.md` §5。
- `enabled` 仅用户偏好，与完整性正交。只有 `integrity==Ready && enabled==true` 能进入推理；`Corrupted/Missing/Incompatible/Error/Verifying` 即使 enabled=true 也不可用。`origin` 为 `bundled/imported/legacy`（`ModelOrigin` 枚举）。
- 不存在 `NOT_INSTALLED` instance 行；未安装只是 descriptor 查询结果。

### 4.3 `IModelRegistry` 目标接口与统一 `Result<T>`

```cpp
template <class T> struct Result { bool ok; T value; ModelError error; };
enum class ModelErrorCode {
  NOT_FOUND, ALREADY_EXISTS, INVALID_METADATA, FILE_NOT_FOUND, SIZE_MISMATCH,
  HASH_MISMATCH, UNSUPPORTED_FORMAT, INCOMPATIBLE_RUNTIME, FILE_OPERATION_FAILED,
  MODEL_IN_USE, DATABASE_ERROR, PERMISSION_DENIED, CANCELLED, INVALID_STATE
};
class IModelRegistry {
 public:
  virtual Result<ModelInstance> registerModel(const ModelDescriptor&, const ModelInstance&) = 0;
  virtual Result<void> unregisterModel(const std::string& instanceId) = 0;
  virtual Result<ModelInstance> getModel(const std::string& instanceId) const = 0;
  virtual Result<std::vector<ModelInstance>> listModels(const ModelQuery&) const = 0;
  virtual Result<void> updateIntegrity(const std::string& instanceId, ModelIntegrityStatus) = 0;
  virtual Result<ModelLease> acquire(const std::string& instanceId) = 0;  // Phase 4
};
```

错误处理统一用 `Result<T>`/`ModelErrorCode`，禁止混用 nullptr/false/空串/异常/错误码。C++ API 不抛业务异常；底层 `std::filesystem`/SQLite 错误映射到 typed error。UI 能区分 `SIZE_MISMATCH`（可能下载不完整）与 `UNSUPPORTED_FORMAT`（不能加载）等。

### 4.4 `ModelResolver` 与能力组合

```cpp
struct ModelRequest { ModelType type; std::string language; std::string task;
                      TimestampCapability timestampRequirement;
                      std::optional<std::string> preferredModelId, preferredEngineId; };
struct ResolvedCapability { TimestampCapability timestampLevel; std::string provider;
                            std::string modelInstanceId; bool nativeCapability; };
struct ResolvedModel { std::string instanceId; std::string engineId; ModelLease lease;
                       ResolvedCapability effectiveTimestamp; };
```

匹配顺序（全部通过才会返回）：`status==READY` → `enabled==true` → type 符合 → language 支持 → engine 已注册且平台/运行时 available → architecture/format 兼容 → 当前运行环境 → timestamp capability 要求。返回失败要具体：例如“Qwen 支持日语识别但不具备 Token 时间戳，请配置兼容的 Alignment 模型”。v0.6.6 只做最小 Resolver：现有四种引擎的兼容表 + 既有 `EngineInfo.available` 接入；Alignment 组合能力接口先定义，未实现 Alignment 实际模型时返回 `INCOMPATIBLE_RUNTIME`/明确原因，不得伪造 Token 能力。

### 4.4.1 未来 `TranscriptionPlan`（只设计，不在 Phase 2 实现）

`ModelResolver` 后续应返回任务执行计划而非单个 ASR：
```cpp
struct TranscriptionPlan {
    ResolvedModel asr; std::optional<ResolvedModel> vad;
    std::optional<ResolvedModel> alignment;
    TimestampCapability outputTimestampLevel = TimestampCapability::None;
};
```
例如歌词任务可组合 VAD → ASR → 文本 → Forced Alignment → Token 时间轴；长音频任务为 VAD/ChunkScheduler → ASR → Chunk 合并 → 时间轴。`outputTimestampLevel` 与 `ResolvedCapability.provider/nativeCapability` 必须保留来源，不能把 Alignment 输出冒充 ASR 原生或把 VAD 估算塞为 Token。v0.6.6 Phase 2 不实现 Alignment/Resolver，此计划仅供后续阶段评审。

### 4.5 并发、lease 与删除/替换规则

- `ModelRegistry` 内部：全局 `shared_mutex` 保护元数据索引；每个 `instanceId` 独立 mutex/future 让**不同模型导入可并发、同一实例操作互斥**；绝不能用一把全局锁包住文件 I/O/哈希/数据库事务。
- `ModelLease`：RAII move-only token，构造时原子 `activeLeases++`，析构时 `--` 并通知等待删除者；copy 禁止。`TaskQueue::processTaskById`（`task_queue.cpp:439-480`）和 Android `RecognizeService` 必须持有 lease 跨整个 engine 加载/推理/结果返回；租约结束后允许切换/卸载。
- 删除：`MODEL_IN_USE` 时拒绝（UI 文案“该模型正在被任务使用，请等待任务结束后再删除”）；删除期间先将 DB 状态置 `DELETING`，对象文件原子移到 `quarantine/`，DB 删除成功后最终清理；失败保留记录/backup，不提前删 DB；启动 Recovery 收敛。详见 `MODEL_REGISTRY_MIGRATION.md`。
- 新版本安装（同 model id 新 sha）：**绝不覆盖旧实例**；新建 instance 走 import → 验证 READY → 修改 preference/default → 旧实例仅在没有 lease 时删除；旧文件放 backups 直到确认。
- 验证时文件不可变：一旦 READY 的 object 是内容寻址且 rename 后只读语义；验证与推理可并行（同一不可变文件）；导入写 staging 与现有 object 不同路径，不互相替换。

### 4.5.1 ObjectStore / 引用安全回收（审查后补充）

- 物理对象与模型实例分离：object 以 `sha256` 为身份，`localPath=objects/sha256/<ab>/<full>`；多个 descriptor/instance 可共享同一 object（同 sha 只存一份）。
- **唯一管理者**：`IModelObjectStore`（Phase 3 实现；接口 `add/reference/retain/release/collect` 或 `lockAndGc`）是对 object 生命周期有写权限的唯一组件；`IModelFileStore` 单实例操作委托给它。不能由 UI/Registry 各处直接 remove 对象。
- 删除实例 ≠ 删除物理文件：只移除 DB instance；物理对象引用数 = `COUNT(model_instances WHERE origin='imported' AND local_path=<objectKey>)`（content-addressed path 是 object 身份）。
- 零引用回收条件：refcount==0 **且** 不存在引用该 object_sha256/local_path 的未完成 `model_operations`（import/delete/recovery）且没有正在进行的 validation/GC 操作；在 ObjectStore 内部 single-flight/lock 下复检 refcount 后才移入 quarantine，随后才可 purge。数据库记录/事务提交失败不得破坏仍被引用的对象。
- GC 流程：`mark(lost candidates)` → 锁 object → 复查 DB 引用与 op journal（含 staging/backup/quarantine 路径）→ atomic rename 到 quarantine 并记录 tombstone/op → 延迟 purge；purge 失败只保留 quarantine 文件，不删任何仍有效实例。
- object GC 不需要新表（复用六表：instances 提供引用、model_operations 提供在途保护、payload_paths 提供 staging）。Phase 2 仅 schema 保留 `model_operations.object_sha256` 字段供这个规则使用；实现/GC 在 Phase 3，不在本阶段。

### 4.6 EngineRegistry（目标最小接口）

`EngineDescriptor { engineId, displayName, engineVersion, supportedFormats, supportedArchitectures, supportedModelTypes, runtimeRequirements, available, unavailableReason }`；`IEngineRegistry` 只负责注册/查询/枚举。现有 `listEngines()` 的 `EngineInfo` 保留兼容，但内部改由 engine adapter 描述；`parseEngine` 继续做 legacy id alias；旧四引擎引擎实现（`transcriber.cpp:180-287`）不重写。模型→引擎兼容表落库（`model_engine_compatibility`），Resolver 只在该表 + 运行时 availability 都通过时返回。

### 4.7 Manifest v2（目标结构，Phase 5 才实现）

在 `builtin-model.json` schemaVersion 1 基础上建议增量兼容 v2（读取端同时接受 1 和 2）：
- 每条 official model：`id,name,version,modelType,format,architecture,languages,capabilities,sizeBytes,sha256,source,description,engine`，保留现有 `platform,role,fileName,assetPath,sourcePath,minSizeBytes,tracked` 供安装/CI 使用；`releaseSources` 保留。
- `capabilities` 声明必须经真实模型/引擎测试才可为 true；`supportsLongAudio` 区分 `native` 与 `applicationChunked`（字段明确，不用一个模糊 bool）。
- C++ `ManifestSource` 解析后写 `ModelDescriptor`；Android `ModelStore` 只保留官方 asset/bundled 恢复职责，不再维护自己的模型能力表。没有 v2 之前，Phase 5 的 inspector 也可为 user model 生成 descriptor；未知架构 -> `INCOMPATIBLE` 或 `UNKNOWN`（Resolver 不选）。

### 4.8 目标目录（按现有仓库风格，不一次性移动）

```text
include/echolrc/model/               # new public value types (descriptor/instance/capabilities/status/error)
include/echolrc/model/registry.h     # IModelRegistry / ModelLifecycle / ModelLease
include/echolrc/model/validator.h    # IModelValidator / VerificationCache
include/echolrc/model/file_store.h   # IModelFileStore
include/echolrc/model/repository.h   # IModelRepository
include/echolrc/model/engine_registry.h
include/echolrc/model/resolver.h
src/core/model/                      # pure domain implementation
src/core/model_store/                # sqlite_repository.cpp / migrations / importer / recovery
src/platform/windows/model_file_store.cpp
src/platform/linux/model_file_store.cpp
src/platform/android/model_file_store.cpp   # JNI adapter to ModelFileTransaction; only later phase
tests/model_registry/                # unit + integration + migration tests
```

不强制一次创建全部文件；每个新接口必须在同一 Phase 有实现和调用方，否则不建空抽象（方案红线）。

### 4.9 跨平台统一边界

| 模块 | Windows | Linux | Android | 说明 |
|---|---|---|---|---|
| ModelRegistry / Descriptor / Validator / Resolver / Lifecycle | C++ core | C++ core | C++ core via JNI future | 单一业务逻辑/单一写者 |
| Repository | SQLite C API | SQLite C API | SQLite C API in app-private dir | 需要引入/ vendored SQLite（见 DATABASE） |
| FileStore | C++ filesystem adapter (`ScratchDirectory`/`publishFile`) | C++ filesystem adapter | 复用 Java `ModelFileTransaction` via JNI/平台 adapter | 保留 Android 原有事务实现，先适配不重写 |
| 内置模型复制 | tag 构建恢复 +安装包 models | Linux 包/默认目录 | `ModelStore.ensureBuiltinModel` assets → files/models | 迁移 seed 时统一登记为 official instance，但不复制 bundled 大模型到 objects（避免双倍 1.5GB） |
| UI | Qt Model Management | Qt Model Management | Android Activity/Adapter | 同一 info architecture，读 Registry 查询，不直接 scan |

**Android 权威源决策**：目标是由 C++ core 的 SQLite Repository 成为唯一元数据权威；Android 不维护第二份持久模型列表。过渡期可保留 `ModelStore` 作为 `IModelFileStore` 适配器（负责 assets 复制、SAF 流式读、平台路径），其 `list()` 只作为未迁移 legacy 读路径；一旦 Registry DB 启用，UI 列表、默认选择、Resolve 全部走 JNI `listModels/resolve`，Java 不再写第二套状态。`ModelStore.ensureBuiltinModel` 的 copy/verify 状态迁移为 official descriptor 的 instance 记录；失败只写 operation journal/error，不另造 Java 模型状态。

### 4.10 目标架构验收（本 Phase 只完成文档，不假装已实现）

- 上述对象/职责/接口是 Phase 2+ 的**设计约定**；基线代码里**没有**这些实现，不能引用本文件当作已实现证据。
- Phase 1 的审计交付通过后停止；任何代码改造必须从 Phase 2 开始并经过代码审查。
- 进入 Phase 4/6 前必须回答的开放决策（列入实现计划）：SQLite 采用 vendored amalgamation 还是系统依赖（推荐 vendored 以跨平台/Android 一致）；Android Registry 是否由 C++ JNI 全权写 DB（推荐，单写者）还是 Java Repository（不推荐，避免两份实现）；内置 bundled 模型是否保持原只读路径作为 official instance（推荐，避免 1.5GB 副本）；目录型 legacy models 的 read-through 窗口何时关闭（v0.6.6 不关闭）。
