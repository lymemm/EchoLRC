# EchoLRC v0.6.6 Phase 1 — ModelRegistry 数据库与存储设计

> 状态：**设计稿，未实现**（基线 `9bec5bd` / v0.6.5.3，Phase 1 只交付审计与设计）。
> 当前仓库没有任何 SQLite 代码或 schema；CMake/Gradle 也没有 SQLite 依赖（`CMakeLists.txt:106-142`，`android/app/build.gradle.kts:89-93`）。本文件是 Phase 2 的实现依据，不是现状声明。
> 配套：`MODEL_REGISTRY_ARCHITECTURE.md`（领域对象/职责）、`MODEL_REGISTRY_MIGRATION.md`（文件与旧数据迁移）、`MODEL_REGISTRY_IMPLEMENTATION_PLAN.md`（阶段/测试/文件清单）。

## 1. 设计目标与不变量

1. **SQLite 只存元数据/状态/操作日志**，模型二进制永远在文件系统（object store 或只读 bundled 路径）。
2. **ModelDescriptor 与 ModelInstance 分表**：`model_id` 是静态身份，`instance_id` 是本地文件身份；路径可变、id 不变。
3. **单一权威写者**：C++ `SqliteModelRepository` 是唯一元数据写者；UI、CLI、Android、Resolver 只通过 Registry/Service 修改状态；禁止直接拿 `scanModels()` 结果当状态，也禁止 Java `ModelStore` 另写一份模型表。
4. **状态完整性**：`status`、`enabled`、`last_verified_at` 是独立维度；只有 `status='READY' AND enabled=1` 的实例可以被 Resolver 选取。损坏/缺失/不兼容/禁用/验证中/删除中的实例不得进入推理。
5. **事务边界**：SQLite 事务只覆盖数据库；文件提交用 `model_operations` journal + 平台文件事务（Android `ModelFileTransaction`）协调，**不能假设文件 rename 与 DB COMMIT 是一个事务**。
6. **不覆盖现有模型**：新版本/重新导入产生新 `instance_id`；旧实例引用仅在无 lease 时释放，删除先走隔离区，删除失败不提前删除数据库记录。
7. **可迁移**：schema 变更通过编号迁移独立事务执行并 `PRAGMA user_version`；迁移失败保留旧 DB 备份，不重建丢数据。
8. **路径可重定位**：托管实例的 `local_path` 存相对 models root 的 object key；不把绝对路径当身份。bundled/legacy 例外需有 `origin` 标记和解析规则。

## 2. 存储 layout 与数据库位置

目标目录（沿用 v0.6.5.2 `ModelStore` 的 Android 私有 `files/models`，桌面默认 `%LOCALAPPDATA%/EchoLRC/models` 或 `~/.local/share/echolrc/models`；`src/core/model_pack.cpp:58-98`、`ModelStore.java:26-30`）：

```text
<modelsRoot>/
  registry/registry.db                 # SQLite (WAL: registry.db-wal/shm 由 SQLite 管理)
  registry/registry.db.bak             # 迁移前备份（只在成功迁移后替换）
  objects/sha256/<前2位>/<完整sha256>  # 单文件模型内容寻址对象
  objects/sha256/<前2位>/<sha>.verified# 可选侧车验证缓存（ELRC-VERIFY-1 格式，见 §5）
  staging/                             # 导入中的 .part / journal 临时文件
  quarantine/                          # 已从 READY 移除但尚未最终 purge 的文件
  backups/                             # 旧对象/迁移前备份/回滚保留
```

- `defaultUserModelsDir()` 现在就是 `%LOCALAPPDATA%/EchoLRC/models`（Windows）、`$XDG_DATA_HOME/echolrc/models`（Linux）、Android `filesDir/models`（`ModelStore.modelsDir`）。**v0.6.6 不改变这个根**，只在其下增加 `registry/objects/staging/quarantine/backups`；已有用户模型文件仍在根或 `sherpa/`、`faster-whisper/` 下（legacy 布局），迁移策略见 `MIGRATION.md`。
- `defaultBundledModelsDir()`（`model_pack.cpp:82-98`）为只读内置目录（Windows exe 同目录/models、Linux 共享目录、Android assets 复制后的 `files/models`）；bundled official 模型**不复制到 objects**，保持原路径并作为 official instance 登记（`origin='bundled'`，`local_path` 使用绝对路径；迁移/解析由 adapter 处理）。
- SQLite 文件必须位于 app-private/user writable 目录；Android 若未来使用 SAF 选择的目录，只能作为 import source 的临时流，不把 DB 放在 SAF 或外部存储。

