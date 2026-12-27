# EchoLRC v0.6.6 Phase 1 — ModelRegistry 分阶段开发任务与测试计划

> 状态：**Phase 1 已审查；Phase 2 已冻结；Phase 3（ModelFileStore / ObjectStore / SHA-256 / journal recovery / GC）已实现并完成 fix1/fix2/fix3 安全修订；Phase 4+ 未开始。** 基线 `9bec5bd` / 运行时 `kVersion=0.6.6`（Android versionCode 18，尚未打 tag）（按审查要求本阶段不升版本、不打包）。
> 依据《0.6.6详细开发方案》十二/十三/十五/十六节。配套：`MODEL_REGISTRY_ARCHITECTURE.md`、`MODEL_REGISTRY_DATABASE.md`、`MODEL_REGISTRY_MIGRATION.md`。

## 1. Phase 1 交付物对照（10/10）

| 方案十六节要求 | 交付位置 | 状态 |
|---|---|---|
| 1. 当前架构调用链 | `MODEL_REGISTRY_ARCHITECTURE.md` §1（C++ 地表/扫描/导入/配置、CLI、GUI、Android、JNI、Manifest/CI/测试调用链） | ✅ 审计完成，附行号 |
| 2. 当前代码问题清单 | `MODEL_REGISTRY_ARCHITECTURE.md` §2（MR-A01…MR-A14，按严重度、证据、状态） | ✅ |
| 3. 新旧模块映射表 | `MODEL_REGISTRY_ARCHITECTURE.md` §3 | ✅ |
| 4. 目标架构图 | `MODEL_REGISTRY_ARCHITECTURE.md` §4 ASCII 分层图 + 职责边界 | ✅ |
| 5. 数据库设计 | `MODEL_REGISTRY_DATABASE.md` §2–§6（layout、完整 schema v1 DDL、Repository/事务、缓存/迁移） | ✅ |
| 6. 状态机 | `MODEL_REGISTRY_ARCHITECTURE.md` §4.2/4.5 + `MODEL_REGISTRY_MIGRATION.md` §3（import/delete/recovery） | ✅ |
| 7. 文件迁移方案 | `MODEL_REGISTRY_MIGRATION.md` §2–§6（legacy→object store、Android 事务衔接、回滚） | ✅ |
| 8. 测试方案 | 本文件 §4 + `MODEL_REGISTRY_MIGRATION.md` §7（单元/集成/跨平台/故障注入/CI 门禁） | ✅ |
| 9. 分阶段开发任务 | 本文件 §2（Phase 2–7，可逐阶段估算与验收） | ✅ |
| 10. 预计修改的文件清单 | 本文件 §6（新增/修改/保留不改） | ✅ |

同时逐项回答方案第二阶段“必须回答的问题”：

| 问题 | 答案（详见 ARCHITECTURE §0–§2） |
|---|---|
| 1. 是否已有模型注册中心？ | **没有**；仅有 legacy 文件扫描/分类与 Android 内置复制工具。 |
| 2. 哪些类承担模型管理职责？ | `ModelInfo/classifyModel/scanModels/importModel/importModelPack/scanModelLibraries/resolveModelPath`（C++）；`ModelStore/ModelFileTransaction/ModelEntry`（Android）；`Engine/EngineInfo/parseEngine/listEngines`（引擎硬编码）。 |
| 3. 是否存在多套模型状态？ | **是**：桌面/CLI/Android 各自每次从文件系统重建列表，默认选择各不相同；无持久权威状态。 |
| 4. 哪些可直接复用？ | Android `ModelFileTransaction` 事务、`.verified` 缓存格式、Manifest `releaseSources`/CI gate、旧扫描/分类仅作 legacy fallback。 |
| 5. 哪些需抽象？ | 模型扫描/分类→Validator/Inspector；导入/复制→FileStore+Importer+journal；默认选择→Resolver+preferences；引擎 available/兼容→EngineRegistry；UI→ModelManagementService。 |
| 6. 哪些必须保留？ | 四引擎推理实现与 `TranscribeOptions/Result`；旧 Config/`--engine/--model`；Android 文件事务与测试；bundled/tag 模型门禁；目录型 legacy 可用性。 |
| 7. 是否与 Engine 强耦合？ | **是**：`Engine` 固定枚举 + `family` 字符串相等 + `transcribePrepared` 四路 if/else + 各 CLI/GUI/Android 的硬编码文件名默认。 |
| 8. 如何不破坏现有 ASR 迁移？ | 先加并行 core 层 + legacy adapter/fallback，不修改推理体；单一权威逐步切换（见 §2/§5 与 MIGRATION §6）。 |

## 2. 分阶段任务（Phase 2–7，各阶段完成后停下审查）

> 每一阶段都需：代码 + 对应测试 + CI 验证 + 更新本文件状态；不得以接口/空实现充数。任何阶段失败/未完成不进入下一阶段。

### Phase 2 — 领域模型与 SQLite Repository（已实现；审查后修订状态模型）

**目标**：可靠的 Domain value objects + SQLite schema/migration/repository；不接 UI/推理。

已完成：
- [x] 2.1 领域头：`include/echolrc/model/model_error.h`（`ModelErrorCode`/`ModelError`/`Result<T>`）、`model_capabilities.h`、`model_descriptor.h`、`model_instance.h`；实现 `src/core/model/model_domain.cpp`（无 I/O 校验、枚举/字符串）。
- [x] **设计修订**：`ModelIntegrityStatus { Verifying,Ready,Corrupted,Incompatible,Missing,Error }`；`enabled` 独立；`isModelUsableForInference()` 唯一资格判定 = Ready && enabled。删除旧 `DISABLED` 状态；操作状态在 `model_operations`/Lifecycle，不在 instance integrity。
- [x] 2.2 **vendored SQLite 3.55.0 amalgamation**：`third_party/sqlite/{sqlite3.c,h,sqlite3ext.h}`；加入 `ASRCORE_SOURCES`，include `${ECHOLRC_THIRD_PARTY}/sqlite`；CMake 定义 `SQLITE_THREADSAFE=1`、`SQLITE_DEFAULT_FOREIGN_KEYS=1`、`SQLITE_OMIT_LOAD_EXTENSION=1`、`SQLITE_OMIT_DEPRECATED=1`、`SQLITE_DQS=0`、`SQLITE_USE_URI=0`。三平台同一份源码。
- [x] 2.3 `SqliteModelRepository`：`src/core/model/sqlite_model_repository.cpp`，`SqliteModelRepository::open` 真实文件 DB（UTF-8 路径），PRAGMA `foreign_keys=ON`/`journal_mode=WAL`/`synchronous=FULL`/`busy_timeout=5000`；六表 CRUD（descriptors/instances/engine compatibility/meta/operations/preferences）、`integrityCheck`、`backupTo`/`restoreFromBackup`（SQLite backup API + integrity_check）。错误统一 `Result<T>`。
- [x] 2.4 migration runner：`include/echolrc/model/sqlite_migrations.h` + `src/core/model/sqlite_migrations.cpp`；`SqliteMigration{version,sql}`，逐版本独立 `BEGIN IMMEDIATE`，执行 SQL+integrity/foreign_key_check+`PRAGMA user_version`，异常 ROLLBACK；列表连续从 1 开始；DB 版本高于 supported 返回 `INCOMPATIBLE_RUNTIME`。v1 含六表、索引、operations terminal trigger。
- [x] 2.5 Repository 单元/集成测试 `tests/model_registry/model_registry_tests.cpp`：256 checks（domain validation、真实文件迁移创建/失败回滚/幂等/版本过新拒绝、CRUD、enabled/integrity 正交、FK RESTRICT / SET NULL、terminal op 不可改、重试新 op、backup/restore、坏备份不污染 live DB、关闭后重开持久化）。
- [x] 2.6 真实临时文件 SQLite 数据库（`test-tmp-registry-*/registry...db`）；**未用 :memory: 替代**；关闭/重开数据持久化测试；实际表完整性检查。
- [x] 2.7 CMake 新目标 `echolrc-model-registry-tests` + `add_test(echolrc_model_registry)`；`ASRCORE_SOURCES` 新源/SQLite。Android NDK/JNI 构建接入同源（`android/app/src/main/jni/CMakeLists.txt` 会 add_subdirectory 根项目，`ASRCORE_SOURCES` 自动包含）。
- [x] 2.8 本地构建证据：MinGW/Vulkan+Qwen 全目标构建成功；`echolrc-model-registry-tests` 256 checks passed；`ctest` 3/3 passed（echolrc_unit / echolrc_model_registry / echolrc_cli_smoke）；NDK r27 arm64-v8a `libasrcore.so`/`libecholrc_jni.so` 构建成功；CI 三平台待提交后核验。

