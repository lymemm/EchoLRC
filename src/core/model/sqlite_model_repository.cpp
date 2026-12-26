// EchoLRC v0.6.6 Phase 2 — SqliteModelRepository 实现（仅元数据/操作日志；不含文件复制/Lease/Resolver）。
#include "echolrc/model/sqlite_model_repository.h"

#include "echolrc/model/sqlite_migrations.h"
#include "nlohmann/json.hpp"

#include <sqlite3.h>

#include <chrono>
#include <filesystem>
#include <mutex>
#include <string>
#include <atomic>
#include <initializer_list>
#include <system_error>
#include <utility>

namespace echolrc {
namespace {

using json = nlohmann::json;
namespace fs = std::filesystem;

std::string lowerAscii(std::string text) {
    for (char &c : text) if (c >= 'A' && c <= 'F') c = static_cast<char>(c - 'A' + 'a');
    return text;
}

int64_t nowMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

Result<void> dbError(sqlite3 *db, const std::string &prefix) {
    return Result<void>::failure(ModelErrorCode::DatabaseError,
                                 prefix + ": " + (db ? sqlite3_errmsg(db) : "null database handle"));
}

Result<void> bindText(sqlite3_stmt *stmt, int index, const std::string &value) {
    const int rc = sqlite3_bind_text(stmt, index, value.c_str(), static_cast<int>(value.size()), SQLITE_TRANSIENT);
    if (rc != SQLITE_OK) return Result<void>::failure(ModelErrorCode::DatabaseError, "sqlite3_bind_text failed");
    return Result<void>::success();
}

// 统一参数绑定器：每一个参数绑定失败都会令 ok=false，调用方必须在第一步后检查并返回 DatabaseError。
// 避免 sqlite3_bind_* 失败后继续 sqlite3_step 产生 NULL/默认值等静默语义。
struct Binder {
    sqlite3_stmt *stmt = nullptr;
    int index = 1;
    bool ok = true;
    explicit Binder(sqlite3_stmt *s) : stmt(s) {}
    Binder &text(const std::string &value) {
        if (ok && sqlite3_bind_text(stmt, index, value.c_str(), static_cast<int>(value.size()), SQLITE_TRANSIENT) != SQLITE_OK) ok = false;
        ++index;
        return *this;
    }
    Binder &integer(int value) {
        if (ok && sqlite3_bind_int(stmt, index, value) != SQLITE_OK) ok = false;
        ++index;
        return *this;
    }
    Binder &i64(int64_t value) {
        if (ok && sqlite3_bind_int64(stmt, index, static_cast<sqlite3_int64>(value)) != SQLITE_OK) ok = false;
        ++index;
        return *this;
    }
};

std::string columnText(sqlite3_stmt *stmt, int column) {
    const unsigned char *text = sqlite3_column_text(stmt, column);
    return text ? std::string(reinterpret_cast<const char *>(text)) : std::string();
}

bool columnInt64(sqlite3_stmt *stmt, int column, int64_t *out) {
    if (!out || sqlite3_column_type(stmt, column) == SQLITE_NULL) return false;
    *out = sqlite3_column_int64(stmt, column);
    return true;
}

bool columnUint64(sqlite3_stmt *stmt, int column, uint64_t *out) {
    int64_t value = 0;
    if (!out || !columnInt64(stmt, column, &value) || value < 0) return false;
    *out = static_cast<uint64_t>(value);
    return true;
}

std::string capabilityJson(const ModelCapabilities &c) {
    json j;
    j["supportsTranscription"] = c.supportsTranscription;
    j["supportsTranslation"] = c.supportsTranslation;
    j["timestampCapability"] = timestampCapabilityName(c.timestampCapability);
    j["supportsStreaming"] = c.supportsStreaming;
    j["supportsSpeakerDiarization"] = c.supportsSpeakerDiarization;
    j["supportsLongAudioNative"] = c.supportsLongAudioNative;
    return j.dump();
}

bool capabilitiesFromJson(const std::string &text, ModelCapabilities *out) {
    try {
        const json j = json::parse(text);
        if (!j.is_object()) return false;
        ModelCapabilities c;
        c.supportsTranscription = j.value("supportsTranscription", false);
        c.supportsTranslation = j.value("supportsTranslation", false);
        const std::string ts = j.value("timestampCapability", std::string("NONE"));
        if (!parseTimestampCapability(ts, &c.timestampCapability)) return false;
        c.supportsStreaming = j.value("supportsStreaming", false);
        c.supportsSpeakerDiarization = j.value("supportsSpeakerDiarization", false);
        c.supportsLongAudioNative = j.value("supportsLongAudioNative", false);
        *out = c;
        return true;
    } catch (...) {
        return false;
    }
}

std::string languagesJson(const std::vector<std::string> &languages) {
    return json(languages).dump();
}

bool languagesFromJson(const std::string &text, std::vector<std::string> *out) {
    try {
        const json j = json::parse(text);
        if (!j.is_array()) return false;
        std::vector<std::string> languages;
        for (const auto &v : j) {
            if (!v.is_string()) return false;
            languages.push_back(v.get<std::string>());
        }
        *out = std::move(languages);
        return true;
    } catch (...) {
        return false;
    }
}

const char *kDescriptorCols =
    "id,name,version,format,model_type,architecture,languages_json,capabilities_json,"
    "expected_size_bytes,expected_sha256,source,description";

const char *kInstanceCols =
    "instance_id,model_id,local_path,actual_size_bytes,actual_sha256,integrity,enabled,origin,"
    "error_message,imported_at,last_verified_at";

const char *kOperationCols =
    "op_id,op_type,instance_id,model_id,stage,payload_json,staging_path,backup_path,quarantine_path,"
    "object_sha256,created_at,updated_at,error_message";

bool readDescriptorRow(sqlite3_stmt *stmt, ModelDescriptor *out, std::string *error) {
    ModelDescriptor d;
    d.id = columnText(stmt, 0);
    d.name = columnText(stmt, 1);
    d.version = columnText(stmt, 2);
    if (!parseModelFormat(columnText(stmt, 3), &d.format)) { *error = "stored descriptor has invalid format"; return false; }
    if (!parseModelType(columnText(stmt, 4), &d.modelType)) { *error = "stored descriptor has invalid model_type"; return false; }
    d.architecture = columnText(stmt, 5);
    if (!languagesFromJson(columnText(stmt, 6), &d.languages)) { *error = "stored descriptor has invalid languages_json"; return false; }
    if (!capabilitiesFromJson(columnText(stmt, 7), &d.capabilities)) { *error = "stored descriptor has invalid capabilities_json"; return false; }
    if (!columnUint64(stmt, 8, &d.sizeBytes)) { *error = "stored descriptor has invalid expected_size_bytes"; return false; }
    d.sha256 = columnText(stmt, 9);
    d.source = columnText(stmt, 10);
    d.description = columnText(stmt, 11);
    const Result<void> valid = validateModelDescriptor(d);
    if (!valid.ok) { *error = "stored descriptor failed domain validation: " + valid.error.message; return false; }
    *out = std::move(d);
    return true;
}

bool readInstanceRow(sqlite3_stmt *stmt, ModelInstance *out, std::string *error) {
    ModelInstance i;
    i.instanceId = columnText(stmt, 0);
    i.modelId = columnText(stmt, 1);
    i.localPath = columnText(stmt, 2);
    if (!columnUint64(stmt, 3, &i.actualSizeBytes)) { *error = "stored instance has invalid actual_size_bytes"; return false; }
    i.actualSha256 = columnText(stmt, 4);
    if (!parseModelIntegrityStatus(columnText(stmt, 5), &i.integrity)) { *error = "stored instance has invalid integrity"; return false; }
    i.enabled = sqlite3_column_int(stmt, 6) != 0;
    if (!parseModelOrigin(columnText(stmt, 7), &i.origin)) { *error = "stored instance has invalid origin"; return false; }
    i.errorMessage = columnText(stmt, 8);
    int64_t imported = 0, verified = 0;
    if (!columnInt64(stmt, 9, &imported) || !columnInt64(stmt, 10, &verified)) { *error = "stored instance has invalid timestamps"; return false; }
    i.importedAt = imported;
    i.lastVerifiedAt = verified;
    const Result<void> valid = validateModelInstance(i);
    if (!valid.ok) { *error = "stored instance failed domain validation: " + valid.error.message; return false; }
    *out = std::move(i);
    return true;
}

bool readOperationRow(sqlite3_stmt *stmt, ModelOperation *out, std::string *error) {
    ModelOperation o;
    o.opId = sqlite3_column_int64(stmt, 0);
    o.opType = columnText(stmt, 1);
    o.instanceId = columnText(stmt, 2);
    o.modelId = columnText(stmt, 3);
    o.stage = columnText(stmt, 4);
    o.payloadJson = columnText(stmt, 5);
    o.stagingPath = columnText(stmt, 6);
    o.backupPath = columnText(stmt, 7);
    o.quarantinePath = columnText(stmt, 8);
    o.objectSha256 = columnText(stmt, 9);
    int64_t created = 0, updated = 0;
    if (!columnInt64(stmt, 10, &created) || !columnInt64(stmt, 11, &updated)) { *error = "stored operation has invalid timestamps"; return false; }
    o.createdAt = created;
    o.updatedAt = updated;
    o.errorMessage = columnText(stmt, 12);
    *out = std::move(o);
    return true;
}

bool checkIntegrity(sqlite3 *db, std::string *error) {
    sqlite3_stmt *stmt = nullptr;
    if (sqlite3_prepare_v2(db, "PRAGMA integrity_check", -1, &stmt, nullptr) != SQLITE_OK) {
        if (error) *error = sqlite3_errmsg(db);
        return false;
    }
    bool any = false, ok = true;
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        any = true;
        if (columnText(stmt, 0) != "ok") { ok = false; if (error) *error = columnText(stmt, 0); break; }
    }
    sqlite3_finalize(stmt);
    if (!ok) return false;
    if (!any) { if (error) *error = "PRAGMA integrity_check returned no rows"; return false; }
    if (sqlite3_prepare_v2(db, "PRAGMA foreign_key_check", -1, &stmt, nullptr) != SQLITE_OK) {
        if (error) *error = sqlite3_errmsg(db);
        return false;
    }
    const int rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW) { if (error) *error = "PRAGMA foreign_key_check reported a violation"; ok = false; }
    sqlite3_finalize(stmt);
    return ok && (rc == SQLITE_DONE || rc == SQLITE_ROW);
}

