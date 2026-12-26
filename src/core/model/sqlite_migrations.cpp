// EchoLRC v0.6.6 Phase 2 — ModelRegistry SQLite schema v1 / migration runner.
#include "echolrc/model/sqlite_migrations.h"

#include <sqlite3.h>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

namespace echolrc {
namespace {

std::string columnText(sqlite3_stmt *stmt, int column) {
    const unsigned char *text = sqlite3_column_text(stmt, column);
    return text ? std::string(reinterpret_cast<const char *>(text)) : std::string();
}

// sqlite3_exec 会执行以分号分隔的多条 SQL；这里只用于常量 schema/migration SQL。
int execSql(sqlite3 *db, const std::string &sql, std::string *error) {
    char *message = nullptr;
    const int rc = sqlite3_exec(db, sql.c_str(), nullptr, nullptr, &message);
    if (rc != SQLITE_OK && error) *error = message ? std::string(message) : std::string(sqlite3_errmsg(db));
    if (message) sqlite3_free(message);
    return rc;
}

bool integrityOk(sqlite3 *db, std::string *error) {
    sqlite3_stmt *stmt = nullptr;
    if (sqlite3_prepare_v2(db, "PRAGMA integrity_check", -1, &stmt, nullptr) != SQLITE_OK) {
        if (error) *error = sqlite3_errmsg(db);
        return false;
    }
    bool ok = false;
    bool any = false;
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        any = true;
        if (columnText(stmt, 0) != "ok") {
            if (error) *error = "integrity_check: " + columnText(stmt, 0);
            ok = false;
            break;
        }
        ok = true;
    }
    sqlite3_finalize(stmt);
    return any && ok;
}

bool foreignKeysOk(sqlite3 *db, std::string *error) {
    sqlite3_stmt *stmt = nullptr;
    if (sqlite3_prepare_v2(db, "PRAGMA foreign_key_check", -1, &stmt, nullptr) != SQLITE_OK) {
        if (error) *error = sqlite3_errmsg(db);
        return false;
    }
    const int rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW) {
        if (error) *error = "foreign_key_check reported a violation";
        sqlite3_finalize(stmt);
        return false;
    }
    sqlite3_finalize(stmt);
    return rc == SQLITE_DONE;
}

const char *kSchemaV1 = R"SQL(
CREATE TABLE model_descriptors (
    id                  TEXT PRIMARY KEY CHECK (length(id) > 0 AND length(id) <= 128),
    name                TEXT NOT NULL CHECK (length(name) > 0),
    version             TEXT NOT NULL DEFAULT '',
    format              TEXT NOT NULL CHECK (format IN ('UNKNOWN','GGUF','ONNX','WHISPER_GGML','SAFETENSORS','CT2_DIRECTORY')),
    model_type          TEXT NOT NULL CHECK (model_type IN ('ASR','VAD','ALIGNMENT','DIARIZATION','PUNCTUATION','UNKNOWN')),
    architecture        TEXT NOT NULL DEFAULT '',
    languages_json      TEXT NOT NULL DEFAULT '[]',
    capabilities_json   TEXT NOT NULL DEFAULT '{}',
    expected_size_bytes INTEGER NOT NULL DEFAULT 0 CHECK (expected_size_bytes >= 0),
    expected_sha256     TEXT NOT NULL DEFAULT '',
    source              TEXT NOT NULL DEFAULT 'user',
    description         TEXT NOT NULL DEFAULT '',
    created_at          INTEGER NOT NULL,
    updated_at          INTEGER NOT NULL
);