本阶段明确**未做**：ModelFileStore 文件搬迁/导入、ModelLease、ModelResolver、EngineRegistry、ModelRegistry UI、现有 ASR 改造、旧模型扫描删除、旧存储位置改变。审查指出的设计修订已同步到 ARCHITECTURE/DATABASE/MIGRATION 文档。

**验收**：见 §3 Phase 2。**不实现**：FileStore、Lease、UI、Inspector。

### Phase 3 — 统一 ModelFileStore（核心已实现，实际范围见 §13；以下原计划保留）

- [ ] 3.1 `include/echolrc/model/file_store.h`：`importFile/removeFile/exists/resolve/verify`（或与方案对应的 typed result 版本）；单文件 object store；安全路径/目录创建；`importFile` 接收 source path + descriptor；不依赖 Registry 状态。
- [ ] 3.2 桌面 adapter：`src/platform/windows/model_file_store.cpp`、`src/platform/linux/model_file_store.cpp`：staging 分块 hash、flush/fsync（Win `FlushFileBuffers`/Linux fsync）、原子 rename/no-replace、同 SHA 去重、`quarantine/backups`；复用 `file_transaction.h` 的 staging/publish 思路，补足缺的能力。
- [ ] 3.3 Android adapter：保留 `ModelFileTransaction`；新增 `ModelStoreAdapter.java`/JNI 将事务包装为 `IModelFileStore`；不重写已验证行为。旧 `importSafFiles/importFrom` 暂未接入的，必须标 TODO+阶段号但**Phase 3 不允许留下可继续覆盖旧模型的导入路径**：要么替换为适配器调用，要么在 UI 暂时禁用该路径并明确提示，不能默默保留危险写。
- [ ] 3.4 `ModelValidator`：流式 SHA-256、size、格式头检查（GGUF magic/版本、ONNX protobuf header 最低限度、ggML magic）；缓存 `ELRC-VERIFY-1` 跨平台实现；缓存过期/失效/强制重验规则；可取消、真实字节进度回调（供 UI 后台线程）。
- [ ] 3.5 `model_operations` journal + `ModelRecovery`：实现 MIGRATION §3 的状态机/恢复表；测试每个阶段崩溃/失败。
- [ ] 3.6 三平台 FileStore 测试进入 CI；故障注入测试覆盖导入/删除 → 本阶段必须进三平台 CI 而非只写测试文件。

**验收**：数据库不会记录/暴露未完成文件；失败不覆盖旧有效对象；Android 原 18 项事务测试继续过。

### Phase 4 — ModelRegistry / ModelLifecycle / Lease / Recovery

- [ ] 4.1 `IModelRegistry` 实装（基于 Repository）：register/get/list/unregister/updateStatus；`ModelQuery`（type/status/enabled/origin/engine/capability/language/text）。
- [ ] 4.2 `ModelLifecycle`：状态机表 + 允许转换校验（见 ARCHITECTURE §4.2/4.5）；错误 `INVALID_STATE`；状态与 error_message/updated_at 同事务；启动状态恢复（`ModelRecovery` + 一致性扫描）。
- [ ] 4.3 `ModelLease`：RAII move-only、原子 refcount、条件变量；lease 不跨进程（若将来多进程另加文件锁，v0.6.6 先单进程）。
- [ ] 4.4 `delete`：activeLeases>0 → `MODEL_IN_USE`；两步 quarantine → DB 删除；失败保留 DB record；重试恢复。
- [ ] 4.5 并发：per-instance 锁 + registry shared_mutex；不同模型导入可并行；同实例互斥；查询/导入/删除并发测试。
- [ ] 4.6 接入旧 TaskQueue（小范围）：`processTaskById` 取 lease，RAII 到函数退出释放；覆盖成功/失败/取消/暂停/导出异常全部路径（不能泄漏 lease）。暂不改变模型选择逻辑。
- [ ] 4.7 启动一致性扫描（轻量）：exists/size/cache → status READY/CORRUPTED/MISSING；不每次全量 hash；缓存缺失时按 Validator 规则（后台）。

**验收**：非法状态转换/使用中删除全部被拒并有 typed error；`ModelRegistry` 是唯一元数据写入入口；旧 ASR 仍可运行。

### Phase 5 — Import / Inspectors / Manifest v2

- [ ] 5.1 `ModelFormatInspector` 接口 + `GGUFInspector`（读 magic/version/metadata/tensor count/architecture，不加载推理）、`ONNXInspector`（protobuf 头部/IR/ops 最低限度）、`WhisperModelInspector`（ggml magic/超参数/语言标记）、`SafetensorsInspector`（头 JSON/张量名/偏移）；未知格式明确拒绝或 `UNKNOWN/INCOMPATIBLE`。
- [ ] 5.2 `ModelImporter`：source stream（path/Android SAF）→ staging → descriptor via inspector/official manifest → sha → Registry/operations；重复检测（同 sha/同 descriptor）；未知架构注册 `INCOMPATIBLE` 不可推理；绝不因扩展名就 READY。
- [ ] 5.3 Manifest v2 reader（C++）+ 兼容 schemaVersion 1；official seed 自动注册（内置+Release）；保留 `releaseSources` 校验；Manifest 能力字段真实填写（Qwen 无 token 时间、VAD 不做 ASR、小模型能力须实测）。
- [ ] 5.4 旧 `importModel/importModelPack` 改由 importer 委托；旧目录型模型保留 legacy adapter；Android SAF 导入接入新 store（`ContentResolver` 流式，不转 file path）。
- [ ] 5.5 Phase 5 测试：见 §4.3；导入故障注入每个 stage 进入 CI。

**验收**：官方与用户 single-file 模型进入同一 Registry；未知模型绝不 READY/可推理；重复导入去重/不覆盖旧实例。

### Phase 6 — EngineRegistry / Resolver / UI 三平台接入

- [ ] 6.1 `EngineDescriptor/IEngineRegistry`；把 `listEngines` 的 legacy 信息迁入 adapter 描述（不改引擎实现）；engine compatibility seed（Qwen + Silero 依赖、Whisper/vulkan、sherpa、faster-whisper desktop only）。
- [ ] 6.2 `ModelResolver`：按 ARCHITECTURE §4.4 八项检查；返回 `ResolvedModel`/`ResolvedCapability`（provider/modelInstanceId/nativeCapability）；没有 Alignment 时明确拒绝 token 需求，不能假装支持；旧默认 heuristic 统一移入 legacy fallback 并由 Resolver 取代。
- [ ] 6.3 默认偏好：`model_preferences` 持久化；CLI/GUI/Android 统一读取；UI 设为默认/启用/禁用；config.engine 只作旧 hint 兼容迁移。
- [ ] 6.4 桌面 Qt Model Management page：列表（已安装/可用/异常/全部；ASR/Alignment 等 filter）、详情（name/id/version/format/size/SHA/languages/engine/capabilities/timestamp/imported/verified/path）、导入、重新验证（后台线程、真实字节进度、可取消）、启用/禁用、设为默认、删除确认（使用中提示等待任务结束）。不得阻塞 UI 主线程。
- [ ] 6.5 Android UI：模型管理页 或现有 spinner 升级；列表/详情/导入/启用禁用/删除/设默认；SAF 流式导入；调用 C++ Registry JNI，不再 Java 自建状态；进程被杀后恢复。
- [ ] 6.6 接入 `TaskQueue::processTaskById` 和 Android `RecognizeService`：Resolver → lease → transcribe → release；任务运行中模型被禁用/删除/验证时按规则处理；旧 `--model` 直接路径走显式 ad-hoc 兼容 adapter 并标 origin legacy。
- [ ] 6.7 UI smoke：桌面 offscreen 模型管理页截图/交互自动化；Android 无真机时至少 JNI/单元与 Gradle 构建 + 在后续真机清单保留。