bool backupConnection(sqlite3 *destinationDb, sqlite3 *sourceDb, std::string *error) {
    sqlite3_backup *backup = sqlite3_backup_init(destinationDb, "main", sourceDb, "main");
    if (!backup) {
        if (error) *error = destinationDb ? sqlite3_errmsg(destinationDb) : "backup init failed";
        return false;
    }
    const int stepRc = sqlite3_backup_step(backup, -1);
    const int finishRc = sqlite3_backup_finish(backup);
    if (stepRc != SQLITE_DONE || finishRc != SQLITE_OK) {
        if (error) *error = destinationDb ? sqlite3_errmsg(destinationDb) : "backup failed";
        return false;
    }
    return true;
}

bool validateRegistrySchema(sqlite3 *db, std::string *error) {
    const Result<void> result = validateSqliteRegistrySchema(db);
    if (!result.ok) {
        if (error) *error = result.error.message;
        return false;
    }
    return true;
}

void removeSqliteFiles(const fs::path &path) {
    std::error_code ec;
    fs::remove(path, ec);
    fs::remove(fs::u8path(path.u8string() + "-wal"), ec);
    fs::remove(fs::u8path(path.u8string() + "-shm"), ec);
    fs::remove(fs::u8path(path.u8string() + "-journal"), ec);
}

Result<void> applyPragmas(sqlite3 *db) {
    for (const char *sql : {"PRAGMA foreign_keys = ON", "PRAGMA journal_mode = WAL", "PRAGMA synchronous = FULL",
                            "PRAGMA busy_timeout = 5000", "PRAGMA temp_store = MEMORY"}) {
        char *message = nullptr;
        const int rc = sqlite3_exec(db, sql, nullptr, nullptr, &message);
        if (rc != SQLITE_OK) {
            const std::string err = message ? std::string(message) : std::string(sqlite3_errmsg(db));
            if (message) sqlite3_free(message);
            return Result<void>::failure(ModelErrorCode::DatabaseError, std::string("set ") + sql + " failed: " + err);
        }
        if (message) sqlite3_free(message);
    }
    return Result<void>::success();
}

Result<void> eraseWhere(sqlite3 *db, const char *sql, const std::string &key, const char *what) {
    sqlite3_stmt *stmt = nullptr;
    if (sqlite3_prepare_v2(db, sql, -1, &stmt, nullptr) != SQLITE_OK) return dbError(db, "prepare erase");
    if (bindText(stmt, 1, key).ok == false) { sqlite3_finalize(stmt); return dbError(db, "bind erase"); }
    const int rc = sqlite3_step(stmt);
    const int changes = sqlite3_changes(db);
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) return dbError(db, "erase");
    if (changes == 0) return Result<void>::failure(ModelErrorCode::NotFound, std::string(what) + " not found: " + key);
    return Result<void>::success();
}

}  // namespace

SqliteModelRepository::SqliteModelRepository(sqlite3 *db, std::string databasePath)
    : db_(db), databasePath_(std::move(databasePath)) {}

SqliteModelRepository::~SqliteModelRepository() {
    if (db_) sqlite3_close_v2(db_);
    db_ = nullptr;
}

Result<std::unique_ptr<SqliteModelRepository>> SqliteModelRepository::open(const std::string &databasePath) {
    if (databasePath.empty()) {
        return Result<std::unique_ptr<SqliteModelRepository>>::failure(ModelErrorCode::InvalidMetadata, "database path is empty");
    }
    if (databasePath != ":memory:") {
        std::error_code ec;
        const fs::path path = fs::u8path(databasePath);
        if (path.has_parent_path()) fs::create_directories(path.parent_path(), ec);
        if (ec) {
            return Result<std::unique_ptr<SqliteModelRepository>>::failure(
                ModelErrorCode::FileOperationFailed, "cannot create registry database parent directory: " + ec.message());
        }
    }
    sqlite3 *db = nullptr;
    const int rc = sqlite3_open_v2(databasePath.c_str(), &db, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX, nullptr);
    if (rc != SQLITE_OK) {
        const std::string err = db ? sqlite3_errmsg(db) : "sqlite3_open_v2 failed";
        if (db) sqlite3_close_v2(db);
        return Result<std::unique_ptr<SqliteModelRepository>>::failure(ModelErrorCode::DatabaseError, "open database failed: " + err);
    }
    const Result<void> pragmas = applyPragmas(db);
    if (!pragmas.ok) {
        sqlite3_close_v2(db);
        return Result<std::unique_ptr<SqliteModelRepository>>::failure(pragmas.error.code, pragmas.error.message);
    }
    const Result<int> version = sqliteUserVersion(db);
    if (!version.ok) {
        sqlite3_close_v2(db);
        return Result<std::unique_ptr<SqliteModelRepository>>::failure(version.error.code, version.error.message);
    }
    if (version.value > currentModelRegistrySchemaVersion()) {
        sqlite3_close_v2(db);
        return Result<std::unique_ptr<SqliteModelRepository>>::failure(
            ModelErrorCode::IncompatibleRuntime,
            "database schema user_version " + std::to_string(version.value) + " is newer than this build supports (" +
                std::to_string(currentModelRegistrySchemaVersion()) + ")");
    }
    const Result<void> migration = runSqliteMigrations(db, builtinModelRegistryMigrations());
    if (!migration.ok) {
        sqlite3_close_v2(db);
        return Result<std::unique_ptr<SqliteModelRepository>>::failure(migration.error.code, migration.error.message);
    }
    // 已有数据库的 user_version 即使为 1，也必须结构指纹完全一致；缺 FK/CHECK/index/trigger 定义均拒绝打开。
    const Result<void> schema = validateSqliteRegistrySchema(db);
    if (!schema.ok) {
        sqlite3_close_v2(db);
        return Result<std::unique_ptr<SqliteModelRepository>>::failure(ModelErrorCode::DatabaseError,
                                                                       "database schema validation failed: " + schema.error.message);
    }
    return Result<std::unique_ptr<SqliteModelRepository>>::success(
        std::unique_ptr<SqliteModelRepository>(new SqliteModelRepository(db, databasePath)));
}

Result<int> SqliteModelRepository::schemaVersion() const {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    return sqliteUserVersion(db_);
}