### 2.1 SQLite 基础设置

每条连接打开后（`SqliteModelRepository::open`）：

```sql
PRAGMA foreign_keys = ON;
PRAGMA journal_mode = WAL;       -- 多读单写；WAL 文件由 SQLite 管理
PRAGMA synchronous = FULL;       -- 元数据提交 durability 优先
PRAGMA busy_timeout = 5000;
```

- 单线程写事务（同一 `SqliteModelRepository` 串行写）；查询可用只读连接，`shared_mutex` 在内存层保护 registry 索引即可，不把大文件 I/O 放进 DB 事务。
- 所有时间戳为 Unix epoch **毫秒**（INTEGER，UTC）。
- 所有 JSON 列为 UTF-8 文本；schema 校验/反序列化在 C++ model 层，SQLite 只存。若使用 SQLite JSON1 可加 `CHECK(json_valid(col))`（vendored SQLite 3.38+ 默认包含）；若为兼容旧系统库可省略 check，但 repository 写出前必须序列化合法 JSON。

## 3. Schema v1（初始迁移 `user_version = 1`）

> 设计在方案 4.1 四张核心表基础上，增加两类必要运行表：`model_operations`（跨文件/DB 事务恢复日志，方案 §5.3 明确要求）与 `model_preferences`（默认模型设置，方案 §8.2；存于权威 DB 而不是 UI/Config）。另为 `model_instances` 增加 `origin/error_message/updated_at` 等最小辅助列，均为 v1 初始 schema，不是额外 migration。

