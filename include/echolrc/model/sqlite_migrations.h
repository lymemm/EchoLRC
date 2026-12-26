// EchoLRC v0.6.6 Phase 2 — SQLite schema 迁移核心。
#pragma once

#include <string>
#include <vector>

#include "echolrc/model/model_error.h"

struct sqlite3;

namespace echolrc {

struct SqliteMigration {
    int version = 0;
    std::string sql;
};

// 初始 schema v1（六张表 + 索引/终态保护触发器）。所有平台共用同一组 SQL。
const std::vector<SqliteMigration> &builtinModelRegistryMigrations();
int currentModelRegistrySchemaVersion();

// 读取 PRAGMA user_version；失败返回 DatabaseError。
Result<int> sqliteUserVersion(sqlite3 *db);

// 将 db 从当前 user_version 逐版本迁移到 migrations 中最高版本。
// 每个 migration 独立 BEGIN IMMEDIATE … COMMIT；任何 SQL/完整性检查/设置版本失败则 ROLLBACK，
// 返回 DatabaseError 且 user_version 不变。迁移列表必须从 1 开始连续无重复。
Result<void> runSqliteMigrations(sqlite3 *db, const std::vector<SqliteMigration> &migrations,
                                 int *versionAfter = nullptr);

// v0.6.6 Phase 2 修复：Schema 完整性指纹。
// 对数据库的 sqlite_master（table/index/trigger 的原始定义）与 PRAGMA table_xinfo /
// foreign_key_list / index_list / index_info 的完整结构快照做规范化，再以稳定指纹标识。
// 不是仅比较表名/列名：列类型、NOT NULL、DEFAULT、CHECK、外键、唯一/普通索引、trigger SQL
// 的差异都会改变 fingerprint，恢复/启动时必须与 currentModelRegistrySchemaFingerprint() 完全一致。
// 完整 canonical snapshot（逐字节比较的权威）；fingerprint 只是其稳定诊断 ID。
Result<std::string> sqliteRegistrySchemaSnapshot(sqlite3 *db);
const std::string &currentModelRegistrySchemaSnapshot();
Result<std::string> sqliteRegistrySchemaFingerprint(sqlite3 *db);
const std::string &currentModelRegistrySchemaFingerprint();
// 比较完整 snapshot（不是只比较 FNV 指纹）；不一致返回 DatabaseError。
Result<void> validateSqliteRegistrySchema(sqlite3 *db);

}  // namespace echolrc