Result<void> SqliteModelRepository::integrityCheck() const {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    std::string err;
    if (!checkIntegrity(db_, &err)) return Result<void>::failure(ModelErrorCode::DatabaseError, "integrity_check failed: " + err);
    if (!validateRegistrySchema(db_, &err)) return Result<void>::failure(ModelErrorCode::DatabaseError, "integrity_check failed: " + err);
    return Result<void>::success();
}

Result<std::string> SqliteModelRepository::schemaFingerprint() const {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    return sqliteRegistrySchemaFingerprint(db_);
}

Result<void> SqliteModelRepository::saveDescriptor(const ModelDescriptor &descriptor) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    const Result<void> valid = validateModelDescriptor(descriptor);
    if (!valid.ok) return valid;
    static const char *sql =
        "INSERT INTO model_descriptors (id,name,version,format,model_type,architecture,languages_json,capabilities_json,"
        "expected_size_bytes,expected_sha256,source,description,created_at,updated_at) "
        "VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?,?) "
        "ON CONFLICT(id) DO UPDATE SET name=excluded.name,version=excluded.version,format=excluded.format,"
        "model_type=excluded.model_type,architecture=excluded.architecture,languages_json=excluded.languages_json,"
        "capabilities_json=excluded.capabilities_json,expected_size_bytes=excluded.expected_size_bytes,"
        "expected_sha256=excluded.expected_sha256,source=excluded.source,description=excluded.description,"
        "updated_at=excluded.updated_at";
    sqlite3_stmt *stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return dbError(db_, "prepare saveDescriptor");
    const int64_t now = nowMs();
    int idx = 1;
    auto bind = [&](const std::string &s) { return bindText(stmt, idx++, s); };
    bool ok = bind(descriptor.id).ok && bind(descriptor.name).ok && bind(descriptor.version).ok &&
              bind(modelFormatName(descriptor.format)).ok && bind(modelTypeName(descriptor.modelType)).ok &&
              bind(descriptor.architecture).ok && bind(languagesJson(descriptor.languages)).ok &&
              bind(capabilityJson(descriptor.capabilities)).ok;
    if (ok) ok = sqlite3_bind_int64(stmt, idx++, static_cast<sqlite3_int64>(descriptor.sizeBytes)) == SQLITE_OK;
    if (ok) ok = bind(descriptor.sha256).ok && bind(descriptor.source).ok && bind(descriptor.description).ok;
    if (ok) ok = sqlite3_bind_int64(stmt, idx++, now) == SQLITE_OK && sqlite3_bind_int64(stmt, idx++, now) == SQLITE_OK;
    if (!ok) { sqlite3_finalize(stmt); return dbError(db_, "bind saveDescriptor"); }
    const int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) return dbError(db_, "saveDescriptor");
    return Result<void>::success();
}

Result<std::optional<ModelDescriptor>> SqliteModelRepository::getDescriptor(const std::string &modelId) const {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    const std::string sql = std::string("SELECT ") + kDescriptorCols + " FROM model_descriptors WHERE id=?";
    sqlite3_stmt *stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) return Result<std::optional<ModelDescriptor>>::failure(ModelErrorCode::DatabaseError, sqlite3_errmsg(db_));
    if (!bindText(stmt, 1, modelId).ok) { sqlite3_finalize(stmt); return Result<std::optional<ModelDescriptor>>::failure(ModelErrorCode::DatabaseError, sqlite3_errmsg(db_)); }
    const int rc = sqlite3_step(stmt);
    if (rc == SQLITE_DONE) { sqlite3_finalize(stmt); return Result<std::optional<ModelDescriptor>>::success(std::nullopt); }
    if (rc != SQLITE_ROW) { const std::string e = sqlite3_errmsg(db_); sqlite3_finalize(stmt); return Result<std::optional<ModelDescriptor>>::failure(ModelErrorCode::DatabaseError, e); }
    ModelDescriptor d; std::string err;
    const bool parsed = readDescriptorRow(stmt, &d, &err);
    sqlite3_finalize(stmt);
    if (!parsed) return Result<std::optional<ModelDescriptor>>::failure(ModelErrorCode::DatabaseError, err);
    return Result<std::optional<ModelDescriptor>>::success(std::move(d));
}

Result<std::vector<ModelDescriptor>> SqliteModelRepository::listDescriptors() const {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    const std::string sql = std::string("SELECT ") + kDescriptorCols + " FROM model_descriptors ORDER BY id";
    sqlite3_stmt *stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) return Result<std::vector<ModelDescriptor>>::failure(ModelErrorCode::DatabaseError, sqlite3_errmsg(db_));
    std::vector<ModelDescriptor> out;
    int rc = SQLITE_OK;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        ModelDescriptor d; std::string err;
        if (!readDescriptorRow(stmt, &d, &err)) { sqlite3_finalize(stmt); return Result<std::vector<ModelDescriptor>>::failure(ModelErrorCode::DatabaseError, err); }
        out.push_back(std::move(d));
    }
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) return Result<std::vector<ModelDescriptor>>::failure(ModelErrorCode::DatabaseError, sqlite3_errmsg(db_));
    return Result<std::vector<ModelDescriptor>>::success(std::move(out));
}

Result<void> SqliteModelRepository::eraseDescriptor(const std::string &modelId) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    return eraseWhere(db_, "DELETE FROM model_descriptors WHERE id=?", modelId, "model descriptor");
}

Result<void> SqliteModelRepository::insertInstance(const ModelInstance &instance) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    const Result<void> valid = validateModelInstance(instance);
    if (!valid.ok) return valid;
    static const char *sql =
        "INSERT INTO model_instances (instance_id,model_id,local_path,actual_size_bytes,actual_sha256,integrity,enabled,origin,"
        "error_message,imported_at,last_verified_at,updated_at) VALUES (?,?,?,?,?,?,?,?,?,?,?,?)";
    sqlite3_stmt *stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return dbError(db_, "prepare insertInstance");
    int idx = 1;
    bool ok = bindText(stmt, idx++, instance.instanceId).ok && bindText(stmt, idx++, instance.modelId).ok &&
              bindText(stmt, idx++, instance.localPath).ok &&
              sqlite3_bind_int64(stmt, idx++, static_cast<sqlite3_int64>(instance.actualSizeBytes)) == SQLITE_OK &&
              bindText(stmt, idx++, instance.actualSha256).ok && bindText(stmt, idx++, modelIntegrityStatusName(instance.integrity)).ok &&
              sqlite3_bind_int(stmt, idx++, instance.enabled ? 1 : 0) == SQLITE_OK &&
              bindText(stmt, idx++, modelOriginName(instance.origin)).ok && bindText(stmt, idx++, instance.errorMessage).ok &&
              sqlite3_bind_int64(stmt, idx++, instance.importedAt) == SQLITE_OK &&
              sqlite3_bind_int64(stmt, idx++, instance.lastVerifiedAt) == SQLITE_OK &&
              sqlite3_bind_int64(stmt, idx++, nowMs()) == SQLITE_OK;
    if (!ok) { sqlite3_finalize(stmt); return dbError(db_, "bind insertInstance"); }
    const int rc = sqlite3_step(stmt);
    const int ext = sqlite3_extended_errcode(db_);
    const std::string err = sqlite3_errmsg(db_);
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) {
        if (rc == SQLITE_CONSTRAINT && (ext == SQLITE_CONSTRAINT_UNIQUE || ext == SQLITE_CONSTRAINT_PRIMARYKEY)) {
            return Result<void>::failure(ModelErrorCode::AlreadyExists, "model instance already exists: " + err);
        }
        return Result<void>::failure(ModelErrorCode::DatabaseError, "insertInstance failed: " + err);
    }
    return Result<void>::success();
}

Result<std::optional<ModelInstance>> SqliteModelRepository::getInstance(const std::string &instanceId) const {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    const std::string sql = std::string("SELECT ") + kInstanceCols + " FROM model_instances WHERE instance_id=?";
    sqlite3_stmt *stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) return Result<std::optional<ModelInstance>>::failure(ModelErrorCode::DatabaseError, sqlite3_errmsg(db_));
    if (!bindText(stmt, 1, instanceId).ok) { sqlite3_finalize(stmt); return Result<std::optional<ModelInstance>>::failure(ModelErrorCode::DatabaseError, sqlite3_errmsg(db_)); }
    const int rc = sqlite3_step(stmt);
    if (rc == SQLITE_DONE) { sqlite3_finalize(stmt); return Result<std::optional<ModelInstance>>::success(std::nullopt); }
    if (rc != SQLITE_ROW) { const std::string e = sqlite3_errmsg(db_); sqlite3_finalize(stmt); return Result<std::optional<ModelInstance>>::failure(ModelErrorCode::DatabaseError, e); }
    ModelInstance i; std::string err;
    const bool parsed = readInstanceRow(stmt, &i, &err);
    sqlite3_finalize(stmt);
    if (!parsed) return Result<std::optional<ModelInstance>>::failure(ModelErrorCode::DatabaseError, err);
    return Result<std::optional<ModelInstance>>::success(std::move(i));
}

