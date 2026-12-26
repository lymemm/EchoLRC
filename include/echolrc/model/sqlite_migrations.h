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

}  // namespace echolrc
