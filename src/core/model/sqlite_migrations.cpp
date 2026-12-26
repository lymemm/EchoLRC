// EchoLRC v0.6.6 Phase 2 — ModelRegistry SQLite schema v1 / migration runner.
#include "echolrc/model/sqlite_migrations.h"

#include <sqlite3.h>

#include <algorithm>
#include <cstdint>
#include <string>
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

}  // namespace echolrc