Result<std::vector<ModelInstance>> SqliteModelRepository::listInstances(const ModelQuery &query) const {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    const std::string sql = std::string("SELECT ") + kInstanceCols + " FROM model_instances ORDER BY instance_id";
    sqlite3_stmt *stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) return Result<std::vector<ModelInstance>>::failure(ModelErrorCode::DatabaseError, sqlite3_errmsg(db_));
    std::vector<ModelInstance> out;
    int rc = SQLITE_OK;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        ModelInstance i; std::string err;
        if (!readInstanceRow(stmt, &i, &err)) { sqlite3_finalize(stmt); return Result<std::vector<ModelInstance>>::failure(ModelErrorCode::DatabaseError, err); }
        if (!query.modelId.empty() && i.modelId != query.modelId) continue;
        if (query.integrity && i.integrity != *query.integrity) continue;
        if (query.enabled && i.enabled != *query.enabled) continue;
        if (query.origin && i.origin != *query.origin) continue;
        out.push_back(std::move(i));
    }
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) return Result<std::vector<ModelInstance>>::failure(ModelErrorCode::DatabaseError, sqlite3_errmsg(db_));
    return Result<std::vector<ModelInstance>>::success(std::move(out));
}

Result<void> SqliteModelRepository::updateInstance(const ModelInstance &instance) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    const Result<void> valid = validateModelInstance(instance);
    if (!valid.ok) return valid;
    static const char *sql =
        "UPDATE model_instances SET model_id=?,local_path=?,actual_size_bytes=?,actual_sha256=?,integrity=?,enabled=?,origin=?,"
        "error_message=?,imported_at=?,last_verified_at=?,updated_at=? WHERE instance_id=?";
    sqlite3_stmt *stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return dbError(db_, "prepare updateInstance");
    int idx = 1;
    bool ok = bindText(stmt, idx++, instance.modelId).ok && bindText(stmt, idx++, instance.localPath).ok &&
              sqlite3_bind_int64(stmt, idx++, static_cast<sqlite3_int64>(instance.actualSizeBytes)) == SQLITE_OK &&
              bindText(stmt, idx++, instance.actualSha256).ok && bindText(stmt, idx++, modelIntegrityStatusName(instance.integrity)).ok &&
              sqlite3_bind_int(stmt, idx++, instance.enabled ? 1 : 0) == SQLITE_OK && bindText(stmt, idx++, modelOriginName(instance.origin)).ok &&
              bindText(stmt, idx++, instance.errorMessage).ok && sqlite3_bind_int64(stmt, idx++, instance.importedAt) == SQLITE_OK &&
              sqlite3_bind_int64(stmt, idx++, instance.lastVerifiedAt) == SQLITE_OK && sqlite3_bind_int64(stmt, idx++, nowMs()) == SQLITE_OK &&
              bindText(stmt, idx++, instance.instanceId).ok;
    if (!ok) { sqlite3_finalize(stmt); return dbError(db_, "bind updateInstance"); }
    const int rc = sqlite3_step(stmt);
    const int changes = sqlite3_changes(db_);
    const std::string err = sqlite3_errmsg(db_);
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) return Result<void>::failure(ModelErrorCode::DatabaseError, "updateInstance failed: " + err);
    if (changes == 0) return Result<void>::failure(ModelErrorCode::NotFound, "model instance not found: " + instance.instanceId);
    return Result<void>::success();
}

Result<void> SqliteModelRepository::setInstanceEnabled(const std::string &instanceId, bool enabled) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    sqlite3_stmt *stmt = nullptr;
    if (sqlite3_prepare_v2(db_, "UPDATE model_instances SET enabled=?,updated_at=? WHERE instance_id=?", -1, &stmt, nullptr) != SQLITE_OK) return dbError(db_, "prepare setEnabled");
    Binder b(stmt);
    b.integer(enabled ? 1 : 0).i64(nowMs()).text(instanceId);
    if (!b.ok) { const std::string e = sqlite3_errmsg(db_); sqlite3_finalize(stmt); return Result<void>::failure(ModelErrorCode::DatabaseError, "bind setInstanceEnabled: " + e); }
    const int rc = sqlite3_step(stmt); const int changes = sqlite3_changes(db_); const std::string err = sqlite3_errmsg(db_); sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) return Result<void>::failure(ModelErrorCode::DatabaseError, err);
    if (changes == 0) return Result<void>::failure(ModelErrorCode::NotFound, "model instance not found: " + instanceId);
    return Result<void>::success();
}

Result<void> SqliteModelRepository::updateInstanceIntegrity(const std::string &instanceId, ModelIntegrityStatus integrity,
                                                            const std::string &errorMessage, int64_t verifiedAt) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    sqlite3_stmt *stmt = nullptr;
    if (sqlite3_prepare_v2(db_, "UPDATE model_instances SET integrity=?,error_message=?,last_verified_at=?,updated_at=? WHERE instance_id=?", -1, &stmt, nullptr) != SQLITE_OK) return dbError(db_, "prepare updateIntegrity");
    Binder b(stmt);
    b.text(modelIntegrityStatusName(integrity)).text(errorMessage).i64(verifiedAt).i64(nowMs()).text(instanceId);
    if (!b.ok) { const std::string e = sqlite3_errmsg(db_); sqlite3_finalize(stmt); return Result<void>::failure(ModelErrorCode::DatabaseError, "bind updateInstanceIntegrity: " + e); }
    const int rc = sqlite3_step(stmt); const int changes = sqlite3_changes(db_); const std::string err = sqlite3_errmsg(db_); sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) return Result<void>::failure(ModelErrorCode::DatabaseError, "updateInstanceIntegrity failed: " + err);
    if (changes == 0) return Result<void>::failure(ModelErrorCode::NotFound, "model instance not found: " + instanceId);
    return Result<void>::success();
}

Result<void> SqliteModelRepository::eraseInstance(const std::string &instanceId) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    return eraseWhere(db_, "DELETE FROM model_instances WHERE instance_id=?", instanceId, "model instance");
}

Result<void> SqliteModelRepository::upsertEngineCompatibility(const EngineCompatibility &c) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (c.modelId.empty() || c.engineId.empty()) return Result<void>::failure(ModelErrorCode::InvalidMetadata, "engine compatibility requires modelId and engineId");
    static const char *sql =
        "INSERT INTO model_engine_compatibility (model_id,engine_id,engine_version_min,engine_version_max,runtime_requirements_json) "
        "VALUES (?,?,?,?,?) ON CONFLICT(model_id,engine_id) DO UPDATE SET engine_version_min=excluded.engine_version_min,"
        "engine_version_max=excluded.engine_version_max,runtime_requirements_json=excluded.runtime_requirements_json";
    sqlite3_stmt *stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return dbError(db_, "prepare upsertEngineCompatibility");
    Binder b(stmt);
    b.text(c.modelId).text(c.engineId).text(c.engineVersionMin).text(c.engineVersionMax).text(c.runtimeRequirementsJson.empty() ? "{}" : c.runtimeRequirementsJson);
    if (!b.ok) { const std::string e = sqlite3_errmsg(db_); sqlite3_finalize(stmt); return Result<void>::failure(ModelErrorCode::DatabaseError, "bind upsertEngineCompatibility: " + e); }
    const int rc = sqlite3_step(stmt); const std::string err = sqlite3_errmsg(db_); sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) return Result<void>::failure(ModelErrorCode::DatabaseError, "upsertEngineCompatibility failed: " + err);
    return Result<void>::success();
}

