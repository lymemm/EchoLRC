// EchoLRC v0.6.6 Phase 2 — Domain Model & SQLite Repository tests (real temporary file DBs).
#include "echolrc/model/model_descriptor.h"
#include "echolrc/model/model_instance.h"
#include "echolrc/model/sqlite_migrations.h"
#include "echolrc/model/sqlite_model_repository.h"

#include <sqlite3.h>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
#include <sstream>
#include <string>
#include <vector>

using namespace echolrc;
namespace fs = std::filesystem;

namespace {
int gChecks = 0;
int gFailures = 0;

void checkImpl(bool condition, const char *file, int line, const std::string &expression) {
    ++gChecks;
    if (!condition) {
        ++gFailures;
        std::cerr << "[FAIL] " << file << ":" << line << "  " << expression << "\n";
    }
}
#define CHECK(expr) checkImpl(static_cast<bool>(expr), __FILE__, __LINE__, #expr)

std::string shaOfChar(char c) { return std::string(64, c); }

ModelDescriptor descriptorFor(const std::string &id = "official-qwen3-asr-q8") {
    ModelDescriptor d;
    d.id = id;
    d.name = "Qwen3-ASR 0.6B Q8_0";
    d.version = "0.6.0";
    d.format = ModelFormat::Gguf;
    d.modelType = ModelType::Asr;
    d.architecture = "qwen3_asr";
    d.languages = {"zh", "en", "ja", "ko"};
    d.capabilities.supportsTranscription = true;
    d.capabilities.supportsTranslation = false;
    d.capabilities.timestampCapability = TimestampCapability::None;
    d.capabilities.supportsLongAudioNative = false;
    d.sizeBytes = 850423456ULL;
    d.sha256 = shaOfChar('a');
    d.source = "official:v0.6.3";
    d.description = "Qwen ASR 声明：无原生 Token 时间戳（由 VAD/Alignment 后续提供）";
    return d;
}

ModelInstance instanceFor(const std::string &instanceId = "inst-1", const std::string &modelId = "official-qwen3-asr-q8") {
    ModelInstance i;
    i.instanceId = instanceId;
    i.modelId = modelId;
    i.localPath = "objects/sha256/aa/" + shaOfChar('a');
    i.actualSizeBytes = 850423456ULL;
    i.actualSha256 = shaOfChar('a');
    i.integrity = ModelIntegrityStatus::Ready;
    i.enabled = true;
    i.importedAt = 1000;
    i.lastVerifiedAt = 2000;
    i.origin = ModelOrigin::Imported;
    return i;
}

std::string pathU8(const fs::path &p) { return p.u8string(); }

sqlite3 *openRaw(const fs::path &path) {
    sqlite3 *db = nullptr;
    if (sqlite3_open_v2(pathU8(path).c_str(), &db, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX, nullptr) != SQLITE_OK) {
        if (db) sqlite3_close_v2(db);
        return nullptr;
    }
    return db;
}
void closeRaw(sqlite3 *db) { if (db) sqlite3_close_v2(db); }

bool rawExec(sqlite3 *db, const char *sql) {
    char *msg = nullptr;
    const int rc = sqlite3_exec(db, sql, nullptr, nullptr, &msg);
    if (rc != SQLITE_OK) std::cerr << "rawExec failed: " << (msg ? msg : sqlite3_errmsg(db)) << "\n";
    if (msg) sqlite3_free(msg);
    return rc == SQLITE_OK;
}

int rawScalarInt(sqlite3 *db, const char *sql) {
    sqlite3_stmt *stmt = nullptr;
    if (sqlite3_prepare_v2(db, sql, -1, &stmt, nullptr) != SQLITE_OK) return -1;
    int value = -1;
    if (sqlite3_step(stmt) == SQLITE_ROW) value = sqlite3_column_int(stmt, 0);
    sqlite3_finalize(stmt);
    return value;
}

std::string rawScalarText(sqlite3 *db, const char *sql) {
    sqlite3_stmt *stmt = nullptr;
    if (sqlite3_prepare_v2(db, sql, -1, &stmt, nullptr) != SQLITE_OK) return {};
    std::string out;
    if (sqlite3_step(stmt) == SQLITE_ROW) {
        const unsigned char *t = sqlite3_column_text(stmt, 0);
        if (t) out = reinterpret_cast<const char *>(t);
    }
    sqlite3_finalize(stmt);
    return out;
}

std::vector<std::string> rawStrings(sqlite3 *db, const char *sql) {
    std::vector<std::string> out;
    sqlite3_stmt *stmt = nullptr;
    if (sqlite3_prepare_v2(db, sql, -1, &stmt, nullptr) != SQLITE_OK) return out;
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        const unsigned char *t = sqlite3_column_text(stmt, 0);
        out.emplace_back(t ? reinterpret_cast<const char *>(t) : "");
    }
    sqlite3_finalize(stmt);
    return out;
}