**验收**：用户无需手改 config；三平台可通过唯一 Registry 管理模型；非法/损坏不可入推理；旧 ASR 功能不回归。

### Phase 7 — 集成测试与发布

- [ ] 7.1 全量测试矩阵（§4）三平台 CI；故障注入覆盖导入/删除/DB/文件恢复。
- [ ] 7.2 旧版本升级测试（v0.6.5.3 → v0.6.6 fixture：旧 files、旧 config、旧 .verified、Android assets 恢复）；数据库迁移/回滚测试。
- [ ] 7.3 并发：两任务同模型、删除与推理、导入/验证并发、取消/暂停释放 lease。
- [ ] 7.4 Release 资产校验：沿用 v0.6.5.2–v0.6.5.3 tag 的 `prepare_release_models.py`/`check_builtin_manifest.py --require-all`/`--portable-dir`/`--apk`；检查安装包大小（不把模型二进制入 DB/重复打包）。
- [ ] 7.5 真实 Android 设备/模拟器：首次安装、模型初始化、升级保留、损坏恢复、进程杀死恢复、真实音频 ASR、长音频内存/生命周期；无真机环境时明确报告未验证（方案 §13.3）。
- [ ] 7.6 版本 bump 按 `scripts/version_codes.json` 映射（v0.6.6 需新增对应 versionCode 并严格递增）；`check_version_consistency.py` 通过。
- [ ] 7.7 发布前验收清单 18 项逐项填证据（本文 §5）。

## 3. 每阶段验收门槛（进入下一阶段前必须满足）

| Phase | 必须展示的证据 | 禁止事项 |
|---|---|---|
| 2 | 实际 SQLite 文件创建/schema/迁移/reopen 保留数据；失败回滚测试；Repository API 测试通过 | 只 `:memory:`、每次重建 DB、无 migration 测试 |
| 3 | 三平台 FileStore 适配代码路径；size/sha/fsync/rename/隔离/恢复测试；Android 原事务 18 checks 通过并仍进 CI | 重写一套 Android 事务、只写测试不接入、导入覆盖旧模型 |
| 4 | state machine 合法/非法转换测试；lease 计数/释放；MODEL_IN_USE；崩溃恢复后无“DB READY 但文件未完成” | 只有 CRUD、无 lease、无恢复、一把全局锁包所有操作 |
| 5 | Inspector 真实解析（非扩展名）；官方/用户模型统一 Registry；未知模型 INCOMPATIBLE；导入中断恢复 | 未知 GGUF 当 Qwen/Whisper 可推理；只看后缀 |
| 6 | 三平台 UI 可管理模型；CLI/GUI/Android 默认一致；Resolver 能力来源明确；旧 ASR golden 测试 | 只做 UI 不持久化；UI 直接扫描/猜模型；Android 第二套状态 |
| 7 | 三平台 CI + tag Release 门禁；Android 真机验证记录；18 项验收清单 | 只编译不运行；文档声称已支持但无真实实现 |

## 4. 测试计划（方案十三的四层，必须进 CI）

### 4.1 单元测试（C++，Phase 2 起；目标 `tests/model_registry/`）

| 测试对象 | 必测内容 | 具体断言方向 |
|---|---|---|
| ModelDescriptor | 字段合法性、ID 规则、format/modelType 枚举、sha 长度/hex、languages 去重、空 name、capabilities 一致性 | `INVALID_METADATA`；不能由文件名猜 |
| ModelInstance | 字段/status/enabled 组合、origin/path/相对路径校验、同 sha 去重、模型身份不随路径改变 | invalid path/id/negative size |
| ModelRegistry | register/get/list/unregister、重复 id/model 冲突、status 更新 | `ALREADY_EXISTS`/`NOT_FOUND`/`INVALID_STATE` |
| ModelLifecycle | 全部合法/非法转换（见 ARCHITECTURE §4.2/§4.5）；启用/禁用/损坏/缺失/删除 | 非法转移有 typed error，DB 不变 |
| ModelValidator | SHA-256 正确/错误/大小不符/不存在/格式头错误/缓存命中跳过 hash/缓存坏重算/强制验证 | 不拿缓存掩盖坏文件；进度按真实字节 |
| ModelResolver | engine/model type/language/timestamp capability/availability/preferred/default；无 Alignment 不能返回 token 支持 | 不选 integrity!=READY 或 enabled=false；错误具体 |
| ModelLease | move-only、引用计数、嵌套/多任务、RAII 释放、删除被拒、归零后可删 | 无泄漏/无 use-after-free |
| VerificationCache | `ELRC-VERIFY-1` 格式/摘要/原子写/损坏重算/旧缓存迁移 | 同 v0.6.5.2 兼容 |

### 4.2 集成/迁移/故障注入（C++，Phase 2–5 逐步加入 CI）

- 导入模型 → 关闭 → 重启仍可查；数据库 reopen 后 instance/descriptor/preference 保留。
- 导入中断：每个 journal stage 模拟崩溃（`IMPORT_STARTED/FILE_STAGED/FILE_COMMITTED` 前后、SQLite commit 前/中/后）；启动恢复后不得出现“DB READY 指向不完整文件”；孤对象进入 quarantine 不误用。
- 删除中断：lease 释放/仍 held；quarantine rename 失败；DB 删除失败；恢复重试成功；不提前删 DB。
- 文件外部删除 → MISSING；外部替换（含同尺寸、不同内容；mtime/size changed）→ CORRUPTED；强制重新验证检出；同 size+mtime 的缓存边界在文档明确，不声称绝对安全。
- 数据库迁移失败（fault injection）→ 旧 `user_version`/旧数据不变、备份可恢复；重复启动不重复迁移。
- 多任务使用同一模型/不同模型：lease 计数、并发导入不同模型成功（per-instance 锁，不是全锁）、同一实例重复导入拒绝/去重。
- 旧数据迁移：v0.6.5.3 文件布局 + config + `.verified` + Android builtin 复制后 → 新 Registry 可识别，原文件不丢。
- 官方 seed：Windows bundled Q8/VAD/tiny、Android Q4/VAD/tiny 在 Manifest seed 后进入 Registry；`releaseSources` 与 CI 门禁不回归。

### 4.3 跨平台测试与 Android 专项

| 测试 | Windows | Linux | Android |
|---|---|---|---|
| 官方模型注册 | 必须（bundled manifest seed） | 必须 | 必须（assets/ensureBuiltin → seed） |
| 用户单文件导入（path；Android 用 ContentResolver 流） | 必须 | 必须 | 必须 |
| SHA-256/验证缓存 | 必须 | 必须 | 必须（继承 `.verified`） |
| 删除/禁用/启用/默认 | 必须 | 必须 | 必须（实现后） |
| 关闭重启持久化 | 必须 | 必须 | 必须 |
| 崩溃恢复（文件 + journal + DB） | 必须 | 必须 | 必须 + 进程杀/Activity 重建 |
| 推理时删除被拒 | 必须 | 必须 | 必须 |
| Android 应用升级保留模型、SAF 权限、内部目录、存储不足 | — | — | 真机/模拟器验证，CI 可编译 + JVM 事务测试 |
| 旧 Android 文件事务 18 checks + JVM 测试入 CI | — | — | 必须持续成功（现有 `build.yml:186-188`） |

### 4.4 CI 质量门禁（在现有三平台 CI 增量加入）

```text
Linux  : g++/clang++ ASAN? 可选；ModelRegistry Unit Tests
         ├─ SQLite migration/repository tests (real temp DB)
         ├─ ModelValidator/VerificationCache tests
         ├─ Import/Recovery fault tests
         └─ Resolver + Legacy regression tests
Windows: MSVC ModelRegistry/Repository/Validator/Lease tests
         └─ GUI Model Management Smoke（Phase6；offscreen）
Android: JVM Transaction tests（保留）+ JNI build
         ├─ C++ Registry JNI integration tests（如能在 JVM/host 运行）
         ├─ APK model validation（保留）
         └─ 真机/模拟器手工/自动清单（Phase7 报告）
```