```sql
-- ===== 1. 模型静态描述（ModelDescriptor） =====
CREATE TABLE model_descriptors (
    id                    TEXT PRIMARY KEY
                          CHECK (length(id) > 0 AND length(id) <= 128),
    name                  TEXT NOT NULL,
    version               TEXT NOT NULL DEFAULT '',
    format                TEXT NOT NULL
                          CHECK (format IN ('UNKNOWN','GGUF','ONNX','WHISPER_GGML','SAFETENSORS','CT2_DIRECTORY')),
    model_type            TEXT NOT NULL
                          CHECK (model_type IN ('ASR','VAD','ALIGNMENT','DIARIZATION','PUNCTUATION','UNKNOWN')),
    architecture          TEXT NOT NULL DEFAULT '',
    languages_json        TEXT NOT NULL DEFAULT '[]',
    capabilities_json     TEXT NOT NULL DEFAULT '{}',
    expected_size_bytes   INTEGER NOT NULL DEFAULT 0 CHECK (expected_size_bytes >= 0),
    expected_sha256       TEXT NOT NULL DEFAULT '',
    source                TEXT NOT NULL DEFAULT 'user'
                          CHECK (source IN ('official','user','legacy')),
    description           TEXT NOT NULL DEFAULT '',
    created_at            INTEGER NOT NULL,
    updated_at            INTEGER NOT NULL
);

-- ===== 2. 本地模型实例（ModelInstance） =====
CREATE TABLE model_instances (
    instance_id           TEXT PRIMARY KEY CHECK (length(instance_id) > 0),
    model_id              TEXT NOT NULL
                          REFERENCES model_descriptors(id) ON DELETE RESTRICT,
    local_path            TEXT NOT NULL,       -- managed: 'objects/sha256/ab/<sha>' (relative to modelsRoot)
                                               -- bundled/legacy: absolute path, origin 区分
    actual_size_bytes     INTEGER NOT NULL DEFAULT 0 CHECK (actual_size_bytes >= 0),
    actual_sha256         TEXT NOT NULL DEFAULT '',
    status                TEXT NOT NULL
                          CHECK (status IN ('IMPORTING','VERIFYING','READY','DISABLED','CORRUPTED','INCOMPATIBLE','MISSING','DELETING','ERROR')),
    enabled               INTEGER NOT NULL DEFAULT 0 CHECK (enabled IN (0,1)),
    origin                TEXT NOT NULL DEFAULT 'imported'
                          CHECK (origin IN ('bundled','imported','legacy')),
    error_message         TEXT NOT NULL DEFAULT '',
    imported_at           INTEGER NOT NULL,
    last_verified_at      INTEGER NOT NULL DEFAULT 0,
    updated_at            INTEGER NOT NULL,
    CHECK (origin != 'imported' OR (local_path LIKE 'objects/sha256/%' AND instr(local_path,'..') = 0)), -- managed only object keys
    UNIQUE (model_id, actual_sha256, local_path)
);
CREATE INDEX idx_model_instances_model ON model_instances(model_id);
CREATE INDEX idx_model_instances_status ON model_instances(status);

-- ===== 3. 模型—引擎兼容表（Engine compatibility） =====
CREATE TABLE model_engine_compatibility (
    model_id               TEXT NOT NULL REFERENCES model_descriptors(id) ON DELETE CASCADE,
    engine_id              TEXT NOT NULL CHECK (length(engine_id) > 0),
    engine_version_min     TEXT NOT NULL DEFAULT '',
    engine_version_max     TEXT NOT NULL DEFAULT '',
    runtime_requirements_json TEXT NOT NULL DEFAULT '{}',
    PRIMARY KEY (model_id, engine_id)
);
CREATE INDEX idx_engine_compat_engine ON model_engine_compatibility(engine_id);

-- ===== 4. Registry 元数据（meta） =====
CREATE TABLE model_registry_meta (
    key                    TEXT PRIMARY KEY,
    value                  TEXT NOT NULL
);
-- 建议启动时写入：
--   ('schema_id','echolrc-model-registry')
--   ('created_by_version', kVersion)
--   ('builtin_manifest_sha256', <sha of model-manifest/builtin-model.json>)
--   ('last_recovery_at', <epoch_ms>)
-- schema 整数版本使用 SQLite 内置 PRAGMA user_version，不放进 meta（避免双版本源）。

-- ===== 5. 跨文件/DB 操作日志（恢复依据；见 MIGRATION.md §3） =====
CREATE TABLE model_operations (
    op_id                 INTEGER PRIMARY KEY AUTOINCREMENT,
    op_type               TEXT NOT NULL CHECK (op_type IN ('IMPORT','DELETE','UPDATE','REBUILD')),
    instance_id           TEXT NOT NULL,
    model_id              TEXT NOT NULL DEFAULT '',
    stage                 TEXT NOT NULL
                          CHECK (stage IN ('IMPORT_STARTED','FILE_STAGED','FILE_COMMITTED','DB_COMMITTED',
                                           'DELETE_STARTED','FILE_QUARANTINED','DB_DELETED','FAILED')),
    payload_json          TEXT NOT NULL DEFAULT '{}',  -- descriptor / intent / paths (不含凭据)
    staging_path          TEXT NOT NULL DEFAULT '',     -- relative to modelsRoot (staging/...)
    backup_path           TEXT NOT NULL DEFAULT '',     -- relative to modelsRoot (backups/...)
    quarantine_path       TEXT NOT NULL DEFAULT '',     -- relative to modelsRoot (quarantine/...)
    created_at            INTEGER NOT NULL,
    updated_at            INTEGER NOT NULL,
    error_message         TEXT NOT NULL DEFAULT ''
);
CREATE INDEX idx_model_operations_stage ON model_operations(stage);
CREATE INDEX idx_model_operations_instance ON model_operations(instance_id);
-- 同一 instance 同一时刻最多一条未完成 op：由应用在 beginOperation 的 IMMEDIATE 事务内检查；
-- 可选部分唯一索引（SQLite >= 3.8）:
-- CREATE UNIQUE INDEX idx_one_active_op_per_instance
--   ON model_operations(instance_id) WHERE stage NOT IN ('DB_COMMITTED','DB_DELETED','FAILED');

-- ===== 6. 默认模型偏好（Resolver 唯一来源；取代 UI/配置文件里的隐式默认） =====
CREATE TABLE model_preferences (
    model_type            TEXT PRIMARY KEY
                          CHECK (model_type IN ('ASR','VAD','ALIGNMENT','DIARIZATION','PUNCTUATION','UNKNOWN')),
    instance_id           TEXT REFERENCES model_instances(instance_id) ON DELETE SET NULL,
    updated_at            INTEGER NOT NULL
);
-- 首次迁移后建议播种 ASR/VAD 默认（仅当对应 READY+enabled 实例存在）；用户可修改。
```

