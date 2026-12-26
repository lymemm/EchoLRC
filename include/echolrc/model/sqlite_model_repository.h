// EchoLRC v0.6.6 Phase 2 — ModelRegistry SQLite Repository（六张表的持久化）。
// 本阶段只做领域对象与 SQLite 持久化；不实现文件存储、Lease、Resolver、UI 或模型迁移。
#pragma once

#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "echolrc/model/model_descriptor.h"
#include "echolrc/model/model_error.h"
#include "echolrc/model/model_instance.h"

struct sqlite3;

namespace echolrc {

struct ModelQuery {
    std::string modelId;
    std::optional<ModelIntegrityStatus> integrity;
    std::optional<bool> enabled;
    std::optional<ModelOrigin> origin;
};

struct EngineCompatibility {
    std::string modelId;
    std::string engineId;
    std::string engineVersionMin;
    std::string engineVersionMax;
    std::string runtimeRequirementsJson = "{}";
};

// model_operations：跨文件系统/DB 事务的操作日志（Phase 3 才执行文件阶段；Phase 2 只持久化）。
struct ModelOperation {
    int64_t opId = 0;
    std::string opType;              // IMPORT / DELETE / UPDATE / REBUILD
    std::string instanceId;
    std::string modelId;
    std::string stage;               // IMPORT_STARTED / FILE_STAGED / FILE_COMMITTED / DB_COMMITTED
                                     // DELETE_STARTED / FILE_QUARANTINED / DB_DELETED / FAILED
    std::string payloadJson = "{}";
    std::string stagingPath;
    std::string backupPath;
    std::string quarantinePath;
    std::string objectSha256;
    int64_t createdAt = 0;
    int64_t updatedAt = 0;
    std::string errorMessage;
};

struct ModelPreference {
    ModelType modelType = ModelType::Unknown;
    std::string instanceId;          // 空 = 未设置
    int64_t updatedAt = 0;
};

// 故障注入只供恢复流程测试使用；生产调用使用默认值（不注入故障）。
struct RestoreFaults {
    bool failAfterApply = false;
    bool failDuringRollback = false;  // 用测试确认回滚失败时错误明确且备份保留（不声称原库已恢复）
};

class SqliteModelRepository {
public:
    ~SqliteModelRepository();
    SqliteModelRepository(const SqliteModelRepository &) = delete;
    SqliteModelRepository &operator=(const SqliteModelRepository &) = delete;
    SqliteModelRepository(SqliteModelRepository &&) = delete;
    SqliteModelRepository &operator=(SqliteModelRepository &&) = delete;

    // 打开真实文件数据库（UTF-8 路径；包含 :memory: 支持，但正式测试使用临时文件数据库）。
    // 自动设置 PRAGMA foreign_keys=ON、journal_mode=WAL、synchronous=FULL、busy_timeout=5000，
    // 创建缺失的 DB 文件并运行内建迁移（user_version 必须为 0 或 1）。
    static Result<std::unique_ptr<SqliteModelRepository>> open(const std::string &databasePath);

    const std::string &databasePath() const { return databasePath_; }
    Result<int> schemaVersion() const;
    Result<void> integrityCheck() const;
    // 完整 Schema 指纹（sqlite_master + PRAGMA 结构快照）与当前内建 v1 相同才返回成功。
    Result<std::string> schemaFingerprint() const;

    // descriptors
    Result<void> saveDescriptor(const ModelDescriptor &descriptor);
    Result<std::optional<ModelDescriptor>> getDescriptor(const std::string &modelId) const;
    Result<std::vector<ModelDescriptor>> listDescriptors() const;
    Result<void> eraseDescriptor(const std::string &modelId);

    // instances
    Result<void> insertInstance(const ModelInstance &instance);
    Result<std::optional<ModelInstance>> getInstance(const std::string &instanceId) const;
    Result<std::vector<ModelInstance>> listInstances(const ModelQuery &query = {}) const;
    Result<void> updateInstance(const ModelInstance &instance);
    Result<void> setInstanceEnabled(const std::string &instanceId, bool enabled);
    Result<void> updateInstanceIntegrity(const std::string &instanceId, ModelIntegrityStatus integrity,
                                         const std::string &errorMessage, int64_t verifiedAt);
    Result<void> eraseInstance(const std::string &instanceId);

    // engine compatibility
    Result<void> upsertEngineCompatibility(const EngineCompatibility &compatibility);
    Result<std::vector<EngineCompatibility>> listEngineCompatibility(const std::string &modelId) const;
    Result<void> eraseEngineCompatibility(const std::string &modelId, const std::string &engineId);

    // meta
    Result<void> setMeta(const std::string &key, const std::string &value);
    Result<std::optional<std::string>> getMeta(const std::string &key) const;
    Result<void> eraseMeta(const std::string &key);

    // operations journal（Phase 2 仅持久化/查询；不在这里自动执行恢复）
    Result<int64_t> insertOperation(const ModelOperation &operation);
    Result<std::optional<ModelOperation>> getOperation(int64_t opId) const;
    Result<std::vector<ModelOperation>> listOperations() const;
    Result<void> updateOperation(const ModelOperation &operation);
    Result<void> eraseOperation(int64_t opId);

    // Phase 3: 单 SQLite 事务把已验证的 import 变为 READY 实例并置 operation=DB_COMMITTED。
    Result<void> commitImportOperation(const ModelDescriptor &descriptor, const ModelInstance &instance, int64_t opId);
    // Phase 3: 单 SQLite 事务删除 instance 引用并置 operation=DB_DELETED（quarantine 完成后/共享引用删除）。
    Result<void> finishDeleteOperation(int64_t opId, const std::string &instanceId);

    // preferences / default model
    Result<void> setPreference(ModelType modelType, const std::string &instanceId, int64_t updatedAt = 0);
    Result<std::optional<ModelPreference>> getPreference(ModelType modelType) const;
    Result<void> erasePreference(ModelType modelType);

    // 在线 SQLite backup API；备份完成前执行 integrity_check，失败返回 DatabaseError。
    Result<void> backupTo(const std::string &destinationPath) const;
    // 验证备份完整性/兼容性/migration 都在临时 DB 上完成；通过后才替换 live DB。
    // 替换失败或最终校验失败则用改前安全快照回滚；失败时原库保持/恢复，绝不先覆盖再检查版本。
    Result<void> restoreFromBackup(const std::string &backupPath, const RestoreFaults &faults = {});

private:
    SqliteModelRepository(sqlite3 *db, std::string databasePath);
    sqlite3 *db_ = nullptr;
    std::string databasePath_;
    mutable std::recursive_mutex mutex_;
};

}  // namespace echolrc