- 失败即失败，不允许 `continue-on-error` 或“只编译不运行测试”。新增测试目标必须加入 `ctest`/CI；沿用 `tests/unit_tests.cpp` 的 `CHECK` 失败计数并在 main 返回非零。
- Phase 2 就需把 SQLite tests 接入 Linux+Windows CI；Android JNI 构建包含新源文件，避免只测试桌面。

## 5. v0.6.6 最终验收清单（18 项，逐项要有证据，不是本阶段可勾）

| # | 验收项 | 验证方式（Phase 7 填） |
|---|---|---|
| 1 | ModelRegistry 成为唯一模型注册入口 | grep/架构审查：无 UI/命令绕过直接写；全部 CRUD 经 IModelRegistry/Service |
| 2 | ModelDescriptor 与 ModelInstance 分离 | schema + domain tests（同 descriptor 多 instance/不同 sha） |
| 3 | Model 与 Engine 解耦 | EngineRegistry/Resolver tests；engine 实现 unchanged；无文件名硬编码决定可推理 |
| 4 | 能力与运行时组合分离 | ResolvedCapability provider/nativeCapability 测试；Qwen 不报 token 能力；Alignment 未实现明确错误 |
| 5 | SQLite 持久化 + 版本迁移 | temp DB 真实文件、user_version/迁移测试、三平台构建 |
| 6 | 升级不丢已有模型记录 | fixture 升级/旧 DB 保留/备份恢复测试 |
| 7 | Windows/Linux/Android 统一文件存储接口 | IModelFileStore + 三平台 adapter 测试；Android 原事务保留 |
| 8 | 复用现有事务与崩溃恢复 | 故障注入导入/删除/恢复测试；Android 18 checks 仍 CI |
| 9 | 官方 Manifest 模型自动注册 | Manifest v2/seed tests，Windows/Android 内置 Q8/Q4/VAD/tiny READY |
| 10 | 用户可导入受支持格式模型 | path + Android SAF 流式导入测试；真实文件校验 |
| 11 | 未知模型不会错误标为可推理 | 未知 GGUF/ONNX inspector test → INCOMPATIBLE/UNKNOWN，Resolver 拒绝 |
| 12 | 启用、禁用、删除、恢复正常 | Lifecycle 状态机 + UI smoke + lease 测试 |
| 13 | 推理占用期间禁止删除 | TaskQueue/Android lease 并发测试 → MODEL_IN_USE；释放后可删除 |
| 14 | 三个平台均可管理模型 | Qt/CLI/Android UI 实测说明 + 不可用时的真实设备验证报告 |
| 15 | 单元/集成测试进入 CI | Linux/Windows/Android CI 新测试步骤 success 记录 |
| 16 | 故障注入覆盖导入和删除 | journal stage crash/SQLite fail/quarantine fail 测试 |
| 17 | 现有 ASR 无回归 | 既有 `echolrc-tests` 全部 + CLI/GUI/Android ASR smoke；旧模型路径仍工作 |
| 18 | Release 资产/安装包校验正常 | tag CI `--require-all/--portable-dir/--apk` 继续通过；Release 产物体积/内容检查 |

## 6. 预计修改/新增文件清单（按阶段）

### 新增（Phase 2 已新增的文件以 [x] 标注；其余为 Phase 3+ 计划）

**Phase 2 实际新增：** `include/echolrc/model/{model_error.h,model_capabilities.h,model_descriptor.h,model_instance.h,sqlite_migrations.h,sqlite_model_repository.h}`；`src/core/model/{model_domain.cpp,sqlite_migrations.cpp,sqlite_model_repository.cpp}`；`third_party/sqlite/{sqlite3.c,sqlite3.h,sqlite3ext.h}`（3.55.0）；`tests/model_registry/model_registry_tests.cpp`。

**Phase 3+ 计划（尚未建文件）：**

- 公共头：`include/echolrc/model/model_descriptor.h`、`model_instance.h`、`model_status.h`、`model_capabilities.h`、`model_error.h`、`model_operations.h`、`repository.h`、`registry.h`、`lifecycle.h`、`validator.h`、`file_store.h`、`engine_registry.h`、`resolver.h`。
- 核心：`src/core/model/model_descriptor.cpp`（校验/序列化）、`model_capabilities.cpp`、`model_registry.cpp`、`model_lifecycle.cpp`、`model_validator.cpp`、`model_resolver.cpp`。
- 存储：`src/core/model_store/sqlite_model_repository.cpp`、`migrations.cpp`、`model_importer.cpp`、`model_recovery.cpp`、`model_file_store.cpp`。
- 平台：`src/platform/windows/model_file_store.cpp`、`src/platform/linux/model_file_store.cpp`、`src/platform/android/model_file_store.cpp`、`android/.../ModelStoreAdapter.java`（实现后具体拆分可按仓库风格调整，但职责不合并回 Registry）。
- 第三方：`third_party/sqlite/sqlite3.c/.h`（推荐 vendored，许可证记录）；如选系统库则改 CMake/Android 构建，不新增此目录。
- 测试：`tests/model_registry/model_descriptor_test.cpp`、`model_instance_test.cpp`、`model_lifecycle_test.cpp`、`model_validator_test.cpp`、`model_resolver_test.cpp`、`model_lease_test.cpp`、`model_repository_test.cpp`、`model_import_test.cpp`、`model_recovery_test.cpp`、`model_database_migration_test.cpp`、`model_migration_test.cpp`、`tests/model_registry/fixtures/...`（小样本，不入大模型）。
- 文档：`docs/MODEL_REGISTRY_*.md`（本 Phase 完成）。

### 修改（逐 Phase 才改，不在 Phase 1 动）

- `CMakeLists.txt`：ASRCORE_SOURCES 加新源 + SQLite；测试目标加新 tests/ctest；可能需要 include dir `third_party/sqlite`。
- `android/app/src/main/jni/CMakeLists.txt`：同上 Android 源/SQLite；`echolrc_jni.cpp` 增 Registry JNI（Phase 6）。
- `include/echolrc/echolrc.h`：兼容聚合新 headers；保留 `ModelInfo`、`Engine`、现有函数签名；Config 视 Phase6 需要加默认引用，不能删旧字段。
- `src/core/models.cpp`：`classifyModel/scanModels/importModel/recommendForDevice` 逐步变成 legacy fallback/委托；`parseEngine/listEngines` 保留 alias/EngineInfo 兼容并由 EngineRegistry 提供数据。
- `src/core/model_pack.cpp`：`importModelPack` 委托新 importer；保留目录安全/旧包路径兼容；`scanModelLibraries` legacy seed。
- `src/core/transcriber.cpp`：只改调用入口（可在 `transcribePrepared` 前接受 Resolver 提供的 validated model/lease），不改四引擎推理体。
- `src/service/task_queue.h/.cpp`：`processTaskById` 引入 ModelLease；`QueueOptions/Config` 兼容旧字段；任务取消/暂停/失败/导出异常释放 lease。
- `src/gui/mainwindow.cpp` + 新 `src/gui/modelmanagementpage.*`（或 `model_manager_dialog.*`）：Phase6 UI；`rebuildModelCombo` 改从 Registry 查询；`onImportModel/onImportModelFolder` 改 Service；移除/保留 legacy heuristic 仅回退。
- `src/cli/main.cpp`：`cmdModels`/`import`/`runSingle` 走 Registry/Service；保留旧 flags 与默认解析兼容。
- Android：`MainActivity.java`、`ModelStore.java`、`RecognizeService.java`、`Prefs.java`（如新 UI 偏好）、资源 strings.xml（中英同步）；保留 `ModelFileTransaction.java` 及其测试。
- `tests/unit_tests.cpp`：只加/保留 legacy 回归；新测试独立文件并在 CMake/CI 注册；不删除旧 `testModels`。
- `.github/workflows/build.yml`：加入新测试/迁移/故障注入门禁；保留 v0.6.5.2–v0.6.5.3 的模型恢复/APK 校验步骤。
- `docs/RELEASE_NOTES.md`、`README*.md`、`docs/ARCHITECTURE.md`、`docs/DEVELOPMENT_ROADMAP.md`、`docs/MODEL_MANIFEST.md`：仅在实际实现/发布时更新为 v0.6.6 完成，不提前宣称。