### 3.1 约束/索引说明

- `model_instances.instance_id` 由应用生成，建议 UUIDv4/ULID（128-bit 随机/时间有序均可；实现前统一选择，不能由路径 hash 当身份）。
- `model_instances.status` 只允许状态机枚举；`enabled` 只是用户偏好。`READY + enabled=0` 合法（已校验但不需要），`DISABLED` 应与 `enabled=0` 配对写入；`enabled=1 + CORRUPTED/MISSING/...` 在 DB 允许保留（用户偏好不丢），但 Resolver/Lease 查询必须带 `WHERE status='READY' AND enabled=1`；任何更新状态的 Service 都必须在同一事务写 `error_message`/`updated_at`。这是“禁止推理”的执行层约束，不能只靠 UI 隐藏。
- `UNIQUE(model_id, actual_sha256, local_path)` 防止同描述、同内容、同路径重复实例；同 SHA 不同 modelId 仍允许（不同 descriptor 可指向同一 object，不重复复制文件）。
- `ON DELETE RESTRICT` descriptors↔instances：删除 descriptor 前必须先移除或迁移所有 instances。`model_engine_compatibility` 随 descriptor 删除；preferences 随 instance 删除置 NULL。
- `model_operations` 不设 `instance_id` FK：导入开始时 instance 行尚未存在；删除完成后行已不存在，仍需保留日志用于审计/恢复。`FAILED` 可由重试或恢复转为新 op，不能静默忽略。
- `model_preferences.model_type` 当前只关注 ASR（VAD 由 ASR 关联依赖解析；Alignment 将来扩展）。默认选择失败（偏好实例被禁用/丢失/删除）时 Resolver 返回 `NOT_FOUND`/`INVALID_STATE` 并让 UI 明确提示，不能悄悄用不兼容模型。

## 4. Repository 接口与事务约定（C++）

```cpp
struct IModelRepository {
  virtual ~IModelRepository() = default;
  virtual Result<void> migrate() = 0;                         // PRAGMA user_version 驱动
  virtual Result<std::optional<ModelDescriptor>> getDescriptor(const std::string& modelId) = 0;
  virtual Result<std::optional<ModelInstance>> getInstance(const std::string& instanceId) = 0;
  virtual Result<std::vector<ModelInstance>> listInstances(const ModelQuery&) = 0;
  virtual Result<void> upsertDescriptor(const ModelDescriptor&) = 0;
  virtual Result<void> insertInstance(const ModelInstance&) = 0;
  virtual Result<void> updateInstanceStatus(const std::string& instanceId, ModelStatus status,
                                            const std::string& error, int64_t verifiedAt) = 0;
  virtual Result<void> setEnabled(const std::string& instanceId, bool enabled) = 0;
  virtual Result<void> setPreference(ModelType type, const std::optional<std::string>& instanceId) = 0;
  virtual Result<void> beginOperation(const ModelOperation&) = 0;
  virtual Result<void> advanceOperation(int64_t opId, const std::string& stage,
                                        const std::string& error = {}) = 0;
  virtual Result<std::vector<ModelOperation>> pendingOperations() = 0;
  virtual Result<void> commitImport(const ModelOperation&, const ModelDescriptor&, const ModelInstance&) = 0;
  virtual Result<void> finishDelete(const ModelOperation&) = 0;
  // Engine compatibility CRUD 也放在此接口或独立 IEngineCompatibilityRepository，由实现决定；不要在 UI 直接 SQL。
};
```