CREATE TABLE model_instances (
    instance_id         TEXT PRIMARY KEY CHECK (length(instance_id) > 0),
    model_id            TEXT NOT NULL REFERENCES model_descriptors(id) ON DELETE RESTRICT,
    local_path          TEXT NOT NULL CHECK (length(local_path) > 0),
    actual_size_bytes   INTEGER NOT NULL DEFAULT 0 CHECK (actual_size_bytes >= 0),
    actual_sha256       TEXT NOT NULL DEFAULT '',
    integrity           TEXT NOT NULL CHECK (integrity IN ('VERIFYING','READY','CORRUPTED','INCOMPATIBLE','MISSING','ERROR')),
    enabled             INTEGER NOT NULL DEFAULT 0 CHECK (enabled IN (0,1)),
    origin              TEXT NOT NULL DEFAULT 'imported' CHECK (origin IN ('bundled','imported','legacy')),
    error_message       TEXT NOT NULL DEFAULT '',
    imported_at         INTEGER NOT NULL DEFAULT 0 CHECK (imported_at >= 0),
    last_verified_at    INTEGER NOT NULL DEFAULT 0 CHECK (last_verified_at >= 0),
    updated_at          INTEGER NOT NULL DEFAULT 0,
    CHECK (integrity != 'READY' OR (actual_size_bytes > 0 AND length(actual_sha256) = 64)),
    CHECK (origin != 'imported' OR (local_path LIKE 'objects/sha256/%' AND instr(local_path, '..') = 0)),
    UNIQUE (model_id, actual_sha256, local_path)
);
CREATE INDEX idx_model_instances_model ON model_instances(model_id);
CREATE INDEX idx_model_instances_integrity ON model_instances(integrity);

CREATE TABLE model_engine_compatibility (
    model_id                  TEXT NOT NULL REFERENCES model_descriptors(id) ON DELETE CASCADE,
    engine_id                 TEXT NOT NULL CHECK (length(engine_id) > 0),
    engine_version_min        TEXT NOT NULL DEFAULT '',
    engine_version_max        TEXT NOT NULL DEFAULT '',
    runtime_requirements_json TEXT NOT NULL DEFAULT '{}',
    PRIMARY KEY (model_id, engine_id)
);
CREATE INDEX idx_model_engine_compat_engine ON model_engine_compatibility(engine_id);

CREATE TABLE model_registry_meta (
    key    TEXT PRIMARY KEY CHECK (length(key) > 0),
    value  TEXT NOT NULL
);

CREATE TABLE model_operations (
    op_id            INTEGER PRIMARY KEY AUTOINCREMENT,
    op_type          TEXT NOT NULL CHECK (op_type IN ('IMPORT','DELETE','UPDATE','REBUILD')),
    instance_id      TEXT NOT NULL CHECK (length(instance_id) > 0),
    model_id         TEXT NOT NULL DEFAULT '',
    stage            TEXT NOT NULL CHECK (stage IN ('IMPORT_STARTED','FILE_STAGED','FILE_COMMITTED','DB_COMMITTED',
                                                    'DELETE_STARTED','FILE_QUARANTINED','DB_DELETED','FAILED')),
    payload_json     TEXT NOT NULL DEFAULT '{}',
    staging_path     TEXT NOT NULL DEFAULT '',
    backup_path      TEXT NOT NULL DEFAULT '',
    quarantine_path  TEXT NOT NULL DEFAULT '',
    object_sha256    TEXT NOT NULL DEFAULT '',
    created_at       INTEGER NOT NULL,
    updated_at       INTEGER NOT NULL,
    error_message    TEXT NOT NULL DEFAULT ''
);
CREATE INDEX idx_model_operations_stage ON model_operations(stage);
CREATE INDEX idx_model_operations_instance ON model_operations(instance_id);
CREATE INDEX idx_model_operations_object ON model_operations(object_sha256);
CREATE TRIGGER model_operations_terminal_immutable
BEFORE UPDATE ON model_operations
WHEN OLD.stage IN ('DB_COMMITTED','DB_DELETED','FAILED')
BEGIN
    SELECT RAISE(ABORT, 'model_operations terminal record is immutable; create a new operation to retry');
END;
CREATE TRIGGER model_operations_terminal_delete_immutable
BEFORE DELETE ON model_operations
WHEN OLD.stage IN ('DB_COMMITTED','DB_DELETED','FAILED')
BEGIN
    SELECT RAISE(ABORT, 'model_operations terminal record is immutable; controlled purge required');
END;

CREATE TABLE model_preferences (
    model_type   TEXT PRIMARY KEY CHECK (model_type IN ('ASR','VAD','ALIGNMENT','DIARIZATION','PUNCTUATION','UNKNOWN')),
    instance_id  TEXT REFERENCES model_instances(instance_id) ON DELETE SET NULL,
    updated_at   INTEGER NOT NULL
);
)SQL";

std::string columnValueOrNull(sqlite3_stmt *stmt, int column) {
    if (sqlite3_column_type(stmt, column) == SQLITE_NULL) return "<NULL>";
    const unsigned char *text = sqlite3_column_text(stmt, column);
    return text ? std::string(reinterpret_cast<const char *>(text)) : std::string();
}