### 明确不改

- `src/core/qwen3_asr.cpp`、`src/core/sherpa_engine.cpp`、`src/core/external_engine.cpp` 推理算法；`src/core/whisper/` 子模块源码；
- `model-manifest/builtin-model.json` 的 `releaseSources` 与 tag CI 模型恢复脚本逻辑（可在 Phase5 增 v2 字段，但旧字段/验证不删）；
- `android/.../ModelFileTransaction.java` 的恢复/回滚算法与 `tests/android/ModelFileTransactionTest.java`（除必要适配器包装外不改其不变量）；
- 不修改任何模型二进制，不把大模型提交到 git，不删除 dist 旧发布包。

## 7. 风险与待审查决定（Phase 1 结束前需要评审）

| 风险/决定 | 当前建议 | 需审查确认 |
|---|---|---|
| SQLite 引入方式：vendored vs 系统 | **vendored SQLite amalgamation**（跨平台/Android 一致、可编译进 APK；记录许可证/版本） | 审批新增第三方代码及包体增量 |
| Android 唯一权威实现 | C++ SQLite Repository via JNI；Java 仅 FileStore 适配/UI | JNI 调用结构改动大，是否接受 Phase4 才做 JNI 读写封装 |
| bundled 大模型是否复制 objects | **不复制**，原只读路径作为 official instance 引用 | 是否接受 local_path 绝对路径例外/origin 区分；后续若要 object 统一需另评估 1.5GB 体积 |
| 旧多文件目录模型范围 | v0.6.6 保留 legacy read-through，不做多文件 manifest；单文件先完成 | 验收“所有模型统一 Registry”对 legacy 目录模型的解释 |
| 缓存安全边界 | 复用 size+mtime 性能缓存；外部可写/用户强制验证必须全量 SHA，不做绝对篡改保证 | 是否接受该性能/安全权衡，UI 文案需说明 |
| 删除流程 | quarantine rename → DB delete；失败保留记录/备份；lease 先决 | 需要产品确认“删除后立即从列表消失”是否延后到 purge 成功 |
| 旧默认 | Config.engine 仅 hint；model_preferences 播种算法 | 需要产品确认迁移后旧用户默认模型如何展示/提示 |

## 8. 下一步（Phase 2 启动条件）

- 本文审查通过后，**只进入 Phase 2**（领域模型 + SQLite repository/migration）；不提前写 Resolver/Lease/UI。
- 首个实现 PR 先提交：SQLite vendoring 决策 + 头文件 + migration v1 + Repository + 真实 SQLite 测试；完成后停止等待审查。
- 当前状态：Phase 1 文档已交付；**没有代码改造，没有版本号变更**；等待审查。

## 9. Phase 2 验证记录（本次提交）

- 新增测试：`ModelRegistry Phase 2 tests passed (256 checks)`（真实临时文件 SQLite）。
- `ctest`（MinGW/Vulkan+Qwen `_vkbuild_out`）：3/3 通过（既有 `echolrc_unit`、`echolrc_cli_smoke` 保持通过）。
- NDK r27 arm64-v8a 本地构建 `libasrcore.so`（41,444,704 bytes）/ `libecholrc_jni.so` 成功，`llvm-nm` 可见 `SqliteModelRepository` 符号与 SQLite 对象编译。
- 运行时版本保持 `0.6.5.3`；未改 ASR 引擎/旧扫描/旧模型存储位置；未做安装包。
- CI：新测试目标已在 CMake `add_test` 注册，Linux/Windows job 的 `ctest` 会实际运行；Android job 的 JNI 构建会编译新 SQLite/领域源。

## 10. Phase 2 审查修复（SQLite 3.55.0 / 恢复安全 / 偏好类型 / 终态 / bind）

- SQLite vendored 升级为 **3.55.0**（官方 `sqlite-amalgamation-3550000.zip`，归档 SHA-256 `c3408626159420e3096ff78825648787eb92e3e1250ecbae1ea096cfeb1fd782`）；测试断言 `sqlite3_libversion()=="3.55.0"`。
- `restoreFromBackup`：先备份到临时库并校验 integrity/foreign_key/schema/user_version/migration；通过后用 SQLite backup API 生成 live safety snapshot → 替换 → 最终校验；任何失败回滚原库；非 SQLite / user_version=99 / user_version=1 但错 Schema / v0 可迁移 / 注入替换后错误原库恢复，均覆盖测试。
- `setPreference`：写入前 JOIN `model_instances→model_descriptors` 校验 `Preference.model_type == descriptor.model_type`；ASR 指向 VAD 实例返回 `InvalidMetadata`；不存在实例返回 NotFound。
- `model_operations_terminal_immutable` 改为任何 UPDATE 都拒绝（不再只限 stage）；新增 `...terminal_delete_immutable` 禁止普通 DELETE 终态；`eraseOperation` 对终态返回 InvalidState；非终态可删；重试插入新 op 保留历史。
- 统一 bind：新增 `Binder`（text/int/i64）对新增/修复方法的所有绑定检查，且原有显式检查逐项覆盖；所有绑定失败返回 DatabaseError；静态核查无未检查的 sqlite3_bind_*。
- 测试总数 **256 checks**；CI 待提交后验证；运行版本仍 0.6.5.3，无 Phase3 代码。

## 11. Phase 2 修复2（Schema Fingerprint / 回滚失败验证）

- 新增 `sqliteRegistrySchemaFingerprint()/currentModelRegistrySchemaFingerprint()/validateSqliteRegistrySchema()`（`sqlite_migrations.h/cpp`）：sqlite_master 完整 SQL + PRAGMA table_xinfo/foreign_key_list/index_list/index_info canonical snapshot；禁止只靠表名/列名通过。
- `SqliteModelRepository::open()`、`integrityCheck()`、`restoreFromBackup()` 都要求完整指纹一致；新增 `schemaFingerprint()`。当前 v1 指纹 `fnv1a64:4e779c9cdb75a1aa:len:10186`。
- 新增篡改 Schema 测试：六表/同名列/同名 trigger 但 ①删 model_instances→model_descriptors 外键 ②删 integrity READY CHECK ③把 trigger 弱化为 BEFORE UPDATE OF stage ④删显式索引；逐项 `open()` 拒绝、restore 拒绝（fingerprint mismatch）、live 原库 marker/数据不变。
- 新增 `RestoreFaults.failDuringRollback=true` 测试：错误包含 `rollback FAILED` 与 `safety snapshot retained at`；保留的 `.pre-restore-*.bak` 快照 integrity_check==ok，且含替换前原库 marker（可恢复原库）；live 未被错误地声称为已恢复。
- 测试总数 **256 checks**；Phase 3 尚未开始（该记录为当时状态）。

## 12. Phase 2 修复3（完整 Snapshot 比较）

- `verify` 修正：新增公开 `sqliteRegistrySchemaSnapshot()/currentModelRegistrySchemaSnapshot()`；`validateSqliteRegistrySchema()` 直接比较完整 canonical snapshot 字符串逐字节（不再只比较 FNV-1a 64 诊断指纹）；不一致返回 `schema fingerprint mismatch (full snapshot differs): expected <fp>, actual <fp>`。`sqliteRegistrySchemaFingerprint()` 仍保留为日志/UI 诊断 ID。
- 测试：clean v1 snapshot == currentModelRegistrySchemaSnapshot()；四类篡改 variant 先直接断言 snapshot != expected（Snapshot 不一致测试），再断言 open()/restoreFromBackup() 拒绝且 live 不变。
- 文档同步：DATABASE 旧“六表必需列+trigger 存在性检查”恢复流程句子改为完整 canonical snapshot 校验；测试总数 256 checks。
- 当时版本 0.6.5.3，Phase 3 未开始。

## 13. Phase 3 实现记录（ModelFileStore / ObjectStore / SHA-256 / Recovery / GC）

**已实现（C++ core，Windows/Linux/Android NDK 编译接入）**