Result<std::vector<EngineCompatibility>> SqliteModelRepository::listEngineCompatibility(const std::string &modelId) const {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    sqlite3_stmt *stmt = nullptr;
    if (sqlite3_prepare_v2(db_, "SELECT model_id,engine_id,engine_version_min,engine_version_max,runtime_requirements_json FROM model_engine_compatibility WHERE model_id=? ORDER BY engine_id", -1, &stmt, nullptr) != SQLITE_OK)
        return Result<std::vector<EngineCompatibility>>::failure(ModelErrorCode::DatabaseError, sqlite3_errmsg(db_));
    Binder b(stmt); b.text(modelId);
    if (!b.ok) { const std::string e = sqlite3_errmsg(db_); sqlite3_finalize(stmt); return Result<std::vector<EngineCompatibility>>::failure(ModelErrorCode::DatabaseError, "bind listEngineCompatibility: " + e); }
    std::vector<EngineCompatibility> out;
    int rc = SQLITE_OK;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        EngineCompatibility c;
        c.modelId = columnText(stmt, 0); c.engineId = columnText(stmt, 1); c.engineVersionMin = columnText(stmt, 2);
        c.engineVersionMax = columnText(stmt, 3); c.runtimeRequirementsJson = columnText(stmt, 4);
        out.push_back(std::move(c));
    }
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) return Result<std::vector<EngineCompatibility>>::failure(ModelErrorCode::DatabaseError, sqlite3_errmsg(db_));
    return Result<std::vector<EngineCompatibility>>::success(std::move(out));
}

Result<void> SqliteModelRepository::eraseEngineCompatibility(const std::string &modelId, const std::string &engineId) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    sqlite3_stmt *stmt = nullptr;
    if (sqlite3_prepare_v2(db_, "DELETE FROM model_engine_compatibility WHERE model_id=? AND engine_id=?", -1, &stmt, nullptr) != SQLITE_OK) return dbError(db_, "prepare eraseEngineCompatibility");
    Binder b(stmt); b.text(modelId).text(engineId);
    if (!b.ok) { const std::string e = sqlite3_errmsg(db_); sqlite3_finalize(stmt); return Result<void>::failure(ModelErrorCode::DatabaseError, "bind eraseEngineCompatibility: " + e); }
    const int rc = sqlite3_step(stmt); const int changes = sqlite3_changes(db_); sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) return dbError(db_, "eraseEngineCompatibility");
    if (changes == 0) return Result<void>::failure(ModelErrorCode::NotFound, "engine compatibility not found");
    return Result<void>::success();
}

Result<void> SqliteModelRepository::setMeta(const std::string &key, const std::string &value) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (key.empty()) return Result<void>::failure(ModelErrorCode::InvalidMetadata, "meta key is empty");
    sqlite3_stmt *stmt = nullptr;
    if (sqlite3_prepare_v2(db_, "INSERT INTO model_registry_meta(key,value) VALUES(?,?) ON CONFLICT(key) DO UPDATE SET value=excluded.value", -1, &stmt, nullptr) != SQLITE_OK) return dbError(db_, "prepare setMeta");
    Binder b(stmt); b.text(key).text(value);
    if (!b.ok) { const std::string e = sqlite3_errmsg(db_); sqlite3_finalize(stmt); return Result<void>::failure(ModelErrorCode::DatabaseError, "bind setMeta: " + e); }
    const int rc = sqlite3_step(stmt); const std::string err = sqlite3_errmsg(db_); sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) return Result<void>::failure(ModelErrorCode::DatabaseError, "setMeta failed: " + err);
    return Result<void>::success();
}

Result<std::optional<std::string>> SqliteModelRepository::getMeta(const std::string &key) const {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    sqlite3_stmt *stmt = nullptr;
    if (sqlite3_prepare_v2(db_, "SELECT value FROM model_registry_meta WHERE key=?", -1, &stmt, nullptr) != SQLITE_OK) return Result<std::optional<std::string>>::failure(ModelErrorCode::DatabaseError, sqlite3_errmsg(db_));
    Binder b(stmt); b.text(key);
    if (!b.ok) { const std::string e = sqlite3_errmsg(db_); sqlite3_finalize(stmt); return Result<std::optional<std::string>>::failure(ModelErrorCode::DatabaseError, "bind getMeta: " + e); }
    const int rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW) { const std::string v = columnText(stmt, 0); sqlite3_finalize(stmt); return Result<std::optional<std::string>>::success(v); }
    sqlite3_finalize(stmt);
    if (rc == SQLITE_DONE) return Result<std::optional<std::string>>::success(std::nullopt);
    return Result<std::optional<std::string>>::failure(ModelErrorCode::DatabaseError, sqlite3_errmsg(db_));
}

Result<void> SqliteModelRepository::eraseMeta(const std::string &key) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    return eraseWhere(db_, "DELETE FROM model_registry_meta WHERE key=?", key, "meta key");
}

Result<int64_t> SqliteModelRepository::insertOperation(const ModelOperation &operation) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (operation.opType.empty() || operation.instanceId.empty() || operation.stage.empty()) {
        return Result<int64_t>::failure(ModelErrorCode::InvalidMetadata, "operation requires opType/instanceId/stage");
    }
    static const char *sql =
        "INSERT INTO model_operations (op_type,instance_id,model_id,stage,payload_json,staging_path,backup_path,quarantine_path,"
        "object_sha256,created_at,updated_at,error_message) VALUES (?,?,?,?,?,?,?,?,?,?,?,?)";
    sqlite3_stmt *stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return Result<int64_t>::failure(ModelErrorCode::DatabaseError, sqlite3_errmsg(db_));
    const int64_t created = operation.createdAt > 0 ? operation.createdAt : nowMs();
    const int64_t updated = operation.updatedAt > 0 ? operation.updatedAt : created;
    bool ok = bindText(stmt, 1, operation.opType).ok && bindText(stmt, 2, operation.instanceId).ok && bindText(stmt, 3, operation.modelId).ok &&
              bindText(stmt, 4, operation.stage).ok && bindText(stmt, 5, operation.payloadJson.empty() ? "{}" : operation.payloadJson).ok &&
              bindText(stmt, 6, operation.stagingPath).ok && bindText(stmt, 7, operation.backupPath).ok &&
              bindText(stmt, 8, operation.quarantinePath).ok && bindText(stmt, 9, operation.objectSha256).ok &&
              sqlite3_bind_int64(stmt, 10, created) == SQLITE_OK && sqlite3_bind_int64(stmt, 11, updated) == SQLITE_OK &&
              bindText(stmt, 12, operation.errorMessage).ok;
    if (!ok) { sqlite3_finalize(stmt); return Result<int64_t>::failure(ModelErrorCode::DatabaseError, sqlite3_errmsg(db_)); }
    const int rc = sqlite3_step(stmt);
    const std::string err = sqlite3_errmsg(db_);
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) return Result<int64_t>::failure(ModelErrorCode::DatabaseError, "insertOperation failed: " + err);
    return Result<int64_t>::success(static_cast<int64_t>(sqlite3_last_insert_rowid(db_)));
}

Result<std::optional<ModelOperation>> SqliteModelRepository::getOperation(int64_t opId) const {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    const std::string sql = std::string("SELECT ") + kOperationCols + " FROM model_operations WHERE op_id=?";
    sqlite3_stmt *stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) return Result<std::optional<ModelOperation>>::failure(ModelErrorCode::DatabaseError, sqlite3_errmsg(db_));
    Binder b(stmt); b.i64(opId);
    if (!b.ok) { const std::string e = sqlite3_errmsg(db_); sqlite3_finalize(stmt); return Result<std::optional<ModelOperation>>::failure(ModelErrorCode::DatabaseError, "bind getOperation: " + e); }
    const int rc = sqlite3_step(stmt);
    if (rc == SQLITE_DONE) { sqlite3_finalize(stmt); return Result<std::optional<ModelOperation>>::success(std::nullopt); }
    if (rc != SQLITE_ROW) { const std::string e = sqlite3_errmsg(db_); sqlite3_finalize(stmt); return Result<std::optional<ModelOperation>>::failure(ModelErrorCode::DatabaseError, e); }
    ModelOperation o; std::string err; const bool ok = readOperationRow(stmt, &o, &err); sqlite3_finalize(stmt);
    if (!ok) return Result<std::optional<ModelOperation>>::failure(ModelErrorCode::DatabaseError, err);
    return Result<std::optional<ModelOperation>>::success(std::move(o));
}

