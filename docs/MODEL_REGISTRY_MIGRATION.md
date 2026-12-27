# EchoLRC v0.6.6 Phase 1 — 模型迁移、文件事务与恢复方案

> 状态：**Phase 1 设计 + 审查后修订（历史基线 `9bec5bd` / v0.6.5.3）。当前 main：Phase 3 已实现 C++ LocalModelFileStore/ObjectStore、import/delete journal recovery、引用安全 GC，并完成 fix1/fix2 生命周期锁/符号链接/Windows reparse 收尾；运行时 0.6.6（未打 tag）。** 旧用户模型批量迁移、Android SAF/JNI adapter、真实 ModelLease、Resolver/UI 仍为后续设计，未实现。
> 配套：`MODEL_REGISTRY_ARCHITECTURE.md`、`MODEL_REGISTRY_DATABASE.md`、`MODEL_REGISTRY_IMPLEMENTATION_PLAN.md`。

## 1. 迁移原则与范围

1. **渐进式，不推倒**：先让现有 ASR 继续工作，再逐步把桌面/Android/CLI 的模型发现与选择切到 Registry；旧 `ModelInfo/scanModels/transcribe*` 保留为 legacy adapter，不能一次性破坏。
2. **单一权威**：迁移完成后 C++ SQLite Registry 是唯一元数据权威。迁移过渡期只允许一个"当前写者"：由 `ModelRegistry` 接管前，旧扫描仍是只读 fallback；接管后 Java `ModelStore`/旧 scan 不能再写模型状态或决定默认。禁止长期双写。
3. **不重写推理引擎**：`runWhisperPcm`、`runQwen3Asr`、`runSherpaEngine`、faster-whisper adapter 的签名/行为保留；只在调用前加 Resolver/Lease。
4. **不重写 Android 文件事务**：保留 `ModelFileTransaction` 的 `.part/.bak/fsync/SHA/恢复/故障测试`，作为 Android `IModelFileStore` 的底层实现/适配器；不新增第二套另起炉灶事务。
5. **单文件先行**：v0.6.6 只把单文件模型纳入 object store + Registry；`sherpa-onnx`、`faster-whisper` 多文件目录通过只读 legacy adapter 继续可用，**不删除、不强行迁移**。它们的 descriptor 可暂标 `legacyUnmanaged` 查询项，UI 显示"legacy 模型（未托管）"。
6. **不丢用户数据**：不覆盖现有模型；不先删 DB 再删文件；不提前删除使用中模型；迁移失败保持旧文件/旧 DB；DB 损坏不动模型文件；用户可回到旧路径继续工作（见 §6 回滚）。
7. **离线性**：迁移不需要联网、不下载模型；所有旧数据均在本地目录。

## 2. 现状清点与迁移入口（基线证据）