- 所有多语句更新使用 `BEGIN IMMEDIATE; ... COMMIT;`；失败 `ROLLBACK` 并映射 `DATABASE_ERROR`/具体 error。禁止在 DB 事务内做耗时哈希/复制/等待。
- `commitImport` 是**唯一**把 IMPORT 从 FILE_COMMITTED 推进到 `model_instances` 可见并置 `DB_COMMITTED` 的 SQL 事务：`INSERT OR IGNORE descriptor` → `INSERT instance(status='READY', enabled=1, last_verified_at=now, actual_size/sha)` → `UPDATE model_operations SET stage='DB_COMMITTED'`；如果写 instance 失败则整个 DB 回滚，保持 FILE_COMMITTED 供 recovery 重试/清理。`enabled` 的首次值由调用方 intent 决定（内置默认 true，普通用户导入可 true）。
- 若 `payload_json` 太大（descriptor 小，正常 < 4KB）无需拆表；不要写源绝对路径之外的个人数据；`source` 可为 `official:<manifest-name>` / `user:<原文件名>`（仅追溯用）。

## 5. 验证缓存（与 v0.6.5.2 兼容）

- v0.6.5.2 Android 实现（`ModelStore.java:110-176`）格式：
  `ELRC-VERIFY-1|sha256|size|mtime|<payload-sha256>\n`，payload 摘要由 `sha256(MAGIC|sha|size|mtime)` 计算；写 `.verified.tmp` → flush+fsync → ATOMIC_MOVE/REPLACE_EXISTING。
- **目标**：把同一格式/算法抽到跨平台 C++ `VerificationCache`（sidecar `<object>.verified` 或 bundled `<path>.verified`）；`ModelValidator::validate` 流程：
  1. stat：不存在 → `FILE_NOT_FOUND`；size 与 descriptor 的 expected size 不一致 → `SIZE_MISMATCH`（不 hash）；
  2. 若 `last_verified_at`/sidecar 与当前文件 size/mtime/sha 完全匹配且 sidecar 摘要正确 → **缓存命中**（不重算大模型 sha）；
  3. 缓存缺失/损坏/版本不符/mtime/size 变化/用户强制验证/导入 recovery 未完成 → 完整流式 SHA-256（64MB 分块、可取消、上报已读字节数/总字节作为真实进度）；
  4. sha 匹配 expected → 写 sidecar 原子缓存并更新 DB `last_verified_at`；不匹配 → `HASH_MISMATCH`/`CORRUPTED`，不得把 status 留 READY；
  5. 没有 expected sha 的用户模型：首次导入必须**自己计算一次** actual_sha 并写入 instance/descriptor（对用户模型以计算值为 instance sha；descriptor expected_sha 可为空），之后按同样缓存规则；未知格式不得仅凭扩展名设为 READY。
- 缓存不是绝对安全：同大小+mtime 的刻意替换可命中；v0.6.6 文档允许这种“性能和完整性折中”，但应在外来可写目录/用户主动“重新验证”时强制全量 SHA；Android `.verified` 旧文件由迁移导入，不重算已有内置模型（复用 v0.6.5.2 成果）。
- 不建议把 cache 内容放进 SQLite（大量模型细粒度 stat 值易陈旧；侧车与文件同目录更自然）。DB 只存 `last_verified_at`；若以后要缓存内容摘要可新增表而非改现有列语义。

## 6. Schema 迁移机制

### 6.1 迁移执行器

```text
open database (create if missing)
  PRAGMA foreign_keys=ON; journal_mode=WAL; synchronous=FULL;
  version = PRAGMA user_version
  verify 0 <= version <= CURRENT_SCHEMA_VERSION
  if version > CURRENT_SCHEMA_VERSION: fail INCOMPATIBLE_RUNTIME (do not modify)
  for m in migrations where m.version > version (升序):
      BEGIN IMMEDIATE
      execute m.sql (可多条语句；不允许 COMMIT/PRAGMA user_version 藏在 SQL 里)
      check integrity/foreign_key_check + schema assertions
      PRAGMA user_version = m.version      -- 只在事务内，成功后随 COMMIT
      COMMIT; 若任何异常 -> ROLLBACK; 当前 user_version 不变
  stamp model_registry_meta('last_migrated_at',...)
```