Result<std::vector<ModelOperation>> SqliteModelRepository::listOperations() const {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    const std::string sql = std::string("SELECT ") + kOperationCols + " FROM model_operations ORDER BY op_id";
    sqlite3_stmt *stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) return Result<std::vector<ModelOperation>>::failure(ModelErrorCode::DatabaseError, sqlite3_errmsg(db_));
    std::vector<ModelOperation> out; int rc = SQLITE_OK;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        ModelOperation o; std::string err;
        if (!readOperationRow(stmt, &o, &err)) { sqlite3_finalize(stmt); return Result<std::vector<ModelOperation>>::failure(ModelErrorCode::DatabaseError, err); }
        out.push_back(std::move(o));
    }
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) return Result<std::vector<ModelOperation>>::failure(ModelErrorCode::DatabaseError, sqlite3_errmsg(db_));
    return Result<std::vector<ModelOperation>>::success(std::move(out));
}

Result<void> SqliteModelRepository::updateOperation(const ModelOperation &operation) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (operation.opId <= 0) return Result<void>::failure(ModelErrorCode::InvalidMetadata, "operation opId must be > 0");
    static const char *sql =
        "UPDATE model_operations SET op_type=?,instance_id=?,model_id=?,stage=?,payload_json=?,staging_path=?,backup_path=?,"
        "quarantine_path=?,object_sha256=?,updated_at=?,error_message=? WHERE op_id=?";
    sqlite3_stmt *stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return dbError(db_, "prepare updateOperation");
    bool ok = bindText(stmt, 1, operation.opType).ok && bindText(stmt, 2, operation.instanceId).ok && bindText(stmt, 3, operation.modelId).ok &&
              bindText(stmt, 4, operation.stage).ok && bindText(stmt, 5, operation.payloadJson.empty() ? "{}" : operation.payloadJson).ok &&
              bindText(stmt, 6, operation.stagingPath).ok && bindText(stmt, 7, operation.backupPath).ok &&
              bindText(stmt, 8, operation.quarantinePath).ok && bindText(stmt, 9, operation.objectSha256).ok &&
              sqlite3_bind_int64(stmt, 10, operation.updatedAt > 0 ? operation.updatedAt : nowMs()) == SQLITE_OK &&
              bindText(stmt, 11, operation.errorMessage).ok && sqlite3_bind_int64(stmt, 12, operation.opId) == SQLITE_OK;
    if (!ok) { sqlite3_finalize(stmt); return dbError(db_, "bind updateOperation"); }
    const int rc = sqlite3_step(stmt); const int changes = sqlite3_changes(db_); const std::string err = sqlite3_errmsg(db_); sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) {
        if (err.find("terminal") != std::string::npos || err.find("immutable") != std::string::npos) return Result<void>::failure(ModelErrorCode::InvalidState, err);
        return Result<void>::failure(ModelErrorCode::DatabaseError, "updateOperation failed: " + err);
    }
    if (changes == 0) return Result<void>::failure(ModelErrorCode::NotFound, "model operation not found: " + std::to_string(operation.opId));
    return Result<void>::success();
}

Result<void> SqliteModelRepository::eraseOperation(int64_t opId) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    sqlite3_stmt *stmt = nullptr;
    if (sqlite3_prepare_v2(db_, "DELETE FROM model_operations WHERE op_id=?", -1, &stmt, nullptr) != SQLITE_OK) return dbError(db_, "prepare eraseOperation");
    Binder b(stmt); b.i64(opId);
    if (!b.ok) { const std::string e = sqlite3_errmsg(db_); sqlite3_finalize(stmt); return Result<void>::failure(ModelErrorCode::DatabaseError, "bind eraseOperation: " + e); }
    const int rc = sqlite3_step(stmt); const int changes = sqlite3_changes(db_); const std::string err = sqlite3_errmsg(db_); sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) {
        if (err.find("terminal") != std::string::npos || err.find("immutable") != std::string::npos) return Result<void>::failure(ModelErrorCode::InvalidState, err);
        return Result<void>::failure(ModelErrorCode::DatabaseError, "eraseOperation failed: " + err);
    }
    if (changes == 0) return Result<void>::failure(ModelErrorCode::NotFound, "model operation not found: " + std::to_string(opId));
    return Result<void>::success();
}

Result<void> SqliteModelRepository::setPreference(ModelType modelType, const std::string &instanceId, int64_t updatedAt) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (instanceId.empty()) return erasePreference(modelType);  // recursive lock, intentional
    // v0.6.6 Phase 2 修复：偏好类型必须与实例的 descriptor.model_type 一致，不能把 VAD 实例设成 ASR 默认。
    sqlite3_stmt *lookup = nullptr;
    if (sqlite3_prepare_v2(db_, "SELECT d.model_type FROM model_instances i JOIN model_descriptors d ON d.id=i.model_id WHERE i.instance_id=?", -1, &lookup, nullptr) != SQLITE_OK) return dbError(db_, "prepare setPreference lookup");
    Binder lb(lookup); lb.text(instanceId);
    if (!lb.ok) { const std::string e = sqlite3_errmsg(db_); sqlite3_finalize(lookup); return Result<void>::failure(ModelErrorCode::DatabaseError, "bind setPreference lookup: " + e); }
    const int lrc = sqlite3_step(lookup);
    if (lrc == SQLITE_DONE) { sqlite3_finalize(lookup); return Result<void>::failure(ModelErrorCode::NotFound, "model instance not found: " + instanceId); }
    if (lrc != SQLITE_ROW) { const std::string e = sqlite3_errmsg(db_); sqlite3_finalize(lookup); return Result<void>::failure(ModelErrorCode::DatabaseError, "lookup preference instance failed: " + e); }
    ModelType actualType = ModelType::Unknown;
    const bool parsed = parseModelType(columnText(lookup, 0), &actualType);
    sqlite3_finalize(lookup);
    if (!parsed) return Result<void>::failure(ModelErrorCode::DatabaseError, "stored descriptor has invalid model_type");
    if (actualType != modelType) {
        return Result<void>::failure(ModelErrorCode::InvalidMetadata,
                                     std::string("preference type ") + modelTypeName(modelType) + " does not match instance model type " + modelTypeName(actualType));
    }
    sqlite3_stmt *stmt = nullptr;
    if (sqlite3_prepare_v2(db_, "INSERT INTO model_preferences(model_type,instance_id,updated_at) VALUES(?,?,?) ON CONFLICT(model_type) DO UPDATE SET instance_id=excluded.instance_id,updated_at=excluded.updated_at", -1, &stmt, nullptr) != SQLITE_OK) return dbError(db_, "prepare setPreference");
    Binder b(stmt); b.text(modelTypeName(modelType)).text(instanceId).i64(updatedAt > 0 ? updatedAt : nowMs());
    if (!b.ok) { const std::string e = sqlite3_errmsg(db_); sqlite3_finalize(stmt); return Result<void>::failure(ModelErrorCode::DatabaseError, "bind setPreference: " + e); }
    const int rc = sqlite3_step(stmt); const std::string err = sqlite3_errmsg(db_); sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) return Result<void>::failure(ModelErrorCode::DatabaseError, "setPreference failed: " + err);
    return Result<void>::success();
}

Result<std::optional<ModelPreference>> SqliteModelRepository::getPreference(ModelType modelType) const {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    sqlite3_stmt *stmt = nullptr;
    if (sqlite3_prepare_v2(db_, "SELECT model_type,instance_id,updated_at FROM model_preferences WHERE model_type=?", -1, &stmt, nullptr) != SQLITE_OK) return Result<std::optional<ModelPreference>>::failure(ModelErrorCode::DatabaseError, sqlite3_errmsg(db_));
    Binder b(stmt); b.text(modelTypeName(modelType));
    if (!b.ok) { const std::string e = sqlite3_errmsg(db_); sqlite3_finalize(stmt); return Result<std::optional<ModelPreference>>::failure(ModelErrorCode::DatabaseError, "bind getPreference: " + e); }
    const int rc = sqlite3_step(stmt);
    if (rc == SQLITE_DONE) { sqlite3_finalize(stmt); return Result<std::optional<ModelPreference>>::success(std::nullopt); }
    if (rc != SQLITE_ROW) { const std::string e = sqlite3_errmsg(db_); sqlite3_finalize(stmt); return Result<std::optional<ModelPreference>>::failure(ModelErrorCode::DatabaseError, e); }
    ModelPreference p; ModelType type = ModelType::Unknown;
    if (!parseModelType(columnText(stmt, 0), &type)) { sqlite3_finalize(stmt); return Result<std::optional<ModelPreference>>::failure(ModelErrorCode::DatabaseError, "stored preference has invalid model_type"); }
    p.modelType = type; p.instanceId = columnText(stmt, 1); p.updatedAt = sqlite3_column_int64(stmt, 2);
    sqlite3_finalize(stmt);
    return Result<std::optional<ModelPreference>>::success(std::move(p));
}