| 现有状态 | 实际位置/代码 | 迁移处置 |
|---|---|---|
| 桌面用户模型根 | `%LOCALAPPDATA%/EchoLRC/models`；Linux `$XDG_DATA_HOME/echolrc/models` 或 `~/.local/share/echolrc/models`；`model_pack.cpp:58-79` | 保留为 `modelsRoot`；在其下建 `registry/objects/staging/quarantine/backups` |
| 桌面内置只读 | `defaultBundledModelsDir()` exe 同级 models/resources；`model_pack.cpp:82-98`；tag CI 把 Qwen Q8 放 `dist-win/EchoLRC/models` | 不移动/不复制 850MB；由 Manifest seed descriptor + 登记 `origin='bundled'` instance（绝对路径）；sha 仍由 official manifest 给出 |
| Windows/Linux 单文件 | 根目录 `ggml-*.bin`、`Qwen3-Asr-*.gguf`、ONNX 等（`scanModels` `models.cpp:277-326`；`classifyModel:136-259`） | 逐个哈希/识别 → descriptor + imported instance → 新 object store（若 accepted）；原文件保留到验证+DB 提交成功后的安全清理期 |
| 桌面目录型 | `sherpa/<name>/`（tokens.txt/model.onnx）、`faster-whisper/<name>/`（model.bin/config.json 等）；`models.cpp:150-196,357-412`、`model_pack.cpp:122-157` | **legacy read-through**；不对象化、不重写；显示为 legacy 条目（不冒充 READY 托管） |
| Android 内置复制 | `ModelStore.ensureBuiltinModel()` `:253-265` → `files/models/Qwen3-ASR-0.6B-Q4_K_M.gguf`/Silero；`ensureBuiltinFile:214-249` 用 `ModelFileTransaction.install` | 保留复制/恢复路径；成功后登记 official instance（origin=bundled/imported，视最终位置）；启动恢复沿用 `.bak/.part/.verified` |
| Android 自有模型库 | `files/models/`；`ModelStore.list:340-371` 每次扫描；`importFrom:374-386` 直接覆盖；SAF `MainActivity.importSafFiles:182-214` 先删 dest 再 rename | 新导入统一走 `IModelFileStore` + Registry journal；旧 SAF 覆盖路径 Phase 6 前必须替换；旧文件按 §3 迁移/扫描 |
| Android 默认/偏好 | `MainActivity.preferredModelName` 为内存字段（`:60,116,170,466`）；无 SharedPreferences 键；Config 只在 C++ 桌面/CLI | 新 `model_preferences` 表 + Resolver；旧内存偏好只作迁移提示（无持久值则从可用 READY 中按确定性规则选） |
| 桌面/CLI 默认 | CLI `defaultQwenModelInDir/defaultModelInDir` `src/cli/main.cpp:136-157,382-404`；GUI `rebuildModelCombo:1398-1462`；`Config` 无 modelPath `echolrc.h:117-142`；`saveCurrentConfig:1525-1547` 只存 engine | 迁移仅保留 `engine` 作 hint；新 `model_preferences` 播种默认 ASR/VAD，GUI/CLI/Android 统一查询 Resolver；旧 heuristic 降为 legacy fallback |
| Manifest | `model-manifest/builtin-model.json` schemaVersion 1 只有内置 6 条 role/size/sha；C++ 不解析；Java `ModelStore.manifestModel:82-94` 只取内置 | Phase 2-4 先不依赖 v2 Manifest；Phase 5 读取 v2；v1 必须继续被 Python/Java 读取；`releaseSources` 不动 |
| 事务/恢复 | Android `ModelFileTransaction.java:73-107,114-182` + `.verified` `ModelStore.java:110-176`；C++ `ScratchDirectory/publishFile` only `file_transaction.h:22-77`；C++ 导入无 journal | `IModelFileStore` 复用；新 `model_operations` journal 补齐 DB/文件协调和 C++ 事务；测试扩展 |

### 2.1 数据迁移判定

- **官方 bundled**：Seed `model_descriptors`（从 Manifest v2/内置映射或 v1 转换）→ `model_instances`：
  - Windows/Linux：`origin='bundled'`，`local_path` 为实际 `defaultBundledModelsDir()` 解析出的绝对路径。
  - Android：`files/models/...` 复制完成后同样登记 `origin='bundled'`（或 `official_installed`；schema v1 仅 bundled 可用）。
  - `actual_size_bytes/actual_sha256` 必须与 official manifest 一致；`status=READY`，`enabled=1`（ASR/VAD 默认），`last_verified_at` 用现有 `.verified` cache 命中的时间（若没有则 0，不强制马上全量 hash；缓存缺失时按 Validator 规则下次验证）。
  - 不给 bundled 建 object store 副本，避免 590MB/850MB 双份存储。
- **用户单文件**：在迁移后台任务中逐个处理；不阻塞 UI 主线程（方案 §8.3）。先计算实际 sha，若描述未知/不支持 → 创建 descriptor（`model_type=UNKNOWN`/`format=...` 按 inspector，能力全 false）和 instance `INCOMPATIBLE`/`UNKNOWN`，不向 Resolver 提供；不能因为扩展名就 READY。若受支持：按 §3 的 IMPORT 流写入 object store，成功后 DB instance READY；失败保留旧文件/旧记录并标 ERROR，可重试。重复内容同 sha → 对象去重，复用已有 object；可建多个 instance/descriptor 指向同一 object。
- **目录型模型**：迁移时不改名/不移动；`legacy read-through` 返回 `legacyUnmanaged=true`，不能出现在新 `model_instances` 中假装 READY；UI 中明确标注；用户仍可选作 legacy 模型，Resolver 只返回“legacy unmanaged 可通过旧 adapter 使用”的兼容路径，能力按实际 legacy 引擎声明，不能伪造 token 能力。目标 v0.6.6 完成后再评估多文件 manifest。
- **旧路径原样保留**：迁移成功且 DB 提交、稳定观察期结束前，原用户单文件不删；推荐先复制到 staging/objects，保留旧文件于原路径作为回退，最后一步（可选）把旧文件移入 `backups/legacy-<opId>/` 并写 journal；绝对不可在未验证新对象前删除。