void testDomainValidation() {
    ModelDescriptor d = descriptorFor();
    CHECK(validateModelDescriptor(d).ok);
    CHECK(modelTypeName(ModelType::Asr) == std::string("ASR"));
    ModelType parsedType = ModelType::Unknown;
    CHECK(parseModelType("ALIGNMENT", &parsedType) && parsedType == ModelType::Alignment);
    CHECK(!parseModelType("NOT_A_TYPE", &parsedType));
    CHECK(modelFormatName(ModelFormat::WhisperGgml) == std::string("WHISPER_GGML"));
    ModelFormat parsedFormat = ModelFormat::Unknown;
    CHECK(parseModelFormat("GGUF", &parsedFormat) && parsedFormat == ModelFormat::Gguf);
    CHECK(!parseModelFormat("BAD", &parsedFormat));
    CHECK(timestampCapabilityName(TimestampCapability::Token) == std::string("TOKEN"));
    TimestampCapability ts = TimestampCapability::None;
    CHECK(parseTimestampCapability("SEGMENT", &ts) && ts == TimestampCapability::Segment);
    CHECK(!parseTimestampCapability("BAD", &ts));

    ModelDescriptor bad = d; bad.id.clear(); CHECK(!validateModelDescriptor(bad).ok && validateModelDescriptor(bad).error.code == ModelErrorCode::InvalidMetadata);
    bad = d; bad.id = "bad id"; CHECK(!validateModelDescriptor(bad).ok);
    bad = d; bad.name.clear(); CHECK(!validateModelDescriptor(bad).ok);
    bad = d; bad.sha256 = "xyz"; CHECK(!validateModelDescriptor(bad).ok);
    bad = d; bad.sha256.clear(); CHECK(validateModelDescriptor(bad).ok);  // unknown user sha allowed before validation
    bad = d; bad.languages.push_back("bad lang"); CHECK(!validateModelDescriptor(bad).ok);

    ModelInstance i = instanceFor();
    CHECK(validateModelInstance(i).ok);
    CHECK(modelIntegrityStatusName(ModelIntegrityStatus::Corrupted) == std::string("CORRUPTED"));
    ModelIntegrityStatus integrity = ModelIntegrityStatus::Error;
    CHECK(parseModelIntegrityStatus("READY", &integrity) && integrity == ModelIntegrityStatus::Ready);
    CHECK(!parseModelIntegrityStatus("DISABLED", &integrity));  // old overlapped state removed
    CHECK(!parseModelIntegrityStatus("IMPORTING", &integrity)); // operation state, not integrity
    CHECK(isModelUsableForInference(ModelIntegrityStatus::Ready, true));
    CHECK(!isModelUsableForInference(ModelIntegrityStatus::Ready, false));  // disabled is enabled=false, integrity remains READY
    CHECK(!isModelUsableForInference(ModelIntegrityStatus::Corrupted, true));
    CHECK(!isModelUsableForInference(ModelIntegrityStatus::Missing, true));
    CHECK(!isModelUsableForInference(ModelIntegrityStatus::Incompatible, true));

    ModelInstance badI = i; badI.instanceId.clear(); CHECK(!validateModelInstance(badI).ok);
    badI = i; badI.modelId.clear(); CHECK(!validateModelInstance(badI).ok);
    badI = i; badI.actualSha256.clear(); CHECK(!validateModelInstance(badI).ok);  // READY requires real sha/size
    badI = i; badI.actualSizeBytes = 0; CHECK(!validateModelInstance(badI).ok);
    badI = i; badI.localPath = "../escape"; CHECK(!validateModelInstance(badI).ok);  // imported must be objects/sha256/...
    badI = i; badI.integrity = ModelIntegrityStatus::Corrupted; badI.actualSha256.clear(); CHECK(validateModelInstance(badI).ok); // corruption record keeps readability
    badI = i; badI.origin = ModelOrigin::Bundled; badI.localPath = "C:/bundled/models/ggml-tiny.bin"; CHECK(validateModelInstance(badI).ok);
    std::cout << "[ok] domain validation (" << gChecks << " checks so far)\n";
}