- `include/echolrc/model/sha256.h` + `src/core/model/sha256.cpp`：流式 FIPS 180-4 SHA-256；标准向量（空串、`abc`、1,000,000×`a`、分段 update）测试通过。
- `include/echolrc/model/model_file_store.h`：`IModelFileStore`、`LocalModelFileStore`、`ModelFileService`、`ModelFileStoreFaults`、`StagedModelFile`、`ModelLeaseProbe`。
- `LocalModelFileStore` / ObjectStore：`staging/<op>.part` 流式写+边写算 SHA-256+fsync；内容地址 `objects/sha256/<ab>/<sha>`；已有有效对象去重复用；`detail::publishFile(..., overwrite=false)` no-replace 原子发布（Windows/Linux）；文件 fsync + POSIX 目录 fsync（Windows 说明差异）；拒绝 symlink 源/目标、目录源、非法 operationId、绝对路径/rooted path/`..` 路径穿越；quarantine/restore/purge/list；`objectExists` 实际校验 size+SHA-256。
- `ModelFileService::importFile`：IMPORT_STARTED → staging → FILE_STAGED → object commit → FILE_COMMITTED → 单 SQLite 事务 `commitImportOperation`（descriptor + READY instance + op=DB_COMMITTED）。descriptor 的 expected sha/size 与真实值不符 → 失败、清理 staging、op=FAILED，不产生 instance/object。
- `deleteInstance`：leaseProbe 门禁 → pending op 检查 → 共享 object 时只移除本 DB 引用（其他实例/物理文件不动）→ 最后 imported 引用：DELETE_STARTED → object→quarantine → FILE_QUARANTINED → 单 SQLite 事务 `finishDeleteOperation` 删除 instance + op=DB_DELETED；DB 失败则尝试 restore quarantine 回 object。
- `recoverPendingOperations`：IMPORT_STARTED（含 stage:after-write 的确定性 staging 残留清理）→ FAILED；FILE_STAGED 可继续 commit object/去重后→FILE_COMMITTED→DB commit；FILE_COMMITTED 校验 object 后恢复 DB commit；DELETE_STARTED（含 object 已进 quarantine 但 journal 未更新的崩溃窗口：识别确定性 quarantine 目标→FILE_QUARANTINED→完成 DB delete）；FILE_QUARANTINED 完成数据库删除。
- `collectGarbage`：仅对 **无 instance 引用 + 无未完成 operation(object_sha/quarantine) + leaseProbe 非活动** 的 objects 做 quarantine；quarantine 中无 pending 引用/lease 才 purge；共享/引用中对象永不删除。
- `reconcileInstances`：外部删文件/篡改后把 imported READY 降为 MISSING/CORRUPTED（`isModelUsableForInference` 为 false），可再次检测恢复。
- Repository 新增 `commitImportOperation` / `finishDeleteOperation` 单事务协调入口。

**测试（`tests/model_registry/model_file_store_tests.cpp`，147 checks）**

- SHA-256 标准向量；内容寻址导入、两个不同 descriptor 共享同 SHA 对象（仅一个物理对象）；共享引用删除 A 不动文件/B 仍 READY；最后引用删除→quarantine→GC purge。
- leaseProbe 阻止在用实例删除；orphan GC 在 leaseProbe=true 时保留、释放后回收。
- expected SHA/size 不符拒绝（无 instance/object）；两个线程并发导入相同 SHA 两 descriptor → 两实例 READY、一 object、无损坏、staging 空。
- 外部删除共享 object → `reconcileInstances` 将两个实例 Ready→Missing 且不可推理。
- 路径安全：非法 sha、`../escape`、rooted `/absolute`、非法 operationId、目录作为源、目录穿越 purge 拒绝。
- 故障注入恢复：import:after-start、stage:after-write、import:before-object-commit、import:after-file-commit、delete:after-start、delete:after-quarantine（FILE_QUARANTINED 后重开完成 DB 删除）、quarantine:after-move（journal 未更新时从确定性 quarantine 目标恢复完成删除）；GC 在前述 pending 状态不误删。

**边界（如实声明，未做）**

- Android：现有 Java `ModelFileTransaction` 与 SAF/ContentResolver 流程**未改**；新增 C++ 文件存储代码已通过 NDK r27（arm64-v8a）编译进 libasrcore/JNI。尚未实现新的 Android JNI/Java 文件存储 adapter，也没有 Android arm64 真机运行 Phase3 C++ 文件存储测试；SAF URI 仍走旧 Java 流程，Phase4/6 接入时需适配。
- 实际 `ModelLease` 仅定义 `ModelLeaseProbe` 门禁 hook 并由测试注入；RAII 引用计数租约在 Phase4 实现。
- 旧模型库批量迁移、旧目录型模型（sherpa/faster-whisper）对象化、Inspector/格式识别、Resolver/UI 均未在 Phase3 实现；`model_operations` 旧 FAILED 记录永久保留（terminal 不可变）。
- `reconcileInstances` 目前全量 SHA（未接验证缓存）；后续 Phase4 可接 `.verified`/缓存避免每次启动全量 hash。

**验证（本机，提交后 CI 再核验）**

- MinGW/Vulkan+Qwen：`echolrc-model-file-store-tests` 147 checks passed；`ctest` 4/4 passed（echolrc_unit / echolrc_model_registry / echolrc_model_file_store / echolrc_cli_smoke）。
- MSVC、Android NDK、GitHub Actions：见提交 CI。
- 当时版本 0.6.5.3；未重写 ASR/Resolver/UI/旧扫描调用链。

## 14. Phase 3 修复1（安全加固 / 并发生命周期 / Repository 不变量 / 0.6.6 版本）

**运行时版本**：本提交把 kVersion / CMake / app.rc + 重新生成的 app.res / NSIS / Android versionName / android echolrcVersion / Linux 打包脚本统一升到 **0.6.6**，Android versionCode **18**（`scripts/version_codes.json` 增加 `0.6.6→18`）；`check_version_consistency.py` 通过。**尚未打 tag、未制作正式安装包、未做 Release**；`docs/RELEASE_NOTES.md` 明确标注为开发版本。

**P0：统一 ObjectStore 生命周期事务锁（`beginExclusiveTransaction`）**

- `LocalModelFileStore` 按 canonical models root 共享同一个进程内 `recursive_mutex`（跨多个 Store/Service 实例）；同时持有跨进程文件锁 `models/.locks/store.lock`：Windows `CreateFileW` 独占 share mode 0；POSIX `flock(LOCK_EX)`。获取失败/超时返回错误，RAII 释放。
- `ModelFileService` 的 `importFile` / `deleteInstance` / `recoverPendingOperations` / `collectGarbage` / `reconcileInstances` / `verifyObject` 在所有 DB 读取、文件 move、journal 更新之前统一获取该锁，整个生命周期操作整体串行。因此 GC 扫描引用后，import 不可能插入复用对象；delete/quarantine 与 import 也不会交错。
- 测试：两个独立 Store/Service 指向同一 root；`gc:after-reference-scan` 暂停 GC → import 线程必须等待（否则旧实现会完成 → GC 隔离其对象）；`delete:after-start` 暂停 delete → 同 SHA import 必须等待（否则旧实现复用随后被隔离的对象）；以及两 GC + 两 import 并发全部成功。

**P0：符号链接 / TOCTOU 防护**

- POSIX（Linux/Android）：新增 `PosixSecureStore`。模型根 fd 起步，`staging`/`objects`/`sha256`/`<ab>`/`quarantine` 逐级 `openat(..., O_DIRECTORY|O_NOFOLLOW)`，不存在用 `mkdirat` 创建；目标文件 `openat(..., O_NOFOLLOW)` 读取、`openat(..., O_CREAT|O_EXCL|O_NOFOLLOW)` 独占创建；对象发布/隔离/恢复用 `linkat`+`unlinkat` 的 no-replace 语义（绝不覆盖/跟随已有 symlink）。源文件直接 `open(O_RDONLY|O_NOFOLLOW)` + `fstat` 校验 regular；不再先 `symlink_status` 再按 path 打开。`unlinkat` 清除 staging 旧名字时只删名字本身（symlink 不跟随）。
- Windows：`ensureWindowsSafeDirChain` 逐级创建/验证 `staging`、`objects/sha256/<ab>`、`quarantine`，任何组件为 `FILE_ATTRIBUTE_REPARSE_POINT` 或非目录即拒绝；源文件拒绝 reparse point；staging 先删除同名旧条目（只删链接）再用 `_wopen(O_CREAT|O_EXCL)` 独占创建 + `_commit`；对象发布继续 `MoveFileExW` no-replace；对象/目标经 `symlink_status` 拒绝 symlink。Windows 无 openat 等价物，为平台最佳努力（目录 reparse 校验 + 独占创建/不覆盖）。
- 测试：恶意 `staging` 目录 symlink、恶意 staging 目标文件 symlink（不得截断外部 victim）、恶意 object 目标文件 symlink（不得覆盖）、恶意 quarantine 目录 symlink（删除失败、实例/对象保留）。本机 Windows 因无 symlink 权限跳过创建（输出 `[skip]`）；Linux CI 实际创建并执行。