## 3. 跨文件系统 + SQLite 事务：`model_operations` 状态机

SQLite 与文件 rename 无法合并成原子事务（方案 §5.3 的要求），所以必须写 journal：

> Phase 2 已实现 `model_operations` 表/持久化与 terminal 保护：`DB_COMMITTED`/`DB_DELETED`/`FAILED` 的 stage 不可再改；失败重试**必须插入新 op 行**（保留旧 FAILED 历史），不得复用/重写失败行。`object_sha256` 列用于 GC 在途保护。

### 3.1 导入（IMPORT）状态

```text
IMPORT_STARTED （DB 事务 commit 一条 operation；记录 descriptor/instance intent、目标 model/instance id）
   ↓
FILE_STAGED    （数据流复制到 staging/<opId>.part，64MB 分块计算 SHA-256；flush+fsync；核对 expected size/sha/格式；失败→FAILED 并保留原文件）
   ↓
FILE_COMMITTED （staging → objects/sha256/ab/<sha>：同文件系统原子 rename/no-replace；目标已存在同 sha→复用/校验；失败→清理 staging，原实例不动）
   ↓
DB_COMMITTED   （单 SQLite 事务：INSERT OR IGNORE descriptor；INSERT instance READY；INSERT/UPDATE preference 可选；UPDATE operation stage='DB_COMMITTED'；COMMIT）
   ↓
完成清理（删 operation 或保留审计；staging/backup 清理）
```

- `IMPORT_STARTED` 的 DB commit 先于拷贝；若崩溃在写入 part 前：恢复见下。
- `DB_COMMITTED` 之前，新 instance 不得被 Resolver 看到（`INSERT instance` 只在该事务完成）。其它事务读旧 READY 实例不受影响。
- `FAILED` 是终态日志（保留 error_message）；调用方可新开 op。失败时如果已生成孤立 object 且无 instance 引用，GC 只可在确认无 operation/instance 引用后移入 quarantine，不直接删除旧 user 原文件。

### 3.2 崩溃恢复表（启动时 `RecoveryCoordinator` 扫描未完成 `model_operations`）

| 最后已提交 stage | 文件系统可能状态 | 恢复动作 |
|---|---|---|
| `IMPORT_STARTED` | staging 可能不存在/半截 .part；dest/object 未定 | 校验 staging：不存在/无效 → 删除 staging（回收），op→FAILED（记录 interrupted）；原模型不动。不得把半截当 READY。 |
| `FILE_STAGED` | staging .part 完整且校验通过（有完整 size/sha）；object 未必存在 | 若 staging 仍完整 → resume：验证 size/sha → 进入 FILE_COMMITTED（rename 到 object）；若 staging 不完整/校验错 → op→FAILED，清理；原模型不动 |
| `FILE_COMMITTED` | object 存在且有效；instance 可能未插入/DB 可能未提交 | 校验 object size/sha：通过→在单个 DB 事务插入 descriptor/instance READY + op→DB_COMMITTED（idempotent：若 instance 已存在则仅更新/确认）；object 无效→移 quarantine，op→FAILED；若已有同 sha 有效 object 可复用 |
| `DB_COMMITTED` | 已提交，可能残留 staging/backup | 结束 op/清理 staging；instance 可见且 READY。绝不回滚/删除已提交实例 |
| `DELETE_STARTED` | instance 仍是旧 integrity（通常 READY）且 enabled 仍为用户偏好，object 仍在 | 尚未动文件 → 确认 activeLeases==0 后重试删除；若 lease>0 回滚为原 status/保留记录，或保持 DELETING（依赖恢复重试）；不能直接删 DB 行 |
| `FILE_QUARANTINED` | object 已 rename 到 quarantine；DB instance 仍存在（status DELETING） | 若 quarantine 文件有效且 DB instance 仍存在→继续完成 DB 删除（`finishDelete`）并清理 quarantine；若 DB 删除失败→记录 ERROR，保留记录（指向 quarantine recover 可重试/回滚）；**不得假装删除成功** |
| `DB_DELETED` / 删除完成后 | DB instance 已无，可能残留 quarantine 文件 | 清理 quarantine/backup（GC）；无 instance 引用才能 purge |
| 任意 stage + 不一致 | 如 object 缺失/损坏/DB 记录与文件不一致 | 优先保留用户文件：缺失→instance MISSING；sha/size 不匹配→CORRUPTED；不得直接 DELETE 记录；记录 error 并让 UI 显示可重新验证/重新导入 |