void testMigrationCreateAndRollback() {
    const fs::path dir = fs::current_path() / "test-tmp-registry-migration";
    std::error_code ec; fs::remove_all(dir, ec); fs::create_directories(dir, ec);
    const fs::path dbPath = dir / fs::u8path("registry-模型.db");
    sqlite3 *db = openRaw(dbPath);
    CHECK(db != nullptr);
    if (db) {
        CHECK(rawExec(db, "PRAGMA foreign_keys=ON"));
        CHECK(rawExec(db, "CREATE TABLE preexisting_data(id INTEGER PRIMARY KEY, value TEXT)"));
        CHECK(rawExec(db, "INSERT INTO preexisting_data(value) VALUES('keep-on-failure')"));
        CHECK(sqliteUserVersion(db).ok && sqliteUserVersion(db).value == 0);
        auto all = builtinModelRegistryMigrations();
        CHECK(all.size() == 1 && all[0].version == 1);
        auto migrated = runSqliteMigrations(db, all);
        CHECK(migrated.ok);
        CHECK(sqliteUserVersion(db).ok && sqliteUserVersion(db).value == 1);
        CHECK(currentModelRegistrySchemaVersion() == 1);
        CHECK(rawScalarInt(db, "SELECT count(*) FROM sqlite_master WHERE type='table' AND name IN "
                              "('model_descriptors','model_instances','model_engine_compatibility','model_registry_meta',"
                              "'model_operations','model_preferences')") == 6);
        CHECK(rawScalarInt(db, "SELECT count(*) FROM sqlite_master WHERE type='index' AND name='idx_model_instances_model'") == 1);
        CHECK(currentModelRegistrySchemaFingerprint().rfind("fnv1a64:", 0) == 0);
        // This migration DB deliberately also has preexisting_data (rollback fixture), so full schema fingerprint is not v1.
        CHECK(sqliteRegistrySchemaFingerprint(db).ok);
        CHECK(!validateSqliteRegistrySchema(db).ok);

        // A clean v1 DB created only by builtin migrations must match the expected fingerprint.
        const fs::path cleanFpPath = dir / "clean-v1.db";
        sqlite3 *cleanFp = openRaw(cleanFpPath);
        CHECK(cleanFp != nullptr);
        if (cleanFp) {
            CHECK(runSqliteMigrations(cleanFp, all).ok);
            auto cleanFpValue = sqliteRegistrySchemaFingerprint(cleanFp);
            CHECK(cleanFpValue.ok && cleanFpValue.value == currentModelRegistrySchemaFingerprint());
            auto cleanSnapshot = sqliteRegistrySchemaSnapshot(cleanFp);
            CHECK(cleanSnapshot.ok && cleanSnapshot.value == currentModelRegistrySchemaSnapshot());
            CHECK(cleanSnapshot.ok && cleanSnapshot.value.find("object|table|model_descriptors|") != std::string::npos);
            CHECK(validateSqliteRegistrySchema(cleanFp).ok);
            closeRaw(cleanFp);
        }

        // a failing v2 migration: first statement creates a table, second fails → whole v2 must rollback.
        auto withBad = all;
        withBad.push_back(SqliteMigration{2, "CREATE TABLE should_not_exist(id INTEGER); INSERT INTO no_such_table VALUES(1);"});
        auto failed = runSqliteMigrations(db, withBad);
        CHECK(!failed.ok && failed.error.code == ModelErrorCode::DatabaseError);
        CHECK(sqliteUserVersion(db).ok && sqliteUserVersion(db).value == 1);
        CHECK(rawScalarInt(db, "SELECT count(*) FROM sqlite_master WHERE name='should_not_exist'") == 0);
        CHECK(rawScalarInt(db, "SELECT count(*) FROM preexisting_data WHERE value='keep-on-failure'") == 1);  // old data intact
        CHECK(rawScalarInt(db, "SELECT count(*) FROM sqlite_master WHERE name='model_descriptors'") == 1);

        // valid v2 applies after rollback; reopening (re-running migrations) must be idempotent.
        auto goodV2 = all; goodV2.push_back(SqliteMigration{2, "CREATE TABLE test_v2(id INTEGER PRIMARY KEY);"});
        CHECK(runSqliteMigrations(db, goodV2).ok);
        CHECK(sqliteUserVersion(db).ok && sqliteUserVersion(db).value == 2);
        CHECK(rawScalarInt(db, "SELECT count(*) FROM sqlite_master WHERE name='test_v2'") == 1);
        CHECK(!validateSqliteRegistrySchema(db).ok);  // extra schema object changes fingerprint (v2 != built-in v1)
        CHECK(runSqliteMigrations(db, goodV2).ok);
        CHECK(sqliteUserVersion(db).value == 2);
        CHECK(rawScalarInt(db, "SELECT count(*) FROM preexisting_data WHERE value='keep-on-failure'") == 1);

        // a DB newer than supported must be rejected by supported-only runner.
        auto tooOld = runSqliteMigrations(db, all);
        CHECK(!tooOld.ok && tooOld.error.code == ModelErrorCode::IncompatibleRuntime);
        closeRaw(db);
    }
    fs::remove_all(dir, ec);
    std::cout << "[ok] real-file migration create / rollback / idempotence\n";
}