Result<void> SqliteModelRepository::erasePreference(ModelType modelType) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    return eraseWhere(db_, "DELETE FROM model_preferences WHERE model_type=?", modelTypeName(modelType), "model preference");
}

Result<void> SqliteModelRepository::commitImportOperation(const ModelDescriptor &descriptor, const ModelInstance &instance, int64_t opId) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (opId <= 0) return Result<void>::failure(ModelErrorCode::InvalidMetadata, "operation id must be > 0");
    const Result<void> dv = validateModelDescriptor(descriptor);
    if (!dv.ok) return dv;
    const Result<void> iv = validateModelInstance(instance);
    if (!iv.ok) return iv;
    if (sqlite3_exec(db_, "BEGIN IMMEDIATE", nullptr, nullptr, nullptr) != SQLITE_OK) return dbError(db_, "begin commitImportOperation");
    auto rollback = [&](const ModelError &err) {
        sqlite3_exec(db_, "ROLLBACK", nullptr, nullptr, nullptr);
        return Result<void>::failure(err.code, err.message);
    };
    // v0.6.6 Phase 3 fix1：Repository 是持久化边界，必须自行校验 operation 身份/阶段/关联字段，
    // 不能只相信调用者传入了正确的 opId。以下检查全部在任何 descriptor/instance/operation 写入前完成。
    const Result<std::optional<ModelOperation>> opGot = getOperation(opId);
    if (!opGot.ok) return rollback(opGot.error);
    if (!opGot.value) return rollback(ModelError{ModelErrorCode::NotFound, "model operation not found: " + std::to_string(opId)});
    ModelOperation op = *opGot.value;
    if (op.opType != "IMPORT")
        return rollback(ModelError{ModelErrorCode::InvalidState, "commitImportOperation requires opType=IMPORT, got " + op.opType});
    if (op.stage != "FILE_COMMITTED")
        return rollback(ModelError{ModelErrorCode::InvalidState, "commitImportOperation requires stage=FILE_COMMITTED, got " + op.stage});
    if (op.instanceId != instance.instanceId)
        return rollback(ModelError{ModelErrorCode::InvalidMetadata, "commitImportOperation operation instanceId mismatch"});
    if (op.modelId != descriptor.id)
        return rollback(ModelError{ModelErrorCode::InvalidMetadata, "commitImportOperation operation modelId mismatch"});
    if (instance.modelId != descriptor.id)
        return rollback(ModelError{ModelErrorCode::InvalidMetadata, "commitImportOperation instance.modelId does not match descriptor.id"});
    if (lowerAscii(op.objectSha256) != lowerAscii(instance.actualSha256))
        return rollback(ModelError{ModelErrorCode::InvalidMetadata, "commitImportOperation operation objectSha256 mismatch"});
    const Result<void> saved = saveDescriptor(descriptor);
    if (!saved.ok) return rollback(saved.error);
    const Result<void> inserted = insertInstance(instance);
    if (!inserted.ok) return rollback(inserted.error);
    op.stage = "DB_COMMITTED";
    op.updatedAt = nowMs();
    op.errorMessage.clear();
    const Result<void> updated = updateOperation(op);
    if (!updated.ok) return rollback(updated.error);
    if (sqlite3_exec(db_, "COMMIT", nullptr, nullptr, nullptr) != SQLITE_OK) {
        const std::string err = sqlite3_errmsg(db_);
        sqlite3_exec(db_, "ROLLBACK", nullptr, nullptr, nullptr);
        return Result<void>::failure(ModelErrorCode::DatabaseError, "commitImportOperation COMMIT failed: " + err);
    }
    return Result<void>::success();
}

Result<void> SqliteModelRepository::finishDeleteOperation(int64_t opId, const std::string &instanceId) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (opId <= 0 || instanceId.empty()) return Result<void>::failure(ModelErrorCode::InvalidMetadata, "finishDelete requires opId>0 and instanceId");
    if (sqlite3_exec(db_, "BEGIN IMMEDIATE", nullptr, nullptr, nullptr) != SQLITE_OK) return dbError(db_, "begin finishDeleteOperation");
    auto rollback = [&](const ModelError &err) {
        sqlite3_exec(db_, "ROLLBACK", nullptr, nullptr, nullptr);
        return Result<void>::failure(err.code, err.message);
    };
    const Result<std::optional<ModelOperation>> opGot = getOperation(opId);
    if (!opGot.ok) return rollback(opGot.error);
    if (!opGot.value) return rollback(ModelError{ModelErrorCode::NotFound, "model operation not found: " + std::to_string(opId)});
    ModelOperation op = *opGot.value;
    if (op.opType != "DELETE")
        return rollback(ModelError{ModelErrorCode::InvalidState, "finishDeleteOperation requires opType=DELETE, got " + op.opType});
    if (op.stage != "DELETE_STARTED" && op.stage != "FILE_QUARANTINED")
        return rollback(ModelError{ModelErrorCode::InvalidState, "finishDeleteOperation stage is not completable: " + op.stage});
    if (op.instanceId != instanceId)
        return rollback(ModelError{ModelErrorCode::InvalidMetadata, "operation instance does not match delete target"});
    if (!isValidSha256(op.objectSha256))
        return rollback(ModelError{ModelErrorCode::InvalidMetadata, "finishDeleteOperation operation objectSha256 is invalid"});
    if (op.stage == "FILE_QUARANTINED") {
        if (op.quarantinePath.rfind("quarantine/", 0) != 0 || op.quarantinePath.find("..") != std::string::npos)
            return rollback(ModelError{ModelErrorCode::InvalidMetadata, "finishDeleteOperation quarantined path is invalid"});
    }
    const Result<std::optional<ModelInstance>> existing = getInstance(instanceId);
    if (!existing.ok) return rollback(existing.error);
    if (existing.value) {
        if (lowerAscii(op.objectSha256) != lowerAscii(existing.value->actualSha256))
            return rollback(ModelError{ModelErrorCode::InvalidMetadata, "finishDeleteOperation operation objectSha256 does not match target instance"});
        if (op.modelId != existing.value->modelId)
            return rollback(ModelError{ModelErrorCode::InvalidMetadata, "finishDeleteOperation operation modelId does not match target instance"});
        const Result<void> erased = eraseInstance(instanceId);
        if (!erased.ok) return rollback(erased.error);
    }
    op.stage = "DB_DELETED";
    op.updatedAt = nowMs();
    op.errorMessage.clear();
    const Result<void> updated = updateOperation(op);
    if (!updated.ok) return rollback(updated.error);
    if (sqlite3_exec(db_, "COMMIT", nullptr, nullptr, nullptr) != SQLITE_OK) {
        const std::string err = sqlite3_errmsg(db_);
        sqlite3_exec(db_, "ROLLBACK", nullptr, nullptr, nullptr);
        return Result<void>::failure(ModelErrorCode::DatabaseError, "finishDeleteOperation COMMIT failed: " + err);
    }
    return Result<void>::success();
}

Result<void> SqliteModelRepository::backupTo(const std::string &destinationPath) const {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (destinationPath.empty() || destinationPath == databasePath_) return Result<void>::failure(ModelErrorCode::InvalidMetadata, "invalid backup destination");
    std::error_code ec;
    const fs::path dstPath = fs::u8path(destinationPath);
    if (dstPath.has_parent_path()) fs::create_directories(dstPath.parent_path(), ec);
    if (ec) return Result<void>::failure(ModelErrorCode::FileOperationFailed, "cannot create backup directory: " + ec.message());
    sqlite3 *dst = nullptr;
    if (sqlite3_open_v2(destinationPath.c_str(), &dst, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX, nullptr) != SQLITE_OK) {
        const std::string e = dst ? sqlite3_errmsg(dst) : "open failed";
        if (dst) sqlite3_close_v2(dst);
        return Result<void>::failure(ModelErrorCode::DatabaseError, "open backup destination failed: " + e);
    }
    sqlite3_backup *backup = sqlite3_backup_init(dst, "main", db_, "main");
    if (!backup) { const std::string e = sqlite3_errmsg(dst); sqlite3_close_v2(dst); return Result<void>::failure(ModelErrorCode::DatabaseError, "backup init failed: " + e); }
    const int stepRc = sqlite3_backup_step(backup, -1);
    const int finishRc = sqlite3_backup_finish(backup);
    std::string error;
    bool ok = (stepRc == SQLITE_DONE && finishRc == SQLITE_OK) && checkIntegrity(dst, &error);
    if (!ok) error = error.empty() ? sqlite3_errmsg(dst) : error;
    sqlite3_close_v2(dst);
    if (!ok) return Result<void>::failure(ModelErrorCode::DatabaseError, "SQLite backup failed: " + error);
    return Result<void>::success();
}