std::string normalizeSchemaSql(const std::string &sql) {
    std::string out;
    bool pendingSpace = false;
    for (unsigned char c : sql) {
        if (std::isspace(c)) { pendingSpace = true; continue; }
        if (pendingSpace && !out.empty()) out.push_back(' ');
        pendingSpace = false;
        out.push_back(static_cast<char>(c));
    }
    return out;
}

std::string quoteSqlIdentifier(const std::string &name) {
    std::string out = "\"";
    for (char c : name) { if (c == '"') out += "\"\""; else out.push_back(c); }
    out += "\"";
    return out;
}

bool collectPragmaLines(sqlite3 *db, const std::string &sql, std::vector<std::string> *lines, std::string *error) {
    sqlite3_stmt *stmt = nullptr;
    if (sqlite3_prepare_v2(db, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
        if (error) *error = sqlite3_errmsg(db);
        return false;
    }
    const int columns = sqlite3_column_count(stmt);
    int rc = SQLITE_OK;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        std::string line;
        for (int i = 0; i < columns; ++i) {
            if (i) line.push_back('|');
            line += columnValueOrNull(stmt, i);
        }
        lines->push_back(std::move(line));
    }
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) { if (error) *error = sqlite3_errmsg(db); return false; }
    return true;
}

std::string schemaFingerprintFromSnapshot(const std::string &snapshot) {
    // FNV-1a 64 仅用于稳定的诊断 ID；真正的校验是对完整 canonical snapshot 做逐字节相等比较。
    std::uint64_t h = 1469598103934665603ULL;
    for (unsigned char c : snapshot) { h ^= c; h *= 1099511628211ULL; }
    char buf[96];
    std::snprintf(buf, sizeof(buf), "fnv1a64:%016llx:len:%zu", static_cast<unsigned long long>(h), snapshot.size());
    return std::string(buf);
}

Result<std::string> buildSchemaSnapshot(sqlite3 *db) {
    if (!db) return Result<std::string>::failure(ModelErrorCode::DatabaseError, "schema snapshot: null database");
    std::string snapshot;
    std::string err;

    // 1) sqlite_master 的完整原始定义：表/显式索引/trigger 的 SQL（含 CHECK、FK、DEFAULT、UNIQUE、trigger 实现）。
    sqlite3_stmt *stmt = nullptr;
    const char *objectsSql = "SELECT type,name,tbl_name,sql FROM sqlite_master "
                             "WHERE sql IS NOT NULL AND name NOT LIKE 'sqlite_%' ORDER BY type,name";
    if (sqlite3_prepare_v2(db, objectsSql, -1, &stmt, nullptr) != SQLITE_OK)
        return Result<std::string>::failure(ModelErrorCode::DatabaseError, sqlite3_errmsg(db));
    int rc = SQLITE_OK;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        snapshot += "object|";
        snapshot += columnText(stmt, 0) + "|" + columnText(stmt, 1) + "|" + columnText(stmt, 2) + "|";
        snapshot += normalizeSchemaSql(columnText(stmt, 3)) + "\n";
    }
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) return Result<std::string>::failure(ModelErrorCode::DatabaseError, sqlite3_errmsg(db));

    // 2) PRAGMA 结构化快照：列类型/约束/default/PK、外键、索引（含 autoindex）。
    std::vector<std::string> tables;
    if (sqlite3_prepare_v2(db, "SELECT name FROM sqlite_master WHERE type='table' AND sql IS NOT NULL AND name NOT LIKE 'sqlite_%' ORDER BY name", -1, &stmt, nullptr) != SQLITE_OK)
        return Result<std::string>::failure(ModelErrorCode::DatabaseError, sqlite3_errmsg(db));
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) tables.push_back(columnText(stmt, 0));
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) return Result<std::string>::failure(ModelErrorCode::DatabaseError, sqlite3_errmsg(db));

    for (const auto &table : tables) {
        const std::string quoted = quoteSqlIdentifier(table);
        snapshot += "table|" + table + "\n";

        std::vector<std::string> lines;
        if (!collectPragmaLines(db, "PRAGMA table_xinfo(" + quoted + ")", &lines, &err))
            return Result<std::string>::failure(ModelErrorCode::DatabaseError, err);
        std::sort(lines.begin(), lines.end());
        for (const auto &line : lines) snapshot += "column|" + table + "|" + line + "\n";

        lines.clear();
        if (!collectPragmaLines(db, "PRAGMA foreign_key_list(" + quoted + ")", &lines, &err))
            return Result<std::string>::failure(ModelErrorCode::DatabaseError, err);
        std::sort(lines.begin(), lines.end());
        for (const auto &line : lines) snapshot += "fk|" + table + "|" + line + "\n";

        std::vector<std::string> indexLines;
        if (!collectPragmaLines(db, "PRAGMA index_list(" + quoted + ")", &indexLines, &err))
            return Result<std::string>::failure(ModelErrorCode::DatabaseError, err);
        std::sort(indexLines.begin(), indexLines.end());
        for (const auto &indexLine : indexLines) {
            snapshot += "index|" + table + "|" + indexLine + "\n";
            // index_list columns: seq|name|unique|origin|partial
            const std::string::size_type p1 = indexLine.find('|');
            const std::string::size_type p2 = p1 == std::string::npos ? p1 : indexLine.find('|', p1 + 1);
            if (p1 == std::string::npos || p2 == std::string::npos) continue;
            const std::string indexName = indexLine.substr(p1 + 1, p2 - p1 - 1);
            lines.clear();
            if (!collectPragmaLines(db, "PRAGMA index_info(" + quoteSqlIdentifier(indexName) + ")", &lines, &err))
                return Result<std::string>::failure(ModelErrorCode::DatabaseError, err);
            std::sort(lines.begin(), lines.end());
            for (const auto &line : lines) snapshot += "index_column|" + table + "|" + indexName + "|" + line + "\n";
        }
    }
    return Result<std::string>::success(std::move(snapshot));
}

}  // namespace