void testRepositoryCrudAndPersistence() {
    const fs::path dir = fs::current_path() / "test-tmp-registry-repo";
    std::error_code ec; fs::remove_all(dir, ec); fs::create_directories(dir, ec);
    const fs::path dbPath = dir / fs::u8path("registry-模型.db");
    {
        auto opened = SqliteModelRepository::open(pathU8(dbPath));
        CHECK(opened.ok);
        if (opened.ok) {
            auto repo = std::move(opened.value);
            CHECK(fs::is_regular_file(dbPath) && fs::file_size(dbPath) > 0);  // actual DB file on disk
            auto ver = repo->schemaVersion();
            CHECK(ver.ok && ver.value == 1);
            CHECK(repo->integrityCheck().ok);
            auto fp = repo->schemaFingerprint();
            CHECK(fp.ok && fp.value == currentModelRegistrySchemaFingerprint());

            ModelDescriptor d = descriptorFor();
            CHECK(repo->saveDescriptor(d).ok);
            auto gd = repo->getDescriptor(d.id);
            CHECK(gd.ok && gd.value.has_value());
            if (gd.ok && gd.value) {
                CHECK(gd.value->name == d.name && gd.value->format == d.format && gd.value->modelType == d.modelType);
                CHECK(gd.value->languages == d.languages);
                CHECK(gd.value->capabilities.supportsTranscription && !gd.value->capabilities.supportsLongAudioNative);
                CHECK(gd.value->capabilities.timestampCapability == TimestampCapability::None);
                CHECK(gd.value->sizeBytes == d.sizeBytes && gd.value->sha256 == d.sha256);
            }
            auto missingDescriptor = repo->getDescriptor("missing-model");
            CHECK(missingDescriptor.ok && !missingDescriptor.value.has_value());  // absent is a successful empty lookup

            // Upsert descriptor (update fields without losing row)
            d.version = "updated"; d.description += " (updated)";
            CHECK(repo->saveDescriptor(d).ok);
            auto listD = repo->listDescriptors();
            CHECK(listD.ok && listD.value.size() == 1 && listD.value[0].version == "updated");

            ModelInstance i = instanceFor();
            CHECK(repo->insertInstance(i).ok);
            auto gi = repo->getInstance(i.instanceId);
            CHECK(gi.ok && gi.value.has_value());
            if (gi.ok && gi.value) {
                CHECK(gi.value->modelId == i.modelId && gi.value->localPath == i.localPath);
                CHECK(gi.value->integrity == ModelIntegrityStatus::Ready && gi.value->enabled);
                CHECK(gi.value->actualSizeBytes == i.actualSizeBytes && gi.value->actualSha256 == i.actualSha256);
                CHECK(gi.value->importedAt == 1000 && gi.value->lastVerifiedAt == 2000);
            }
            auto dup = repo->insertInstance(i);
            CHECK(!dup.ok && dup.error.code == ModelErrorCode::AlreadyExists);
            ModelInstance orphan = instanceFor("inst-orphan", "no-such-model");
            CHECK(!repo->insertInstance(orphan).ok);  // FK

            ModelQuery q; q.modelId = i.modelId; q.integrity = ModelIntegrityStatus::Ready; q.enabled = true; q.origin = ModelOrigin::Imported;
            auto filtered = repo->listInstances(q);
            CHECK(filtered.ok && filtered.value.size() == 1 && filtered.value[0].instanceId == i.instanceId);
            q.integrity = ModelIntegrityStatus::Corrupted;
            auto filteredNone = repo->listInstances(q);
            CHECK(filteredNone.ok && filteredNone.value.empty());

            // enabled and integrity are orthogonal: corrupting does not erase user's enabled preference.
            CHECK(repo->updateInstanceIntegrity(i.instanceId, ModelIntegrityStatus::Corrupted, "sha256 mismatch", 3000).ok);
            auto corrupt = repo->getInstance(i.instanceId);
            CHECK(corrupt.ok && corrupt.value && corrupt.value->integrity == ModelIntegrityStatus::Corrupted);
            CHECK(corrupt.value && corrupt.value->enabled && !isModelUsableForInference(corrupt.value->integrity, corrupt.value->enabled));
            CHECK(corrupt.value && corrupt.value->errorMessage == "sha256 mismatch" && corrupt.value->lastVerifiedAt == 3000);
            CHECK(repo->setInstanceEnabled(i.instanceId, false).ok);
            auto disabled = repo->getInstance(i.instanceId);
            CHECK(disabled.ok && disabled.value && disabled.value->integrity == ModelIntegrityStatus::Corrupted);
            CHECK(disabled.value && !disabled.value->enabled);
            // ready with enabled=false is valid and distinguishable from corrupt/disabled.
            ModelInstance restored = *disabled.value;
            restored.integrity = ModelIntegrityStatus::Ready; restored.errorMessage.clear(); restored.lastVerifiedAt = 4000;
            CHECK(repo->updateInstance(restored).ok);
            auto readyDisabled = repo->getInstance(i.instanceId);
            CHECK(readyDisabled.ok && readyDisabled.value && readyDisabled.value->integrity == ModelIntegrityStatus::Ready && !readyDisabled.value->enabled);
            CHECK(repo->setInstanceEnabled(i.instanceId, true).ok);
            CHECK(repo->getInstance(i.instanceId).value->enabled);

            // FK RESTRICT: cannot erase descriptor while an instance references it.
            CHECK(!repo->eraseDescriptor(d.id).ok);
            CHECK(repo->eraseInstance(i.instanceId).ok);
            CHECK(!repo->eraseInstance(i.instanceId).ok);  // NotFound
            CHECK(repo->eraseDescriptor(d.id).ok);
            CHECK(!repo->eraseDescriptor(d.id).ok);
            CHECK(repo->listDescriptors().ok && repo->listDescriptors().value.empty());
            CHECK(repo->listInstances().ok && repo->listInstances().value.empty());

            // persistence fixtures: save before close, reopen and verify.
            CHECK(repo->saveDescriptor(descriptorFor("persist-model")).ok);
            CHECK(repo->insertInstance(instanceFor("persist-inst", "persist-model")).ok);
            CHECK(repo->setMeta("created_by", "phase2-test").ok);
        }
    }
    {   // Close above then reopen same file: schema is not recreated, records remain.
        auto reopened = SqliteModelRepository::open(pathU8(dbPath));
        CHECK(reopened.ok);
        if (reopened.ok) {
            auto repo = std::move(reopened.value);
            CHECK(repo->schemaVersion().ok && repo->schemaVersion().value == 1);
            auto d = repo->getDescriptor("persist-model");
            CHECK(d.ok && d.value && d.value->name == "Qwen3-ASR 0.6B Q8_0");
            auto i = repo->getInstance("persist-inst");
            CHECK(i.ok && i.value && i.value->integrity == ModelIntegrityStatus::Ready && i.value->enabled);
            auto m = repo->getMeta("created_by");
            CHECK(m.ok && m.value && *m.value == "phase2-test");
            CHECK(repo->integrityCheck().ok);
        }
    }
    fs::remove_all(dir, ec);
    std::cout << "[ok] repository CRUD / orthogonal enabled+integrity / reopen persistence\n";
}