**P1：目录 fsync 错误处理**

- POSIX `syncDir`：`fsync(dirfd)==0` 成功；仅 `EINVAL` / `ENOTSUP` / `EOPNOTSUPP` 按“文件系统不支持目录 fsync”的明确降级策略忽略；`EACCES` / `ENOENT` / `EIO` / `EBADF` 等真实错误返回 `FileOperationFailed`，调用方不发布成功结果（staging fsync 失败会 unlink、commit/quarantine 失败会向上传播，由 journal/recovery 处理）。
- Windows：目录 fsync 无 POSIX 等价物；明确依赖 `_commit` 文件 flush + `MoveFileExW` no-replace 发布，`syncDirectory` 不做假装成功的 POSIX 语义；文件 `_commit` 失败返回错误。

**P1：Repository 原子提交入口操作不变量**

- `commitImportOperation` 在任何写入之前校验：`opId` 存在、`opType=="IMPORT"`、`stage=="FILE_COMMITTED"`、`op.instanceId==instance.instanceId`、`op.modelId==descriptor.id`、`instance.modelId==descriptor.id`、`op.objectSha256==instance.actualSha256`（大小写不敏感）。失败返回 `NotFound` / `InvalidState` / `InvalidMetadata` 并 ROLLBACK，不写 descriptor/instance、不改 operation stage。
- `finishDeleteOperation` 校验：`opId` 存在、`opType=="DELETE"`、`stage ∈ {DELETE_STARTED, FILE_QUARANTINED}`、`op.instanceId==目标`、`op.objectSha256` 合法且存在目标实例时与实例 actualSha/modelId 一致、`FILE_QUARANTINED` 必须有 `quarantine/` 下且不含 `..` 的路径。全部在 `eraseInstance` 之前。
- 测试 `testRepositoryOperationInvariants`：错误 opId、错误 opType、错误 stage、错误 instanceId、错误 modelId、错误 objectSha、instance.modelId 不匹配、错误 quarantinePath（目录穿越）逐项拒绝；验证被拒绝调用不产生 DB 写，随后正确 op 可成功。测试总数 147 → **225 checks**。

**验证**

- MinGW/Vulkan+Qwen：`echolrc-model-file-store-tests` 225 checks passed（Windows symlink 4 项 skip）；CTest 4/4；CLI/GUI 构建成功且版本 0.6.6。
- MSVC：构建成功；225 checks passed（Windows symlink skip）；Registry 测试通过。
- Android NDK r27 arm64-v8a：新增 POSIX 安全分支/锁/Repository 校验编译成功，`libasrcore.so` 45,739,672 bytes。
- `check_version_consistency.py`：kVersion=0.6.6、CMake=0.6.6、app.rc=0,6,6,0、NSIS=0.6.6.0、Android 0.6.6/versionCode 18；RESULT OK。
- 提交后 GitHub Actions Linux/Windows/Android：见 CI 记录（Linux 实际运行 POSIX openat/symlink 测试）。
- 未做：真实 ModelLease（仅 leaseProbe 门禁）、Android JNI/SAF 新文件存储 adapter/真机 C++ 测试、旧模型库批量迁移、Inspector/格式识别、Resolver、模型管理 UI 接入；未打 tag/未做正式安装包。


## 15. Phase 3 修复2（锁路径安全 / 真实跨进程锁 / 事件同步并发测试 / Windows reparse 竞态与持久化 / 文档状态）

**P0：`.locks` 目录及 `store.lock` 自身的符号链接安全**

- POSIX（`LocalStoreTransaction`）：不再用 `fs::create_directories`/普通 `open` 打开锁路径。改为 `open(root,O_DIRECTORY)` → `mkdirat(rootFd,".locks",0700)` → `openat(rootFd,".locks",O_DIRECTORY|O_NOFOLLOW)` → `openat(lockDirFd,"store.lock",O_CREAT|O_RDWR|O_NOFOLLOW)`，`fstat` 确认 regular 后才 `flock(LOCK_EX)`。`.locks` symlink、`store.lock` symlink、`.locks` 为普通文件、`store.lock` 为目录均拒绝，绝不把锁文件创建到外部目录。
- Windows：`ensureWindowsSafeDirChain(root,{L".locks"})` 打开并验证目录句柄（拒绝 reparse point，不共享 DELETE）；`store.lock` 使用 `CreateFileW(..., FILE_FLAG_OPEN_REPARSE_POINT)`，检查 `GetFileInformationByHandle` 既非 reparse point 也非目录；仅对 `ERROR_SHARING_VIOLATION` 重试，EACCES/目录等立即失败，不再把错误路径当锁竞争。
- 测试 `testLockPathSymlinkSafety`：`.locks` symlink/junction、`store.lock` symlink（无权限时退化为同路径目录拒绝测试）、`.locks` 非目录；Windows 使用 junction 实际覆盖 `.locks` reparse 场景，Linux CI 实际创建 symlink。

**P1：真实跨进程锁测试**

- 测试可执行文件新增 `--hold-store-lock <root> <readyFile> <releaseFile> <timeoutMs>` 子进程模式：子进程 `beginExclusiveTransaction()` 成功后写 ready 文件并持锁等待 release 文件。
- 父测试使用 `runChildProcess`（Windows `_spawnv(_P_WAIT)`；POSIX `fork`+`execv`+`waitpid`，不经过 shell 引号解析）启动真实子进程；等待 ready 后启动 import，验证 `import:before-lock` 到达而 `import:after-lock` 未到达；写 release 后子进程退出释放锁，import 才取得锁并成功；验证实例 Ready 与对象存在。
- 这是真实多进程（不同 OS 进程、不同文件描述符/句柄）验证，不再只依赖多线程。

**P1：并发测试去掉固定 sleep 依赖**

- `ModelFileService` 的 import/delete/recover/GC 入口增加 `*:before-lock` / `*:after-lock` 测试 checkpoint；这些 checkpoint 不改变生产语义。
- 新增 `waitForFlag` 显式事件等待（1ms 轮询直至事件，最长 15s）。原 GC-vs-import、delete-vs-import 的 `sleep_for(150ms)` 和 yield 计数全部移除：等待 `import:before-lock` 事件，确认 `import:after-lock == false`，释放持锁线程，再确认完成。测试不再依赖负载下的调度窗口。

**P1：Windows reparse point 竞态防护及有效测试**