const std::vector<SqliteMigration> &builtinModelRegistryMigrations() {
    static const std::vector<SqliteMigration> migrations = {
        SqliteMigration{1, std::string(kSchemaV1)},
    };
    return migrations;
}

int currentModelRegistrySchemaVersion() {
    const auto &m = builtinModelRegistryMigrations();
    return m.empty() ? 0 : m.back().version;
}

Result<int> sqliteUserVersion(sqlite3 *db) {
    if (!db) return Result<int>::failure(ModelErrorCode::DatabaseError, "sqlite database handle is null");
    sqlite3_stmt *stmt = nullptr;
    if (sqlite3_prepare_v2(db, "PRAGMA user_version", -1, &stmt, nullptr) != SQLITE_OK) {
        return Result<int>::failure(ModelErrorCode::DatabaseError, sqlite3_errmsg(db));
    }
    int version = 0;
    if (sqlite3_step(stmt) == SQLITE_ROW) version = sqlite3_column_int(stmt, 0);
    sqlite3_finalize(stmt);
    return Result<int>::success(version);
}

Result<void> runSqliteMigrations(sqlite3 *db, const std::vector<SqliteMigration> &migrations, int *versionAfter) {
    if (!db) return Result<void>::failure(ModelErrorCode::DatabaseError, "sqlite database handle is null");
    if (migrations.empty()) return Result<void>::failure(ModelErrorCode::DatabaseError, "no migrations supplied");

    std::vector<SqliteMigration> ordered = migrations;
    std::sort(ordered.begin(), ordered.end(), [](const SqliteMigration &a, const SqliteMigration &b) { return a.version < b.version; });
    int expected = 1;
    for (const auto &m : ordered) {
        if (m.version != expected || m.sql.empty()) {
            return Result<void>::failure(ModelErrorCode::DatabaseError,
                                         "migrations must be non-empty and sequential starting at 1; unexpected version " + std::to_string(m.version));
        }
        ++expected;
    }

    const Result<int> current = sqliteUserVersion(db);
    if (!current.ok) return Result<void>::failure(current.error.code, current.error.message);
    const int maxVersion = ordered.back().version;
    if (current.value > maxVersion) {
        return Result<void>::failure(ModelErrorCode::IncompatibleRuntime,
                                     "database schema user_version " + std::to_string(current.value) +
                                         " is newer than supported " + std::to_string(maxVersion));
    }

    int currentVersion = current.value;
    for (const auto &m : ordered) {
        if (m.version <= currentVersion) continue;
        if (m.version != currentVersion + 1) {
            return Result<void>::failure(ModelErrorCode::DatabaseError,
                                         "missing migration " + std::to_string(currentVersion + 1) +
                                             " before " + std::to_string(m.version));
        }
        std::string err;
        if (execSql(db, "BEGIN IMMEDIATE", &err) != SQLITE_OK) {
            return Result<void>::failure(ModelErrorCode::DatabaseError, "BEGIN IMMEDIATE failed: " + err);
        }
        bool success = true;
        if (execSql(db, m.sql, &err) != SQLITE_OK) success = false;
        if (success && !integrityOk(db, &err)) success = false;
        if (success && !foreignKeysOk(db, &err)) success = false;
        if (success) {
            // PRAGMA user_version 不能用参数绑定；版本来自已校验的整数 migration 列表。
            if (execSql(db, "PRAGMA user_version = " + std::to_string(m.version), &err) != SQLITE_OK) success = false;
        }
        if (!success) {
            std::string rollbackError;
            execSql(db, "ROLLBACK", &rollbackError);
            return Result<void>::failure(ModelErrorCode::DatabaseError,
                                         "migration v" + std::to_string(m.version) + " failed and rolled back: " + err);
        }
        if (execSql(db, "COMMIT", &err) != SQLITE_OK) {
            std::string rollbackError;
            execSql(db, "ROLLBACK", &rollbackError);
            return Result<void>::failure(ModelErrorCode::DatabaseError, "migration COMMIT failed: " + err);
        }
        currentVersion = m.version;
    }
    if (versionAfter) *versionAfter = currentVersion;
    return Result<void>::success();
}