void testAllTablesAndBackupRestore() {
    const fs::path dir = fs::current_path() / "test-tmp-registry-tables";
    std::error_code ec; fs::remove_all(dir, ec); fs::create_directories(dir, ec);
    const fs::path dbPath = dir / fs::u8path("registry.db");
    auto opened = SqliteModelRepository::open(pathU8(dbPath));
    CHECK(opened.ok);
    if (!opened.ok) return;
    auto repo = std::move(opened.value);

    // engine compatibility
    ModelDescriptor d = descriptorFor("comp-model");
    CHECK(repo->saveDescriptor(d).ok);
    EngineCompatibility c; c.modelId = d.id; c.engineId = "qwen3-asr"; c.engineVersionMin = "0.6.0"; c.runtimeRequirementsJson = R"({"platforms":["win32","linux","android"]})";
    CHECK(repo->upsertEngineCompatibility(c).ok);
    c.runtimeRequirementsJson = R"({"platforms":["win32","linux"],"gpu":"optional"})";
    CHECK(repo->upsertEngineCompatibility(c).ok);
    auto comp = repo->listEngineCompatibility(d.id);
    CHECK(comp.ok && comp.value.size() == 1 && comp.value[0].engineVersionMin == "0.6.0" && comp.value[0].runtimeRequirementsJson.find("gpu") != std::string::npos);
    CHECK(!repo->upsertEngineCompatibility(EngineCompatibility{}).ok);
    CHECK(repo->eraseEngineCompatibility(d.id, "qwen3-asr").ok);
    CHECK(!repo->eraseEngineCompatibility(d.id, "qwen3-asr").ok);

    // meta (also proves persistence of inserted data after backup)
    CHECK(repo->setMeta("schema_id", "echolrc-model-registry").ok);
    CHECK(repo->setMeta("schema_id", "echolrc-model-registry-v1").ok);
    auto mv = repo->getMeta("schema_id");
    CHECK(mv.ok && mv.value && *mv.value == "echolrc-model-registry-v1");
    CHECK(repo->getMeta("missing-key").ok && !repo->getMeta("missing-key").value.has_value());
    CHECK(repo->eraseMeta("schema_id").ok);
    CHECK(!repo->eraseMeta("schema_id").ok);

    // operations: stage transitions + terminal immutable history + retry as a new op.
    ModelOperation op; op.opType = "IMPORT"; op.instanceId = "pending-inst-1"; op.modelId = d.id; op.stage = "IMPORT_STARTED";
    op.payloadJson = R"({"descriptor":"comp-model","intent":"import"})"; op.objectSha256 = shaOfChar('b'); op.stagingPath = "staging/op1.part";
    auto opid = repo->insertOperation(op);
    CHECK(opid.ok && opid.value > 0);
    op.opId = opid.ok ? opid.value : 0;
    auto gotOp = repo->getOperation(op.opId);
    CHECK(gotOp.ok && gotOp.value && gotOp.value->stage == "IMPORT_STARTED" && gotOp.value->createdAt > 0);
    op.stage = "FILE_STAGED";
    CHECK(repo->updateOperation(op).ok);
    op.stage = "DB_COMMITTED";
    CHECK(repo->updateOperation(op).ok);
    op.stage = "IMPORT_STARTED";
    auto terminal = repo->updateOperation(op);
    CHECK(!terminal.ok && terminal.error.code == ModelErrorCode::InvalidState);
    CHECK(repo->getOperation(op.opId).value->stage == "DB_COMMITTED");  // history not rewritten
    // terminal record: cannot silently modify payload_json/error_message/other fields either
    ModelOperation tamper = *repo->getOperation(op.opId).value;
    tamper.payloadJson = R"({"tampered":true})"; tamper.errorMessage = "silently changed"; tamper.instanceId = "tampered-instance";
    auto tamperResult = repo->updateOperation(tamper);
    CHECK(!tamperResult.ok && tamperResult.error.code == ModelErrorCode::InvalidState);
    auto unchangedOp = repo->getOperation(op.opId).value;
    CHECK(unchangedOp && unchangedOp->payloadJson != R"({"tampered":true})" && unchangedOp->errorMessage.empty() && unchangedOp->instanceId == "pending-inst-1");
    ModelOperation retry = op; retry.opId = 0; retry.stage = "IMPORT_STARTED"; retry.errorMessage.clear();
    auto retryId = repo->insertOperation(retry);
    CHECK(retryId.ok && retryId.value > op.opId);
    auto failed = retry; failed.opId = retryId.value; failed.stage = "FAILED"; failed.errorMessage = "injected failure";
    CHECK(repo->updateOperation(failed).ok);
    failed.stage = "IMPORT_STARTED";
    CHECK(!repo->updateOperation(failed).ok && repo->getOperation(failed.opId).value->errorMessage == "injected failure");
    failed.stage = "FAILED"; failed.errorMessage = "silently rewritten failure";
    auto failedTamper = repo->updateOperation(failed);
    CHECK(!failedTamper.ok && failedTamper.error.code == ModelErrorCode::InvalidState);
    CHECK(repo->getOperation(failed.opId).value->errorMessage == "injected failure");
    auto ops = repo->listOperations();
    CHECK(ops.ok && ops.value.size() == 2 && ops.value[0].opId == op.opId && ops.value[1].opId == retryId.value);
    auto eraseTerminal = repo->eraseOperation(retryId.value);
    CHECK(!eraseTerminal.ok && eraseTerminal.error.code == ModelErrorCode::InvalidState);  // terminal history cannot be deleted via generic erase
    CHECK(repo->listOperations().value.size() == 2);
    ModelOperation removable; removable.opType = "UPDATE"; removable.instanceId = "removable-inst"; removable.stage = "IMPORT_STARTED";
    auto removableId = repo->insertOperation(removable);
    CHECK(removableId.ok && repo->eraseOperation(removableId.value).ok);
    CHECK(!repo->eraseOperation(removableId.value).ok);
    CHECK(repo->listOperations().value.size() == 2);

    // preferences + ON DELETE SET NULL + erase
    ModelDescriptor vadDesc = descriptorFor("vad-model");
    vadDesc.name = "Silero VAD"; vadDesc.modelType = ModelType::Vad; vadDesc.sha256 = shaOfChar('c'); vadDesc.sizeBytes = 1241056;
    vadDesc.capabilities = ModelCapabilities{}; vadDesc.capabilities.supportsTranscription = false;
    CHECK(repo->saveDescriptor(vadDesc).ok);
    ModelInstance vadInst = instanceFor("vad-inst", "vad-model");
    vadInst.localPath = "objects/sha256/cc/" + shaOfChar('c'); vadInst.actualSha256 = shaOfChar('c'); vadInst.actualSizeBytes = 1241056;
    CHECK(repo->insertInstance(vadInst).ok);
    // v0.6.6 Phase 2 修复：类型不匹配的偏好必须在写入前被拒绝（ASR 不能指向 VAD 实例）。
    auto mismatch = repo->setPreference(ModelType::Asr, vadInst.instanceId);
    CHECK(!mismatch.ok && mismatch.error.code == ModelErrorCode::InvalidMetadata);
    CHECK(repo->getPreference(ModelType::Asr).ok && !repo->getPreference(ModelType::Asr).value.has_value());
    CHECK(repo->setPreference(ModelType::Vad, vadInst.instanceId).ok);
    CHECK(repo->getPreference(ModelType::Vad).value && repo->getPreference(ModelType::Vad).value->instanceId == vadInst.instanceId);

    ModelInstance i = instanceFor("pref-inst", d.id);
    CHECK(repo->insertInstance(i).ok);
    CHECK(repo->setPreference(ModelType::Asr, i.instanceId).ok);
    auto pref = repo->getPreference(ModelType::Asr);
    CHECK(pref.ok && pref.value && pref.value->instanceId == i.instanceId && pref.value->updatedAt > 0);
    CHECK(repo->eraseInstance(i.instanceId).ok);
    auto prefAfterDelete = repo->getPreference(ModelType::Asr);
    CHECK(prefAfterDelete.ok && prefAfterDelete.value && prefAfterDelete.value->instanceId.empty());  // FK SET NULL
    CHECK(repo->erasePreference(ModelType::Asr).ok);
    CHECK(repo->getPreference(ModelType::Asr).ok && !repo->getPreference(ModelType::Asr).value.has_value());
    CHECK(!repo->erasePreference(ModelType::Asr).ok);
    CHECK(!repo->setPreference(ModelType::Asr, "does-not-exist").ok);  // FK: preference cannot point to absent instance
    CHECK(!repo->setPreference(ModelType::Vad, i.instanceId).ok);       // instance i was deleted above

    // backup/restore: snapshot before more mutations, mutate, restore, verify state returns.
    const fs::path backupPath = dir / fs::u8path("registry-backup.db");
    CHECK(!repo->setPreference(ModelType::Asr, "pref-inst").ok);  // deleted instance cannot become default
    ModelInstance i2 = instanceFor("backup-inst", d.id);
    i2.enabled = false;
    CHECK(repo->insertInstance(i2).ok);
    CHECK(repo->setPreference(ModelType::Asr, i2.instanceId).ok);
    CHECK(repo->setMeta("backup-marker", "before").ok);
    auto backup = repo->backupTo(pathU8(backupPath));
    CHECK(backup.ok && fs::is_regular_file(backupPath) && fs::file_size(backupPath) > 0);
    CHECK(repo->setMeta("backup-marker", "after").ok);
    CHECK(repo->setInstanceEnabled(i2.instanceId, true).ok);
    CHECK(repo->saveDescriptor(descriptorFor("extra-after-backup")).ok);
    auto restore = repo->restoreFromBackup(pathU8(backupPath));
    CHECK(restore.ok);
    auto marker = repo->getMeta("backup-marker");
    CHECK(marker.ok && marker.value && *marker.value == "before");
    auto restoredI2 = repo->getInstance(i2.instanceId);
    CHECK(restoredI2.ok && restoredI2.value && !restoredI2.value->enabled);
    CHECK(!repo->getDescriptor("extra-after-backup").value.has_value());
    CHECK(repo->getPreference(ModelType::Asr).ok && repo->getPreference(ModelType::Asr).value->instanceId == i2.instanceId);
    CHECK(repo->integrityCheck().ok);
    CHECK(repo->schemaVersion().ok && repo->schemaVersion().value == 1);
    // invalid backup must not corrupt live DB
    const fs::path junk = dir / "not-a-db.bin";
    { std::ofstream out(junk, std::ios::binary); out << "not sqlite"; }
    auto badRestore = repo->restoreFromBackup(pathU8(junk));
    CHECK(!badRestore.ok);
    CHECK(repo->integrityCheck().ok && repo->getMeta("backup-marker").ok && *repo->getMeta("backup-marker").value == "before");

    // 结构有效但 Schema version 高于当前程序：拒绝，原库不得改变（旧实现会先覆盖）。
    const fs::path highVersionDb = dir / "high-version.db";
    sqlite3 *raw = openRaw(highVersionDb);
    CHECK(raw != nullptr && rawExec(raw, "PRAGMA user_version=99;"));
    closeRaw(raw);
    auto highRestore = repo->restoreFromBackup(pathU8(highVersionDb));
    CHECK(!highRestore.ok && highRestore.error.code == ModelErrorCode::IncompatibleRuntime);
    CHECK(repo->integrityCheck().ok && repo->getMeta("backup-marker").ok && *repo->getMeta("backup-marker").value == "before");
    CHECK(repo->getDescriptor("extra-after-backup").ok && !repo->getDescriptor("extra-after-backup").value.has_value());

    // SQLite integrity_check 通过但 user_version=1 且 Schema 不符：拒绝，原库不得改变。
    const fs::path wrongSchemaDb = dir / "wrong-schema.db";
    raw = openRaw(wrongSchemaDb);
    CHECK(raw != nullptr && rawExec(raw, "CREATE TABLE wrong_table(x INTEGER); PRAGMA user_version=1;"));
    closeRaw(raw);
    auto wrongSchemaRestore = repo->restoreFromBackup(pathU8(wrongSchemaDb));
    CHECK(!wrongSchemaRestore.ok);
    CHECK(repo->integrityCheck().ok && repo->getMeta("backup-marker").ok && *repo->getMeta("backup-marker").value == "before");

    // 同名六表+所有列+同名 trigger 都齐，但结构细节不同（缺 FK / 缺 CHECK / trigger 定义弱化 / 缺索引）：
    // 旧验证会误接受；现在 Schema Fingerprint 必须拒绝且 live 原库不变，open() 也必须拒绝。
    const std::string cleanSchema = builtinModelRegistryMigrations().at(0).sql;
    auto makeTamperedSchema = [&](const std::string &name, const std::string &sql) -> fs::path {
        const fs::path p = dir / fs::u8path(name);
        sqlite3 *d = openRaw(p);
        CHECK(d != nullptr);
        if (d) {
            std::string full = sql + "\nPRAGMA user_version=1;";
            CHECK(rawExec(d, full.c_str()));
            closeRaw(d);
        }
        return p;
    };
    struct BadVariant { const char *name; std::string sql; };
    std::vector<BadVariant> badVariants;
    {
        std::string noFk = cleanSchema;
        const std::string fk = "REFERENCES model_descriptors(id) ON DELETE RESTRICT";
        const auto at = noFk.find(fk);
        CHECK(at != std::string::npos);
        if (at != std::string::npos) noFk.erase(at, fk.size());
        badVariants.push_back({"tampered-no-fk.db", noFk});
    }
    {
        std::string noCheck = cleanSchema;
        const std::string chk = "CHECK (integrity != 'READY' OR (actual_size_bytes > 0 AND length(actual_sha256) = 64)),";
        const auto at = noCheck.find(chk);
        CHECK(at != std::string::npos);
        if (at != std::string::npos) noCheck.erase(at, chk.size());
        badVariants.push_back({"tampered-no-check.db", noCheck});
    }
    {
        std::string weakTrigger = cleanSchema;
        const std::string trig = "BEFORE UPDATE ON model_operations";
        const auto at = weakTrigger.find(trig);
        CHECK(at != std::string::npos);
        if (at != std::string::npos) weakTrigger.replace(at, trig.size(), "BEFORE UPDATE OF stage ON model_operations");
        badVariants.push_back({"tampered-trigger.db", weakTrigger});
    }
    {
        std::string noIndex = cleanSchema;
        const std::string idx = "CREATE INDEX idx_model_instances_model ON model_instances(model_id);";
        const auto at = noIndex.find(idx);
        CHECK(at != std::string::npos);
        if (at != std::string::npos) noIndex.erase(at, idx.size());
        badVariants.push_back({"tampered-no-index.db", noIndex});
    }
    for (const auto &variant : badVariants) {
        const fs::path p = makeTamperedSchema(variant.name, variant.sql);
        sqlite3 *badRaw = openRaw(p);
        CHECK(badRaw != nullptr);
        if (badRaw) {
            auto badSnapshot = sqliteRegistrySchemaSnapshot(badRaw);
            CHECK(badSnapshot.ok && badSnapshot.value != currentModelRegistrySchemaSnapshot());  // direct full-snapshot inequality test
            closeRaw(badRaw);
        }
        auto openedBad = SqliteModelRepository::open(pathU8(p));
        CHECK(!openedBad.ok && openedBad.error.code == ModelErrorCode::DatabaseError);
        auto rejected = repo->restoreFromBackup(pathU8(p));
        CHECK(!rejected.ok && rejected.error.code == ModelErrorCode::DatabaseError);
        CHECK(rejected.error.message.find("fingerprint mismatch") != std::string::npos);
        CHECK(repo->integrityCheck().ok && repo->getMeta("backup-marker").ok && *repo->getMeta("backup-marker").value == "before");
        CHECK(repo->getDescriptor("extra-after-backup").ok && !repo->getDescriptor("extra-after-backup").value.has_value());
    }

    // 有效但较旧(v0)的 SQLite 备份：只在临时库上迁移到 v1，验证通过后才可替换。
    const fs::path emptyV0 = dir / "empty-v0.db";
    raw = openRaw(emptyV0);
    CHECK(raw != nullptr && rawExec(raw, "PRAGMA user_version=0;"));
    closeRaw(raw);
    auto v0Restore = repo->restoreFromBackup(pathU8(emptyV0));
    CHECK(v0Restore.ok);
    CHECK(repo->schemaVersion().ok && repo->schemaVersion().value == 1);
    CHECK(repo->listDescriptors().ok && repo->listDescriptors().value.empty());
    CHECK(repo->integrityCheck().ok);
    // restore original backup again so subsequent tests see original content.
    CHECK(repo->restoreFromBackup(pathU8(backupPath)).ok);
    CHECK(repo->getMeta("backup-marker").ok && *repo->getMeta("backup-marker").value == "before");

    // 恢复替换后注入错误：必须回滚到替换前的原库（不是回滚到备份）。
    CHECK(repo->setMeta("fault-marker", "keep-original").ok);
    RestoreFaults fault; fault.failAfterApply = true;
    auto faultRestore = repo->restoreFromBackup(pathU8(backupPath), fault);
    CHECK(!faultRestore.ok);
    CHECK(faultRestore.error.message.find("rolled back") != std::string::npos);
    CHECK(repo->getMeta("fault-marker").ok && repo->getMeta("fault-marker").value && *repo->getMeta("fault-marker").value == "keep-original");
    CHECK(repo->getMeta("backup-marker").ok && *repo->getMeta("backup-marker").value == "before");
    CHECK(repo->integrityCheck().ok);
    CHECK(!repo->backupTo("").ok);

    // 回滚失败注入：必须明确报告 rollback FAILED，并保留可人工恢复的安全快照（含替换前原始内容）。
    CHECK(repo->setMeta("rollback-failure-marker", "original-before-fault").ok);
    RestoreFaults rollbackFault; rollbackFault.failAfterApply = true; rollbackFault.failDuringRollback = true;
    auto rbFailed = repo->restoreFromBackup(pathU8(backupPath), rollbackFault);
    CHECK(!rbFailed.ok);
    CHECK(rbFailed.error.message.find("rollback FAILED") != std::string::npos);
    CHECK(rbFailed.error.message.find("safety snapshot retained at") != std::string::npos);
    fs::path retainedSnapshot;
    for (const auto &entry : fs::directory_iterator(dir)) {
        const std::string n = entry.path().filename().u8string();
        if (n.find(".pre-restore") != std::string::npos && n.size() >= 4 && n.substr(n.size() - 4) == ".bak") retainedSnapshot = entry.path();
    }
    CHECK(!retainedSnapshot.empty() && fs::is_regular_file(retainedSnapshot));
    if (!retainedSnapshot.empty()) {
        sqlite3 *safety = nullptr;
        CHECK(sqlite3_open_v2(pathU8(retainedSnapshot).c_str(), &safety, SQLITE_OPEN_READONLY | SQLITE_OPEN_FULLMUTEX, nullptr) == SQLITE_OK);
        if (safety) {
            CHECK(rawScalarText(safety, "PRAGMA integrity_check") == "ok");
            CHECK(rawScalarText(safety, "SELECT value FROM model_registry_meta WHERE key='rollback-failure-marker'") == "original-before-fault");
            CHECK(rawScalarText(safety, "SELECT value FROM model_registry_meta WHERE key='backup-marker'") == "before");
            sqlite3_close_v2(safety);
        }
    }
    // 回滚失败是故障注入路径；live 保留为备份内容（未声称恢复成功），安全快照可手工/程序恢复原库。
    CHECK(repo->getMeta("backup-marker").ok && repo->getMeta("backup-marker").value && *repo->getMeta("backup-marker").value == "before");
    fs::remove_all(dir, ec);
    std::cout << "[ok] engine compatibility / meta / operations / preferences / backup-restore\n";
}

}  // namespace

int main() {
    CHECK(std::string(sqlite3_libversion()) == "3.55.0");  // vendored SQLite actual runtime version
    std::cout << "[schema] v1 fingerprint: " << currentModelRegistrySchemaFingerprint() << "\n";
    testDomainValidation();
    testMigrationCreateAndRollback();
    testRepositoryCrudAndPersistence();
    testAllTablesAndBackupRestore();
    if (gFailures == 0) {
        std::cout << "ModelRegistry Phase 2 tests passed (" << gChecks << " checks)\n";
        return 0;
    }
    std::cerr << "ModelRegistry Phase 2 tests failed: " << gFailures << "/" << gChecks << " checks failed\n";
    return 1;
}