- `sqlite3_exec` 按语句执行需要自行拆分/或使用 `sqlite3_prepare_v2` 顺序；迁移 SQL 是 compiled-in C++ 字符串数组（`Migration {int version; const char* sql;}`），不依赖 Android assets 文件部署；同时可在 `docs/database/migrations/001_...sql` 保存同源文件便于审查（若建文件，编译时嵌入并校验 hash 一致，避免两份漂移）。
- 迁移失败不破坏旧数据：DML/DDL 都在事务；`SQLITE_FULL/BUSY/IOERR` 返回 `DATABASE_ERROR`，保留旧 `user_version`。打开前可做 `VACUUM INTO backups/registry-pre-vN-<timestamp>.db` 或 `sqlite3_backup` 备份（空间不足时先报告，不硬迁移）。
- 重复启动：`user_version == CURRENT` 时不做任何 DDL/DML 迁移；只运行只读一致性扫描（见 MIGRATION）。
- 现有用户记录：v0.6.6 是首次建库（从 0→1）；后续 1→2/1→3 必须使用 append-only migration，不得重建数据库清数据。
- 数据库损坏恢复策略：`sqlite3_open_v2`/`PRAGMA integrity_check` 失败 → 关闭，把损坏 DB/WAL/SHM 复制到 `quarantine/registry-corrupt-<timestamp>/`，尝试从最近 `backups/registry-pre-*.db` 恢复；无可用备份时创建空 DB 并标 `rebuild_from_files` 由扫描重建（**模型文件不动**），UI 显示“元数据已重建，请核验/重新设置默认”。不能因为 DB 损坏删除任何模型文件。

### 6.2 Migration 版本计划

| user_version | 内容 | 来源 |
|---|---|---|
| 1 | 上述初始 6 表 + 索引（从零安装） | Phase 2 实现 |
| 2 | 预留：engine compatibility 增量/新增字段（如 availability cache）；必须用 ALTER TABLE 兼容旧库 | 后续 |
| 3 | 预留：instance 元数据/校验缓存扩展 | 后续 |
| 更高 | schema_version > CURRENT → 拒绝写入并提示升级应用 | — |

> `PRAGMA user_version` 是 schema 版本唯一事实源；`model_registry_meta` 不得放一个可与之矛盾的自定义 schema 版本。

## 7. 与当前 Android/配置数据的衔接（摘要，详细见 MIGRATION）

- Android `.verified` → 导入为新 cache 命中；`ModelStore` 内置复制成功后 seeded official instance `READY`/`origin=bundled`（实际路径 `files/models/Qwen...`；原 `.bak` 崩溃恢复仍由 Java 完成）。Registry DB 未启用前不改现有复制路径。
- 桌面旧 `resources/models/*` bundled → official descriptors 从 Manifest 生成 + instance `origin='bundled'`；**不复制** 1.5GB Qwen 到 objects；`objects/sha256` 只用于用户导入/非 bundled 的新实例。
- 旧用户单文件（`ggml-*.bin`、`Qwen3...gguf`、单 ONNX 等）→ 扫描/哈希/Inspector 生成 descriptor，再按 MIGRATION 搬迁到 object store；目录型 sherpa/faster-whisper 留在 legacy read-through，不在本版强行对象化。
- 旧 `Config.engine`/`modelDir`：保留文件与字段，新增 `model_preferences` 为默认模型权威；旧 config 仅用于 legacy fallback/migration hint；具体映射见 MIGRATION §2。

## 8. 预留与边界

- **多文件模型**：`model_descriptors`/instances 可将来加 `file_manifest_json` 或子表；v0.6.6 不实施。对象表只增不删；不把目录塞进 SQLite blob。
- **Engine version**：`engine_version_min/max` 存 string（比较逻辑在 Resolver/适配层），不强制 semver DB CHECK；`runtime_requirements_json` 例：`{"platforms":["win32","linux"],"gpu":"optional","min_ram_mb":4096}`，只作可追溯元数据，真正检测由 EngineAdapter 提供。
- **安全/隐私**：只存模型元数据、相对 object key、必要的 bundled/legacy 本地路径、来源描述；不存 SAF URI 权限 token、不存凭据、不存用户音频/文本。来源 URL 仅作为非敏感元数据（可从官方 manifest 拿）。
- **迁移测试**：见 IMPLEMENTATION_PLAN §4；Phase 2 必须至少覆盖 `0→1`、重复打开不重复迁移、`1→future` 模拟失败回滚、旧版本备份保留、损坏 DB 恢复、extra unknown columns/tables 不误删。