Result<std::string> sqliteRegistrySchemaSnapshot(sqlite3 *db) {
    return buildSchemaSnapshot(db);
}

const std::string &currentModelRegistrySchemaSnapshot() {
    static const std::string expected = []() {
        sqlite3 *reference = nullptr;
        if (sqlite3_open_v2(":memory:", &reference, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX, nullptr) != SQLITE_OK) {
            if (reference) sqlite3_close_v2(reference);
            return std::string("unavailable:reference-open-failed");
        }
        const Result<void> migrated = runSqliteMigrations(reference, builtinModelRegistryMigrations());
        Result<std::string> snapshot = migrated.ok ? buildSchemaSnapshot(reference)
                                                   : Result<std::string>::failure(migrated.error.code, migrated.error.message);
        sqlite3_close_v2(reference);
        if (!snapshot.ok) return std::string("unavailable:") + snapshot.error.message;
        return snapshot.value;
    }();
    return expected;
}

Result<std::string> sqliteRegistrySchemaFingerprint(sqlite3 *db) {
    Result<std::string> snapshot = sqliteRegistrySchemaSnapshot(db);
    if (!snapshot.ok) return snapshot;
    return Result<std::string>::success(schemaFingerprintFromSnapshot(snapshot.value));
}

const std::string &currentModelRegistrySchemaFingerprint() {
    static const std::string fingerprint = []() {
        const std::string &snapshot = currentModelRegistrySchemaSnapshot();
        if (snapshot.rfind("unavailable:", 0) == 0) return snapshot;
        return schemaFingerprintFromSnapshot(snapshot);
    }();
    return fingerprint;
}

Result<void> validateSqliteRegistrySchema(sqlite3 *db) {
    // v0.6.6 Phase 2 fix3：比较完整 canonical Schema Snapshot（逐字节），不是只比较 FNV-1a 诊断指纹。
    // FNV-1a 无密码学抗碰撞保证，只能用于日志/UI；即使人为构造出相同指纹，snapshot 不同仍必须拒绝。
    Result<std::string> actual = sqliteRegistrySchemaSnapshot(db);
    if (!actual.ok) return Result<void>::failure(actual.error.code, "schema snapshot failed: " + actual.error.message);
    const std::string &expected = currentModelRegistrySchemaSnapshot();
    if (expected.rfind("unavailable:", 0) == 0) {
        return Result<void>::failure(ModelErrorCode::DatabaseError, "cannot compute expected schema snapshot: " + expected);
    }
    if (actual.value != expected) {
        const std::string actualFp = schemaFingerprintFromSnapshot(actual.value);
        const std::string expectedFp = schemaFingerprintFromSnapshot(expected);
        return Result<void>::failure(ModelErrorCode::DatabaseError,
                                     "schema fingerprint mismatch (full snapshot differs): expected " + expectedFp +
                                         ", actual " + actualFp);
    }
    return Result<void>::success();
}
}  // namespace echolrc