Result<void> SqliteModelRepository::restoreFromBackup(const std::string &backupPath, const RestoreFaults &faults) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (backupPath.empty() || backupPath == databasePath_) return Result<void>::failure(ModelErrorCode::InvalidMetadata, "invalid backup source");
    if (databasePath_ == ":memory:") return Result<void>::failure(ModelErrorCode::IncompatibleRuntime, "restoreFromBackup requires a file-backed repository database");
    std::error_code fec;
    if (!fs::is_regular_file(fs::u8path(backupPath), fec)) {
        return Result<void>::failure(ModelErrorCode::FileNotFound, "backup file not found: " + backupPath);
    }
    static std::atomic<unsigned long long> seq{0};
    const fs::path livePath = fs::u8path(databasePath_);
    const std::string suffix = "." + std::to_string(nowMs()) + "-" + std::to_string(seq++);
    const fs::path tempPath = fs::u8path(livePath.u8string() + ".restore" + suffix + ".tmp");
    const fs::path safetyPath = fs::u8path(livePath.u8string() + ".pre-restore" + suffix + ".bak");
    auto cleanupTemp = [&]() { removeSqliteFiles(tempPath); };
    auto cleanupSafety = [&]() { removeSqliteFiles(safetyPath); };

    // 1) 仅在临时库上做 backup + integrity/schema/migration 验证；此前绝不触碰 live DB。
    sqlite3 *source = nullptr;
    if (sqlite3_open_v2(backupPath.c_str(), &source, SQLITE_OPEN_READONLY | SQLITE_OPEN_FULLMUTEX, nullptr) != SQLITE_OK) {
        const std::string e = source ? sqlite3_errmsg(source) : "open failed";
        if (source) sqlite3_close_v2(source);
        return Result<void>::failure(ModelErrorCode::DatabaseError, "open backup source failed: " + e);
    }
    std::string err;
    const bool sourceIntegrity = checkIntegrity(source, &err);
    if (!sourceIntegrity) {
        sqlite3_close_v2(source);
        return Result<void>::failure(ModelErrorCode::DatabaseError, "backup validation failed; live database untouched: " + err);
    }
    const Result<int> sourceVersion = sqliteUserVersion(source);
    if (!sourceVersion.ok) { sqlite3_close_v2(source); return Result<void>::failure(sourceVersion.error.code, sourceVersion.error.message); }
    if (sourceVersion.value > currentModelRegistrySchemaVersion()) {
        sqlite3_close_v2(source);
        return Result<void>::failure(ModelErrorCode::IncompatibleRuntime,
                                     "backup validation failed: schema user_version " + std::to_string(sourceVersion.value) +
                                         " is newer than supported " + std::to_string(currentModelRegistrySchemaVersion()) +
                                         "; live database untouched");
    }

    sqlite3 *temp = nullptr;
    if (sqlite3_open_v2(tempPath.u8string().c_str(), &temp, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX, nullptr) != SQLITE_OK) {
        const std::string e = temp ? sqlite3_errmsg(temp) : "open failed";
        if (temp) sqlite3_close_v2(temp);
        sqlite3_close_v2(source);
        cleanupTemp();
        return Result<void>::failure(ModelErrorCode::DatabaseError, "open restore staging database failed: " + e);
    }
    bool staged = backupConnection(temp, source, &err);
    sqlite3_close_v2(source);
    if (staged) {
        const Result<void> pragmas = applyPragmas(temp);
        if (!pragmas.ok) { staged = false; err = pragmas.error.message; }
    }
    if (staged) {
        // 在临时库上执行与启动时相同的 migration runner（0→1 或已有 1 无操作）；失败只影响 temp。
        const Result<void> migrated = runSqliteMigrations(temp, builtinModelRegistryMigrations());
        if (!migrated.ok) { staged = false; err = "restore staging migration failed: " + migrated.error.message; }
    }
    if (staged) {
        const Result<int> v = sqliteUserVersion(temp);
        if (!v.ok) { staged = false; err = v.error.message; }
        else if (v.value != currentModelRegistrySchemaVersion()) { staged = false; err = "restore staging has unsupported schema version"; }
    }
    if (staged) {
        staged = checkIntegrity(temp, &err) && validateRegistrySchema(temp, &err);
    }
    if (!staged) {
        sqlite3_close_v2(temp);
        cleanupTemp();
        return Result<void>::failure(ModelErrorCode::DatabaseError, "backup is not a compatible EchoLRC registry; live database untouched: " + err);
    }

    // 2) 已通过验证；给 live 创建安全快照（同样用 SQLite backup API + integrity_check）。
    sqlite3 *safety = nullptr;
    if (sqlite3_open_v2(safetyPath.u8string().c_str(), &safety, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX, nullptr) != SQLITE_OK) {
        const std::string e = safety ? sqlite3_errmsg(safety) : "open failed";
        if (safety) sqlite3_close_v2(safety);
        sqlite3_close_v2(temp); cleanupTemp(); cleanupSafety();
        return Result<void>::failure(ModelErrorCode::DatabaseError, "cannot create pre-restore safety snapshot: " + e + "; live database untouched");
    }
    bool safetyOk = backupConnection(safety, db_, &err) && checkIntegrity(safety, &err);
    sqlite3_close_v2(safety);
    if (!safetyOk) {
        cleanupSafety(); sqlite3_close_v2(temp); cleanupTemp();
        return Result<void>::failure(ModelErrorCode::DatabaseError, "pre-restore safety snapshot failed; live database untouched: " + err);
    }

    // 3) 用已经验证过的临时库替换 live；之后做最终校验，任何失败都从 safety snapshot 回滚。
    bool applied = backupConnection(db_, temp, &err);
    sqlite3_close_v2(temp);
    cleanupTemp();
    if (applied) {
        if (faults.failAfterApply) { applied = false; err = "injected restore failure after apply (test hook)"; }
    }
    if (applied) {
        const Result<void> pragmas = applyPragmas(db_);
        if (!pragmas.ok) { applied = false; err = pragmas.error.message; }
        else {
            const Result<int> v = sqliteUserVersion(db_);
            if (!v.ok) { applied = false; err = v.error.message; }
            else if (v.value != currentModelRegistrySchemaVersion()) { applied = false; err = "restored schema version mismatch"; }
            else if (!checkIntegrity(db_, &err) || !validateRegistrySchema(db_, &err)) applied = false;
        }
    }
    if (applied) {
        cleanupSafety();
        return Result<void>::success();
    }

    // 4) 回滚：把安全快照写回 live（同一 SQLite backup API，失败时如实报告并保留快照供手工恢复）。
    bool rolledBack = false;
    if (!faults.failDuringRollback) {
        sqlite3 *rollback = nullptr;
        if (sqlite3_open_v2(safetyPath.u8string().c_str(), &rollback, SQLITE_OPEN_READONLY | SQLITE_OPEN_FULLMUTEX, nullptr) == SQLITE_OK) {
            std::string rollbackError;
            rolledBack = backupConnection(db_, rollback, &rollbackError);
            sqlite3_close_v2(rollback);
            if (rolledBack) {
                const Result<void> pragmas = applyPragmas(db_);
                std::string verifyError;
                rolledBack = pragmas.ok && checkIntegrity(db_, &verifyError);
                if (!rolledBack) err += "; rollback verification failed: " + (pragmas.ok ? verifyError : pragmas.error.message);
            } else {
                err += "; rollback backup failed: " + rollbackError;
            }
        } else {
            err += "; cannot open pre-restore safety snapshot for rollback";
        }
    } else {
        err += "; injected rollback failure (test hook)";
    }
    if (rolledBack) {
        cleanupSafety();
        return Result<void>::failure(ModelErrorCode::DatabaseError, "restore failed after apply; original database rolled back: " + err);
    }
    // 回滚失败：绝不删安全快照；live 可能处于失败状态，错误里明确给出手工恢复来源。
    return Result<void>::failure(ModelErrorCode::DatabaseError,
                                 "restore failed after apply and rollback FAILED: " + err +
                                     "; original safety snapshot retained at " + safetyPath.u8string());
}

}  // namespace echolrc