### 3.3 删除（DELETE）状态机

```text
请求删除 instance
  → Registry 检查 activeLeases==0 且没有同 instance 的 in-flight operation
     若 activeLeases>0 → 返回 MODEL_IN_USE（不修改状态/文件；UI 明确提示等待任务结束）
  → DB txn: instance.status=DELETING + INSERT model_operations(DELETE_STARTED) + COMMIT
  → FileStore: object rename → quarantine/<opId>-<sha>   [原子；失败则记录 ERROR，DB 行保留可重试]
  → DB txn: advance FILE_QUARANTINED + DELETE instance 行 + 更新 op 完成（DB_DELETED） + COMMIT
     （若 delete DB 失败→ROLLBACK 保持 instance 行（DELETING/ERROR）+ quarantine path，不报告成功）
  → 成功后异步/延迟清理 quarantine（失败不影响“DB 已无实例”；由 sweeper 重试）
```

- **禁止**先 `DELETE FROM model_instances` 再删文件（会产生孤儿对象）；**禁止** lease>0 时删/移动文件；**禁止** 删除失败时提前隐藏 DB 记录。若删除后 DB 提交失败，记录仍能指向 quarantine，UI 可以显示“删除未完成，可重试恢复”。
- 用户主动升级/重新导入同 model 的新版本：创建新 instance 并验证 READY；修改 `model_preferences` 到新 instance（Resolved 新任务使用新版本）；旧 instance 仅在 lease 归零后按 DELETE 流程处理。不覆盖旧 object（同 sha 已存在则复用）。

## 4. 迁移到 object store 的具体步骤（Phase 3/5 才执行）

### 4.1 首次启用 Registry（v0.6.6 迁移）

1. 应用启动/首次升级到新版本：只建 `registry.db` + schema v1（若不存在）；写入 `meta.created_by_version/schema_id`。不立即删除/移动旧 user models 文件；旧 `scanModels` 仍可运行（只读 fallback）。
2. 官方 bundled：把 official manifest（v2 或 v1→descriptor 映射）seed 为 descriptors/instances。校验：已有文件+manifest size/sha；命中旧 Android `.verified` cache 可直接使用（验证缓存复用），否则排队后台全量验证；`status=READY` 只在验证通过后写。
3. 旧用户单文件：后台任务逐个 inspect/哈希；发现 valid supported → 沿 IMPORT state machine 生成 object/instance；**不覆盖**原文件直到成功； UI 可显示迁移进度（真实已读字节/总字节，方案 §8.3）。失败保留 legacy fallback 可见并标 ERROR，不阻断现有 ASR。
4. 旧目录型模型：不迁移/不删除；legacy entry 继续通过旧 resolve/adapter 工作；UI 标注 legacy unmanaged。
5. 默认偏好：迁移结束后若 `model_preferences` 无 ASR 默认，按确定性候选（READY+enabled、综合 official 优先/原 config.engine 兼容/已有文件名偏好）播种；**同一算法用于桌面/CLI/Android 的展示和 Resolver 默认**（实现统一 core 函数，不在各 UI 重写）。保存原 `Config.engine/modelDir` 不动；遇到旧 config 仅当 hint。
6. 完成标志：`model_registry_meta` 记录 `migration_v1_completed_at`；若中途崩溃，下次重跑幂等（descriptor id/instance id 以 sha+descriptor 确定或 op id 幂等；`UNIQUE(model_id,sha,path)` 防止重复）。

### 4.2 文件布局转换（单文件）

```text
旧：modelsRoot/ggml-base.bin
新：modelsRoot/objects/sha256/<前两位 sha>/<full sha>
   + descriptor { id: model:user:<uuid/稳定指纹>, format: WHISPER_GGML, modelType: ASR, ... }
   + instance   { instanceId: uuid, modelId, localPath: objects/..., status: READY, origin: imported }
   + backups/legacy-<opId>/ggml-base.bin （可选，稳定期后再清理）
```