- `ensureWindowsSafeDirChain` 改为 `WindowsDirChain`：逐级 `CreateFileW(..., FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT)` 打开目录并验证句柄属性（拒绝 reparse point/非目录）；句柄以 `FILE_SHARE_READ|FILE_SHARE_WRITE` 打开（**不共享 DELETE**），在 guard 生命周期内阻止目录被 rename/delete/replace，消除“检查 reparse point → 路径操作”之间的目录替换竞态。`Result<WindowsDirChain>` guard 在所有 Windows 文件原语中保持到操作结束。
- 源文件 `stageFile`：改用 `CreateFileW` + `FILE_FLAG_OPEN_REPARSE_POINT` 持句柄检查 reparse/目录与大小，`ReadFile` 读取；不再先 `symlink_status` 再 `ifstream` 打开。staging 仍先删除旧名字（不跟随 symlink）再用 `_O_CREAT|_O_EXCL` 独占创建；`_commit` 文件 flush。
- 对象发布/隔离/恢复：`publishNoReplaceWindows` 使用 `MoveFileExW(..., MOVEFILE_WRITE_THROUGH)`（不带 `MOVEFILE_REPLACE_EXISTING`，不覆盖已有目标）；目录 guard 防止 bucket/quarantine 目录被替换。
- 测试：Windows 本地/CI 用 `cmd /c mklink /J` 创建 junction（无需管理员权限），实际覆盖 staging 目录、quarantine 目录、`.locks` 目录的 reparse point 攻击；无 symlink 权限的文件 symlink 两个子场景仍会 `[skip]`（Linux CI 实际执行）。新增 `testWindowsDirectoryReplacementRace`：import 在 `stage:before-write` 暂停，主线程尝试 `fs::rename(staging, staging-swapped)` 必须失败（持目录句柄阻止替换），随后 import 继续成功。POSIX 分支该测试输出 info（openat dirfd 已隔离）。
- **边界**：Windows 没有 openat 的完全等价路径 API；通过“目录句柄不共享 DELETE + 文件句柄/独占创建 + MOVEFILE_WRITE_THROUGH”缓解目录替换与文件目标攻击，但不等同于 POSIX dirfd 语义，且文件 symlink 创建依赖 Windows 权限（无权限环境 skip）。不把 Windows 与 Linux 描述成完全同等级验证。

**P1：Windows 文件发布与目录持久化错误处理**

- 删除 Windows 分支被忽略返回值的 `syncDirectory(...)` 调用；不再假装执行或成功目录 fsync。
- 明确持久化策略并写入代码注释/文档：文件内容 `_commit`/FlushFileBuffers；对象发布/隔离/恢复 `MoveFileExW` + `MOVEFILE_WRITE_THROUGH`（写穿）；目录句柄 guard 阻止替换；删除 `DeleteFileW` 不提供目录元数据持久化屏障，不声称目录同步成功。Windows 无 POSIX 目录 fsync 等价 API。
- POSIX 分支保持 `syncDir` 严格错误分级（EINVAL/ENOTSUP/EOPNOTSUPP 降级；EACCES/ENOENT/EIO/EBADF 等返回错误）。

**P2：文档版本状态**

- `MODEL_REGISTRY_ARCHITECTURE.md` / `DATABASE.md` / `MIGRATION.md` 顶部把 `9bec5bd`（v0.6.5.3）标为历史审计基线；当前状态标为 0.6.6（未打 tag）、Phase 2 冻结 + Phase 3 fix1/fix2。
- `DEVELOPMENT_ROADMAP.md` 的 Phase 2/3 摘要清理历史残留（不再写“Phase3+未开始/运行版本仍 0.6.5.3”作为当前状态）；中英文 README 的 v0.6.6 开发版段增加 fix2 摘要。

**验证（本机）**

- MinGW/Vulkan+Qwen：`echolrc-model-file-store-tests` **265 checks passed**（Windows 文件 symlink 2 项 skip；junction 目录 reparse、`.locks` junction、真实跨进程锁、Windows 目录替换阻断均实际运行）；CTest 4/4（见提交前记录）。
- MSVC：构建 + 265 checks（同 Windows skip 说明）。
- Android NDK r27 arm64-v8a：POSIX 锁路径安全/测试无关库代码重编成功；libasrcore/libecholrc_jni 链接成功。
- GitHub Actions Linux/Windows/Android：提交后核验；Linux 实际创建文件/目录 symlink 并运行 POSIX 分支与跨进程锁测试。
- 未变更版本号（仍 0.6.6 / versionCode 18）；未打 tag/未正式打包。Phase 3 仍未接入真实 ModelLease、Android JNI/SAF 新 adapter/真机 C++ 测试、旧模型迁移、Inspector、Resolver、UI。


## 16. Phase 3 修复3（跨进程锁竞争事件 / Windows 句柄驱动 staging 校验与发布）

**改动范围（仅两项收尾，不扩张 ModelFileStore 功能）**

**P1：跨进程/并发测试观察真实 OS 锁竞争事件**

- 新增 `ModelFileStoreLockObserver` / `ModelFileStoreTransactionObserver`；`LocalModelFileStore::beginExclusiveTransaction(observer)` 在底层明确观察到锁竞争时回调 `lock:contention`，取得锁后回调 `lock:acquired`：
  - POSIX：`flock(LOCK_EX|LOCK_NB)` 返回 `EWOULDBLOCK`/`EAGAIN` 时触发；
  - Windows：`CreateFileW` 独占失败且 `GetLastError() == ERROR_SHARING_VIOLATION` 时触发；
  - 同进程同 root：`recursive_mutex::try_lock()` 探测到另一线程持锁时触发 `lock:contention`（非递归同线程重入不误报）。
  生产默认无观察器，行为不变。`ModelFileService` 新增 `setLockObserver`，六个生命周期入口把观察器传入事务获取。
- `testCrossProcessStoreLock`：不再只等 `import:before-lock` 猜测线程未跑到下一行，而是等待并断言 `lock:contention` 已发生，再断言 `import:after-lock` 未发生、`importDone` 为 false；release 后断言 `lock:acquired` 与成功。
- GC-vs-import、delete-vs-import 同进程并发测试同样改为等待 `lock:contention` 事件后再做负向断言，避免“线程尚未被调度”造成假通过。

**P1：Windows staging 文件句柄驱动校验、发布与身份核对**

- `WindowsVerifiedFile`：`CreateFileW(..., FILE_FLAG_OPEN_REPARSE_POINT)` 打开并全程持有同一个文件 `HANDLE`；`GetFileInformationByHandle`/`GetFileSizeEx` 验证非 reparse/非目录/非设备、大小，`ReadFile` 按句柄流式计算 SHA-256。
- `openAndHashWindowsFile` 用于 `objectExists`、`commitStaged`（staging）、`quarantineObject`、`restoreQuarantined`；不再“先 path stat 再 path 重开”作为唯一依据。删除使用带 `DELETE` 权限的同一句柄 + `FILE_DISPOSITION_INFO`（`SetFileInformationByHandle`），用于 discard/purge/重复 quarantine 清理。
- `publishVerifiedHandleWindows`：`MoveFileExW(..., MOVEFILE_WRITE_THROUGH)` no-replace 发布后，重新打开目标并核对卷序列号+文件索引等于已验证句柄（`sameFileIdentity`）；随后从已验证句柄**再次读取完整 SHA-256**（发现发布窗口原地内容改写），再用可写的同身份句柄 `FlushFileBuffers`；任一步失败都尝试把目标移回 staging/quarantine 并返回错误，不留下损坏对象。`commitStaged` 发布失败若目标已存在有效对象按“并发去重”处理。
- 边界：Windows 仍使用路径字符串进行 `MoveFileExW` 等系统调用（没有 POSIX `openat`/`linkat` dirfd 等价 API）；通过目录句柄 guard（不共享 DELETE）、文件句柄验证、发布后身份+SHA 复核与失败撤销收紧边界，但不宣称与 POSIX 完全同等或“消除所有 Windows 路径竞态”。

**新增测试**

- `testCrossProcessStoreLock` 与并发测试的真实 `lock:contention` 断言。
- `testStagedTamperAndWindowsCommitReplacement`：staging 文件提交前内容被替换 → `commitStaged` 返回 `HashMismatch`，无对象；Windows 下 `commit:before-publish` 暂停时原地改写 staging（同一文件对象）→ 发布后句柄重读 SHA 检测到变化、撤销发布、无对象；`importFile` 同场景 → 失败、operation=FAILED、无对象/实例、staging 清理。
- 既有 junction/reparse、目录替换、跨进程锁、崩溃恢复/GC 等全部回归。

**验证（本机）**

- MinGW/Vulkan+Qwen：`echolrc-model-file-store-tests` **285 checks passed**；Windows 文件 symlink 创建仍无权限 `[skip]`（Linux CI 实际创建）。
- MSVC：构建 + **285 checks passed**（同上 skip）。
- Android NDK r27：POSIX 分支重编通过（待 CI 复核）。
- 运行时版本仍 `0.6.6`（Android versionCode 18），未打 tag/未正式打包；真实 ModelLease、Android JNI/SAF adapter、旧模型迁移、Inspector、Resolver、UI 仍未实现。