- 同 sha 对象已存在：不重复复制；只新增/更新 descriptor/instance 指向同一 object（引用共享）；删除最后一个 instance 引用前不能物理删除 object。
- 对象文件权限：用户私有目录；Android app-private；避免写外部存储；原子 rename 在同一文件系统；跨盘导入必须 staging 到目标盘再加 rename（`ScratchDirectory`/Android staging 的 parent 规则）。
- 路径安全：拒绝 symlink/不安全文件名/绝对目标越界（沿用 `model_pack.cpp:214-216` 的思想，但新 importer 必须源文件头/inspector 校验，不只后缀）。
- 不把目录型模型强行合并为单 object；若用户选单个 `model.onnx` Android，仍按旧目录逻辑走 legacy 或后续多文件 manifest。

### 4.3 现有 Android 恢复路径的衔接

- 启动仍先执行 `ModelStore.ensureBuiltinModel(context)` 的 `recoverBackup`/`.part` 修复（`ModelStore.java:194-267`；`ModelFileTransaction.java:73-107,114-182`），成功后再触发 Registry seed/validate；在它完成前 UI 可显示 legacy list（不回退到损坏模型 READY）。
- 原有 `.verified` 文件（`ModelStore.java:110-176`）格式 `ELRC-VERIFY-1|sha|size|mtime|payload-sha` 保持不变；Registry Validator 读取它命中可避免首次升级再 hash 590MB；缓存无效/缺时后台补算。
- Java `ModelStore.ensureBuiltinModel` 仍负责 assets 复制/平台文件路径；但不再作为持久模型状态：复制/校验结果由 Service 写入 official instance/ops journal。未来的 `ModelStoreAdapter.java` 只实现 `IModelFileStore`/内置 bootstrap 辅助，不维护第二套 `ModelEntry` engine/tier 分类（`ModelStore.java:271-338` 的 Java 分类将逐步仅用于 legacy 显示/迁移）。

## 4.4 Android 平台适配边界（审查后明确）

```text
Android UI (Activity)
  → Java Model Import Adapter（负责 SAF 选择、ContentResolver.openInputStream、权限生命周期）
  → 把可读 InputStream（或平台回调/临时流句柄）交给 C++ ModelImporter（JNI）
  → C++ ModelImporter → IModelObjectStore/IModelFileStore → ModelRegistry → SqliteModelRepository
```
- **C++ 不解析 Android URI**，不直接调用 `ContentResolver`；Java 不维护第二份模型列表/默认状态（`ModelStore` 只保留平台文件事务/内置 bootstrap 适配，不再作为持久权威）。
- Android `ModelFileTransaction` 保留为单文件底层事务；`ModelStore` 的旧 SAF 导入 `importSafFiles`/`importFrom` 在 Phase 3 必须由 Adapter 替换或禁用危险路径（不能先删旧 dest）。
- Android 与桌面共享同一 C++ Registry/Repository 语义；DB 是 app-private `files/models/registry/registry.db`，不在 SAF/外部存储。

## 4.5 ObjectStore 引用安全 / GC（审查后补充）

- 物理对象以 sha256 为身份（`objects/sha256/<ab>/<full>`），`ModelInstance.localPath` 指向 object；同 sha 多个 descriptor/instance 共享一个对象，不重复占用。
- **唯一管理者**：Phase 3 的 `IModelObjectStore`（`add/reference/collection`）拥有 object 文件生命周期；普通 `IModelFileStore` 只委托它，不各自直接删除 object。
- 删除实例只删 DB 引用，不直接删物理对象；`refcount = COUNT(model_instances WHERE origin='imported' AND local_path=<objectKey>)`。只有 **refcount==0 且没有未完成的 `model_operations.object_sha256`/staging/backup/quarantine 引用，且没有进行中的验证/GC** 时才允许回收。ObjectStore 在 per-object 锁内复查后 atomic rename 到 `quarantine/`，随后 purge（失败只保留 quarantine，不破坏有效实例）。
- `FAILED` op 是历史，不再保护 object；重试是新的 op。GC 失败回滚/保留 quarantine；不能删仍被有效 DB instance 引用的文件。该机制 Phase 3 才实现，不在 Phase 2；Phase 2 schema 已有 `object_sha256` 供后续使用。

## 5. 跨平台差异

| 项目 | Windows | Linux | Android |
|---|---|---|---|
| models root | `%LOCALAPPDATA%/EchoLRC/models`；bundled exe 同级 `models` | `$XDG_DATA_HOME/echolrc/models` 或 `~/.local/share/echolrc/models`；`/usr/share/echolrc/models` bundled | `Context.getFilesDir()/models`；bundled = assets → files/models copy |
| 文件原子替换 | `publishFile` MoveFileEx / 平台适配（`file_transaction.h:52-77`）；`ModelFileTransaction` 仅 Android | POSIX rename/renameat2/hardlink（`file_transaction.h:52-77`） | `ModelFileTransaction` `.part/.bak/renameTo`；保留 fsync/SHA/crash recovery |
| 文件锁/并发 | 进程内锁 + lease；FileStore adapter 可选 OS 文件锁避免外部替换；不能依赖独占打开 | 同上 | app-private + Java/C++ 跨线程单写；JNI 调用保持线程安全 |
| SAF | — | — | 必须 `ContentResolver.openInputStream` 流式读取（`MainActivity.java:182-214`），不能假设 `file://` 路径；旧 `importSafFiles` 的 dest.delete 需被新 importer 替换 |
| 权限 | 可写用户目录；无管理员依赖 | XDG 用户目录 | app 私有，无外部存储权限依赖 |
| DB | SQLite WAL 可能依赖本地 FS；`sync=FULL`；`foreign_keys=ON` | 同上（避免 NFS/SMB） | SQLite C API in app private；不把 DB 放 assets |
| 验证缓存 | sidecar 文件同 object/bundled 所在盘；路径可写规则 | sidecar 同目录 | 复用 Android `.verified` 路径；不重复 hash |

## 6. 回滚、兼容与不回归策略

1. **短期回滚（代码级）**：Registry 新路径在启动/迁移未完成或 DB 损坏时可退回 legacy read-only 扫描；旧 `engine/modelDir` 配置文件保留，原模型文件保留，所以旧 GUI/CLI/Android 仍可工作。不要强制要求新 DB 才能启动 ASR。
2. **数据级**：DB 迁移前备份到 `backups/registry-pre-vN-<epoch>.db`；新版本迁移失败时原 DB 不改（SQLite transaction/rollback）；迁移期间原模型文件不动；用户可用旧版本回退。
3. **旧验证缓存**：不能把 v0.6.5.2 `.verified` 视为无效导致首次启动全量 hash 590MB；读取同格式命中的记录可复用（缓存条目只对相同 sha/size/mtime 生效）。若新校验发现实际 hash 不符，删除/失效缓存并标 CORRUPTED，不能继续信任旧缓存。
4. **旧默认行为回归**：`Config.engine` 读取/写入、CLI `--engine/--model`、`echolrc import`、`echolrc models`、桌面模型下拉（按当前引擎过滤）、Android spinner 行为在 Phase 6 前后都必须有 golden tests；默认模型切换后 UI 中可见/可改，不能仅悄悄改变启动默认。
5. **不兼容判定**：未知 GGUF 架构/未知 ONNX/无引擎适配 → `INCOMPATIBLE`/`UNKNOWN`（无 READY），不再回退为 Whisper；但旧 legacy 目录模型仍可走旧 adapter。该项必须专门测试（见下）。
6. **不丢前先有备份**：导入/升级/删除前旧实例 object 不覆盖；新 object 路径不同；删除先 quarantine；DB 删除失败保留 record；这些不变量作为故障注入断言。

## 7. 迁移/恢复测试矩阵（Phase 2–7 必须进入 CI）

| 场景 | 目标行为 | 拟建测试 |
|---|---|---|
| 首次建库 v0→v1 / 再启动 | user_version=1，表/索引完整；重复打开不重复迁移 | `model_database_migration_test` |
| migration 失败（模拟 SQL/ENOSPC/BUSY） | 旧 user_version 不变、无半套表、旧 DB 可读 | fault-injection repository test |
| 旧 DB 备份/恢复 | 损坏 DB 进 quarantine，backup 恢复；无 backup 时重建提示且不动模型文件 | `model_database_recovery_test` |
| 旧用户单文件迁移 | 原文件保留直到对象 commit；descriptor/instance READY 仅在 sha 校验后；重启幂等 | `model_migration_test` |
| 未知 GGUF/未知 ONNX | 只识别不可 READY / `INCOMPATIBLE`，Resolver 不选 | `inspector_test` / `resolver_test` |
| IMPORT 各阶段崩溃（started/staged/committed/DB 前/DB commit 失败） | 按 §3.2 恢复；无 instance 指向未完成文件；无孤儿被误用 | `model_import_test` + fault injection，必进三平台 CI |
| Android 旧文件事务 18 项 | 全部保持通过（v0.6.5.2 已接入 CI，`build.yml:186-188`） | `ModelFileTransactionTest` |
| 删除前/删除中崩溃 | 文件在 quarantine、DB 行仍在，可重试；不会丢旧/误删；删除失败不提前删 DB | `model_delete_test` |
| 模型被占用时删除 | `MODEL_IN_USE`；文件不动；lease 释放后删除成功 | `model_lease_test` / 并发测试（TaskQueue worker + resolver） |
| 两个任务并发用同一模型 / 导入不同模型 | 同模型 lease 计数=2，删除被拒；不同模型导入可并行（实例锁，不全局锁） | `model_lease_concurrency_test` |
| 校验中 + 推理 / 校验 + 替换 | 不替换 READY object；校验用 staging，推理用旧/新 immutable object；无半写可见 | `model_validator_test` |
| 文件被外部删除/替换/同 size mtime | MISSING/CORRUPTED（或缓存边界明确）；Resolver 拒绝；用户强制重新验证全量 hash 检出 | `model_validator_test` |
| 默认模型 | preferences 持久化；删除/禁用/损坏后 Resolver 报错，不静默使用错误模型；三端一致 | `model_resolver_test` / GUI smoke |
| 旧 Config/旧 engine/旧模型 | 升级后原 ASR 可继续（legacy adapter），不回归 `testModels`/CLI smoke/ASR tests | 回归套件（见 IMPLEMENTATION_PLAN） |

## 8. 预计修改文件（迁移相关）

新文件：`include/echolrc/model/file_store.h`、`src/core/model_store/model_file_store.*`（C++ 适配）、`src/platform/{windows,linux,android}/model_file_store.cpp`、`src/core/model_store/model_importer.cpp`、`model_recovery.cpp`、`tests/model_registry/model_migration_test.cpp`、`model_recovery_test.cpp` 等（完整清单见 IMPLEMENTATION_PLAN §6）。

修改的现有文件（仅在后续对应 Phase）：
- `src/core/models.cpp` / `model_pack.cpp`：保留 legacy 函数；将导入实现逐步委托给新 Service（不再直接 `fs::copy_file/fs::copy` 到最终模型）；`scanModelLibraries` 变成 legacy scanner seed/兼容 fallback。
- `src/gui/mainwindow.cpp`：模型下拉/导入/默认选择改为 Registry Service；移除/降级 `rebuildModelCombo` 的文件名 heuristic 作为唯一选择。
- `src/cli/main.cpp`：`models`/`import`/`runSingle` 走 Registry；保留旧 `--model` 直接路径透明处理（作为 ad-hoc legacy instance 或 Resolver fallback）。
- `src/service/task_queue.cpp`：在 `processTaskById` 获取 `ModelLease`，在任务结束/取消/暂停路径释放（引用计数不能泄漏）。
- `src/core/transcriber.cpp`：可由 Resolver 预校验/传入 resolved model；引擎实现不改；不改 `TimestampSource` 语义。
- `android/.../MainActivity.java`、`ModelStore.java`、`RecognizeService.java`：逐步去掉第二套 `ModelEntry` 分类/默认推导；保留 ModelStore 文件复制/恢复，接入 JNI registry。
- `android/app/src/main/jni/echolrc_jni.cpp`：新增模型 Registry list/import/lease 等 JNI 方法（Phase 6）。
- `CMakeLists.txt`（SQLite 源/链接、新源加入 `ASRCORE_SOURCES`）、Android CMake/JNI 配置、`tests/unit_tests.cpp` 或新测试目标、`.github/workflows/build.yml`（新测试门禁）。

不改动：`src/core/transcriber.cpp` 中 Whisper/Qwen 推理体本身、`qwen3_asr.cpp`/`sherpa_engine.cpp`/`external_engine.cpp` 的算法；`model-manifest/builtin-model.json` 的 `releaseSources`；v0.6.5.2 的 Android `.part/.bak/.verified` 恢复机制（适配保留）。
