// EchoLRC v0.6.6 Phase 3 — import/delete/recovery/GC coordinating ModelFileStore with SQLite journal.
#include "echolrc/model/model_file_store.h"

#include "echolrc/model/sqlite_model_repository.h"
#include "nlohmann/json.hpp"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <set>
#include <string>
#include <utility>

namespace echolrc {
namespace {

using json = nlohmann::json;

int64_t nowMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

std::string lowerSha(std::string sha) {
    for (char &c : sha) if (c >= 'A' && c <= 'F') c = static_cast<char>(c - 'A' + 'a');
    return sha;
}

bool isTerminalStage(const std::string &stage) {
    return stage == "DB_COMMITTED" || stage == "DB_DELETED" || stage == "FAILED";
}

std::string serializePayload(const ModelDescriptor &d, const ModelInstance &i) {
    json root;
    json desc = {
        {"id", d.id}, {"name", d.name}, {"version", d.version}, {"format", modelFormatName(d.format)},
        {"modelType", modelTypeName(d.modelType)}, {"architecture", d.architecture}, {"languages", d.languages},
        {"sizeBytes", d.sizeBytes}, {"sha256", d.sha256}, {"source", d.source}, {"description", d.description},
    };
    desc["capabilities"] = {
        {"supportsTranscription", d.capabilities.supportsTranscription},
        {"supportsTranslation", d.capabilities.supportsTranslation},
        {"timestampCapability", timestampCapabilityName(d.capabilities.timestampCapability)},
        {"supportsStreaming", d.capabilities.supportsStreaming},
        {"supportsSpeakerDiarization", d.capabilities.supportsSpeakerDiarization},
        {"supportsLongAudioNative", d.capabilities.supportsLongAudioNative},
    };
    root["descriptor"] = desc;
    root["instance"] = {
        {"instanceId", i.instanceId}, {"modelId", i.modelId}, {"localPath", i.localPath},
        {"actualSizeBytes", i.actualSizeBytes}, {"actualSha256", i.actualSha256},
        {"integrity", modelIntegrityStatusName(i.integrity)}, {"enabled", i.enabled},
        {"importedAt", i.importedAt}, {"lastVerifiedAt", i.lastVerifiedAt},
        {"origin", modelOriginName(i.origin)}, {"errorMessage", i.errorMessage},
    };
    return root.dump();
}

Result<std::pair<ModelDescriptor, ModelInstance>> parsePayload(const std::string &text) {
    try {
        const json root = json::parse(text);
        if (!root.contains("descriptor") || !root.contains("instance")) {
            return Result<std::pair<ModelDescriptor, ModelInstance>>::failure(ModelErrorCode::InvalidMetadata, "operation payload missing descriptor/instance");
        }
        const json d = root.at("descriptor");
        const json i = root.at("instance");
        ModelDescriptor desc;
        desc.id = d.at("id").get<std::string>();
        desc.name = d.at("name").get<std::string>();
        desc.version = d.value("version", std::string());
        if (!parseModelFormat(d.value("format", std::string("UNKNOWN")), &desc.format) ||
            !parseModelType(d.value("modelType", std::string("UNKNOWN")), &desc.modelType)) {
            return Result<std::pair<ModelDescriptor, ModelInstance>>::failure(ModelErrorCode::InvalidMetadata, "operation payload has invalid descriptor enums");
        }
        desc.architecture = d.value("architecture", std::string());
        desc.languages = d.value("languages", std::vector<std::string>{});
        desc.sizeBytes = d.value("sizeBytes", std::uint64_t{0});
        desc.sha256 = d.value("sha256", std::string());
        desc.source = d.value("source", std::string("user"));
        desc.description = d.value("description", std::string());
        if (d.contains("capabilities")) {
            const json c = d.at("capabilities");
            desc.capabilities.supportsTranscription = c.value("supportsTranscription", false);
            desc.capabilities.supportsTranslation = c.value("supportsTranslation", false);
            if (!parseTimestampCapability(c.value("timestampCapability", std::string("NONE")), &desc.capabilities.timestampCapability))
                return Result<std::pair<ModelDescriptor, ModelInstance>>::failure(ModelErrorCode::InvalidMetadata, "operation payload has invalid timestamp capability");
            desc.capabilities.supportsStreaming = c.value("supportsStreaming", false);
            desc.capabilities.supportsSpeakerDiarization = c.value("supportsSpeakerDiarization", false);
            desc.capabilities.supportsLongAudioNative = c.value("supportsLongAudioNative", false);
        }
        ModelInstance inst;
        inst.instanceId = i.at("instanceId").get<std::string>();
        inst.modelId = i.at("modelId").get<std::string>();
        inst.localPath = i.at("localPath").get<std::string>();
        inst.actualSizeBytes = i.at("actualSizeBytes").get<std::uint64_t>();
        inst.actualSha256 = lowerSha(i.at("actualSha256").get<std::string>());
        if (!parseModelIntegrityStatus(i.at("integrity").get<std::string>(), &inst.integrity) ||
            !parseModelOrigin(i.at("origin").get<std::string>(), &inst.origin)) {
            return Result<std::pair<ModelDescriptor, ModelInstance>>::failure(ModelErrorCode::InvalidMetadata, "operation payload has invalid instance enums");
        }
        inst.enabled = i.value("enabled", false);
        inst.importedAt = i.value("importedAt", int64_t{0});
        inst.lastVerifiedAt = i.value("lastVerifiedAt", int64_t{0});
        inst.errorMessage = i.value("errorMessage", std::string());
        const Result<void> dv = validateModelDescriptor(desc);
        if (!dv.ok) return Result<std::pair<ModelDescriptor, ModelInstance>>::failure(dv.error.code, "operation descriptor invalid: " + dv.error.message);
        const Result<void> iv = validateModelInstance(inst);
        if (!iv.ok) return Result<std::pair<ModelDescriptor, ModelInstance>>::failure(iv.error.code, "operation instance invalid: " + iv.error.message);
        return Result<std::pair<ModelDescriptor, ModelInstance>>::success({std::move(desc), std::move(inst)});
    } catch (const std::exception &e) {
        return Result<std::pair<ModelDescriptor, ModelInstance>>::failure(ModelErrorCode::InvalidMetadata, std::string("cannot parse operation payload: ") + e.what());
    }
}

void markFailed(SqliteModelRepository &repo, int64_t opId, const std::string &message) {
    auto got = repo.getOperation(opId);
    if (!got.ok || !got.value || isTerminalStage(got.value->stage)) return;
    auto op = *got.value;
    op.stage = "FAILED";
    op.errorMessage = message.substr(0, 4000);
    op.updatedAt = nowMs();
    (void)repo.updateOperation(op);
}

bool validInstanceId(const std::string &id) {
    if (id.empty() || id.size() > 128) return false;
    for (unsigned char c : id) if (c <= 0x20 || c == 0x7f) return false;
    return true;
}

bool pendingOpForInstance(const std::vector<ModelOperation> &ops, const std::string &instanceId) {
    for (const auto &op : ops) if (op.instanceId == instanceId && !isTerminalStage(op.stage)) return true;
    return false;
}

std::string shaFromQuarantineName(const std::string &relative) {
    const std::string name = std::filesystem::u8path(relative).filename().u8string();
    if (name.size() < 4 + 64 || name.compare(name.size() - 4, 4, ".bin") != 0) return {};
    const std::string candidate = name.substr(name.size() - 68, 64);
    return isValidSha256(candidate) ? lowerSha(candidate) : std::string();
}

}  // namespace

ModelFileService::ModelFileService(SqliteModelRepository &repository, IModelFileStore &fileStore,
                                   ModelLeaseProbe leaseProbe)
    : repository_(repository), fileStore_(fileStore), leaseProbe_(std::move(leaseProbe)) {}

Result<ModelInstance> ModelFileService::importFile(const std::string &sourcePath, const ModelDescriptor &descriptor,
                                                   const std::string &instanceId, const ModelFileStoreFaults &faults) {
    if (faults.checkpoint) faults.checkpoint("import:before-lock");
    auto lockResult = lockObserver_ ? fileStore_.beginExclusiveTransaction(ModelFileStoreTransactionObserver{lockObserver_})
                                   : fileStore_.beginExclusiveTransaction();
    if (!lockResult.ok) return Result<ModelInstance>::failure(lockResult.error.code, "acquire ObjectStore transaction lock failed: " + lockResult.error.message);
    auto storeTransaction = std::move(lockResult.value);
    (void)storeTransaction;  // RAII：覆盖整个 import/delete/recover/GC/reconcile 生命周期事务
    if (faults.checkpoint) faults.checkpoint("import:after-lock");
    const Result<void> descValid = validateModelDescriptor(descriptor);
    if (!descValid.ok) return Result<ModelInstance>::failure(descValid.error.code, descValid.error.message);
    if (!validInstanceId(instanceId)) return Result<ModelInstance>::failure(ModelErrorCode::InvalidMetadata, "invalid instanceId");
    auto existing = repository_.getInstance(instanceId);
    if (!existing.ok) return Result<ModelInstance>::failure(existing.error.code, existing.error.message);
    if (existing.value) return Result<ModelInstance>::failure(ModelErrorCode::AlreadyExists, "instance already exists: " + instanceId);

    ModelOperation op;
    op.opType = "IMPORT";
    op.instanceId = instanceId;
    op.modelId = descriptor.id;
    op.stage = "IMPORT_STARTED";
    op.payloadJson = "{}";
    auto opInsert = repository_.insertOperation(op);
    if (!opInsert.ok) return Result<ModelInstance>::failure(opInsert.error.code, opInsert.error.message);
    const int64_t opId = opInsert.value;
    auto opRead = repository_.getOperation(opId);
    if (!opRead.ok || !opRead.value) return Result<ModelInstance>::failure(ModelErrorCode::DatabaseError, "cannot load inserted import operation");
    op = *opRead.value;
    if (faults.checkpoint) faults.checkpoint("import:after-start");

    auto stagedRes = fileStore_.stageFile(std::to_string(opId), sourcePath, faults);
    if (!stagedRes.ok) {
        markFailed(repository_, opId, "staging failed: " + stagedRes.error.message);
        return Result<ModelInstance>::failure(stagedRes.error.code, stagedRes.error.message);
    }
    const StagedModelFile staged = stagedRes.value;
    if (!descriptor.sha256.empty() && lowerSha(descriptor.sha256) != staged.sha256) {
        fileStore_.discardStaged(staged);
        markFailed(repository_, opId, "computed sha256 does not match descriptor expected sha256");
        return Result<ModelInstance>::failure(ModelErrorCode::HashMismatch, "computed sha256 " + staged.sha256 + " does not match descriptor expected " + descriptor.sha256);
    }
    if (descriptor.sizeBytes > 0 && descriptor.sizeBytes != staged.sizeBytes) {
        fileStore_.discardStaged(staged);
        markFailed(repository_, opId, "size does not match descriptor expected size");
        return Result<ModelInstance>::failure(ModelErrorCode::SizeMismatch, "staged size " + std::to_string(staged.sizeBytes) + " does not match descriptor expected " + std::to_string(descriptor.sizeBytes));
    }

    auto rel = fileStore_.objectRelativePath(staged.sha256);
    if (!rel.ok) {
        fileStore_.discardStaged(staged);
        markFailed(repository_, opId, rel.error.message);
        return Result<ModelInstance>::failure(rel.error.code, rel.error.message);
    }
    ModelInstance inst;
    inst.instanceId = instanceId;
    inst.modelId = descriptor.id;
    inst.localPath = rel.value;
    inst.actualSizeBytes = staged.sizeBytes;
    inst.actualSha256 = staged.sha256;
    inst.integrity = ModelIntegrityStatus::Ready;
    inst.enabled = true;
    inst.origin = ModelOrigin::Imported;
    inst.importedAt = nowMs();
    inst.lastVerifiedAt = inst.importedAt;
    op.stage = "FILE_STAGED";
    op.stagingPath = staged.relativePath;
    op.objectSha256 = staged.sha256;
    op.payloadJson = serializePayload(descriptor, inst);
    op.updatedAt = nowMs();
    auto journalStaged = repository_.updateOperation(op);
    if (!journalStaged.ok) {
        fileStore_.discardStaged(staged);
        markFailed(repository_, opId, "journal FILE_STAGED failed: " + journalStaged.error.message);
        return Result<ModelInstance>::failure(journalStaged.error.code, journalStaged.error.message);
    }
    if (faults.checkpoint) faults.checkpoint("import:before-object-commit");
    auto committed = fileStore_.commitStaged(staged, faults);
    if (!committed.ok) {
        fileStore_.discardStaged(staged);
        markFailed(repository_, opId, "object commit failed: " + committed.error.message);
        return Result<ModelInstance>::failure(committed.error.code, committed.error.message);
    }
    op.stage = "FILE_COMMITTED";
    op.stagingPath.clear();
    op.updatedAt = nowMs();
    auto journalCommitted = repository_.updateOperation(op);
    if (!journalCommitted.ok) {
        // object 已在 objects/ 且 operation 仍 FILE_STAGED；启动 recovery 会检测 object 并完成 DB 提交。
        return Result<ModelInstance>::failure(journalCommitted.error.code, journalCommitted.error.message);
    }
    if (faults.checkpoint) faults.checkpoint("import:after-file-commit");
    if (faults.checkpoint) faults.checkpoint("import:before-db-commit");
    auto dbCommit = repository_.commitImportOperation(descriptor, inst, opId);
    if (!dbCommit.ok) return Result<ModelInstance>::failure(dbCommit.error.code, "commitImportOperation failed: " + dbCommit.error.message);
    return Result<ModelInstance>::success(inst);
}

Result<void> ModelFileService::deleteInstance(const std::string &instanceId, const ModelFileStoreFaults &faults) {
    if (faults.checkpoint) faults.checkpoint("delete:before-lock");
    auto lockResult = lockObserver_ ? fileStore_.beginExclusiveTransaction(ModelFileStoreTransactionObserver{lockObserver_})
                                   : fileStore_.beginExclusiveTransaction();
    if (!lockResult.ok) return Result<void>::failure(lockResult.error.code, "acquire ObjectStore transaction lock failed: " + lockResult.error.message);
    auto storeTransaction = std::move(lockResult.value);
    (void)storeTransaction;  // RAII：覆盖整个 import/delete/recover/GC/reconcile 生命周期事务
    if (faults.checkpoint) faults.checkpoint("delete:after-lock");
    auto got = repository_.getInstance(instanceId);
    if (!got.ok) return Result<void>::failure(got.error.code, got.error.message);
    if (!got.value) return Result<void>::failure(ModelErrorCode::NotFound, "model instance not found: " + instanceId);
    const ModelInstance inst = *got.value;
    if (leaseProbe_ && leaseProbe_(instanceId, inst.actualSha256)) {
        return Result<void>::failure(ModelErrorCode::ModelInUse, "model instance is currently held by an active task lease: " + instanceId);
    }
    auto ops = repository_.listOperations();
    if (!ops.ok) return Result<void>::failure(ops.error.code, ops.error.message);
    if (pendingOpForInstance(ops.value, instanceId)) {
        return Result<void>::failure(ModelErrorCode::InvalidState, "model instance has an unfinished operation; run recovery first: " + instanceId);
    }
    auto allInstances = repository_.listInstances();
    if (!allInstances.ok) return Result<void>::failure(allInstances.error.code, allInstances.error.message);
    bool shared = false;
    for (const auto &other : allInstances.value) {
        if (other.instanceId != instanceId && other.origin == ModelOrigin::Imported &&
            other.localPath == inst.localPath && other.actualSha256 == inst.actualSha256) { shared = true; break; }
    }
    const bool managedObject = inst.origin == ModelOrigin::Imported && inst.localPath.rfind("objects/sha256/", 0) == 0;

    ModelOperation op;
    op.opType = "DELETE";
    op.instanceId = instanceId;
    op.modelId = inst.modelId;
    op.stage = "DELETE_STARTED";
    op.objectSha256 = inst.actualSha256;
    op.payloadJson = "{}";
    auto inserted = repository_.insertOperation(op);
    if (!inserted.ok) return Result<void>::failure(inserted.error.code, inserted.error.message);
    const int64_t opId = inserted.value;
    if (faults.checkpoint) faults.checkpoint("delete:after-start");

    if (!managedObject || shared) {
        // 共享 object 或 bundled/legacy：只移除本 DB 引用，绝不移动/删除别的实例仍在用的物理文件。
        auto done = repository_.finishDeleteOperation(opId, instanceId);
        if (!done.ok) { markFailed(repository_, opId, done.error.message); return done; }
        return Result<void>::success();
    }

    auto quarantine = fileStore_.quarantineObject(inst.actualSha256, std::to_string(opId), faults);
    if (!quarantine.ok) {
        markFailed(repository_, opId, "quarantine failed: " + quarantine.error.message);
        return Result<void>::failure(quarantine.error.code, quarantine.error.message);
    }
    auto opNow = repository_.getOperation(opId);
    if (!opNow.ok || !opNow.value) return Result<void>::failure(ModelErrorCode::DatabaseError, "cannot reload delete operation");
    op = *opNow.value;
    op.stage = "FILE_QUARANTINED";
    op.quarantinePath = quarantine.value;
    op.updatedAt = nowMs();
    auto jq = repository_.updateOperation(op);
    if (!jq.ok) {
        auto restored = fileStore_.restoreQuarantined(quarantine.value, inst.actualSha256, faults);
        if (restored.ok) markFailed(repository_, opId, "journal update failed; quarantined object restored");
        return Result<void>::failure(ModelErrorCode::DatabaseError,
                                     "delete journal FILE_QUARANTINED failed: " + jq.error.message +
                                         (restored.ok ? "; object restored to objects store" : "; object remains in quarantine at " + quarantine.value));
    }
    if (faults.checkpoint) faults.checkpoint("delete:after-quarantine");
    auto finished = repository_.finishDeleteOperation(opId, instanceId);
    if (!finished.ok) {
        auto restored = fileStore_.restoreQuarantined(quarantine.value, inst.actualSha256, faults);
        if (restored.ok) {
            markFailed(repository_, opId, "finish delete failed; quarantined object restored: " + finished.error.message);
            return Result<void>::failure(finished.error.code, "delete DB commit failed; object restored: " + finished.error.message);
        }
        return Result<void>::failure(ModelErrorCode::DatabaseError,
                                     "delete DB commit failed and quarantine restore failed: " + finished.error.message +
                                         "; quarantine retained at " + quarantine.value);
    }
    return Result<void>::success();
}

Result<int> ModelFileService::recoverPendingOperations(const ModelFileStoreFaults &faults) {
    if (faults.checkpoint) faults.checkpoint("recover:before-lock");
    auto lockResult = lockObserver_ ? fileStore_.beginExclusiveTransaction(ModelFileStoreTransactionObserver{lockObserver_})
                                   : fileStore_.beginExclusiveTransaction();
    if (!lockResult.ok) return Result<int>::failure(lockResult.error.code, "acquire ObjectStore transaction lock failed: " + lockResult.error.message);
    auto storeTransaction = std::move(lockResult.value);
    (void)storeTransaction;  // RAII：覆盖整个 import/delete/recover/GC/reconcile 生命周期事务
    if (faults.checkpoint) faults.checkpoint("recover:after-lock");
    auto opsRes = repository_.listOperations();
    if (!opsRes.ok) return Result<int>::failure(opsRes.error.code, opsRes.error.message);
    int actions = 0;
    for (ModelOperation op : opsRes.value) {
        if (isTerminalStage(op.stage)) continue;
        if (op.opType == "IMPORT") {
            if (op.stage == "IMPORT_STARTED") {
                if (!op.stagingPath.empty()) (void)fileStore_.discardStaged({op.stagingPath, op.objectSha256, 0});
                // Crash can happen after stageFile wrote/fynced but before journal FILE_STAGED recorded stagingPath.
                // The deterministic temporary path is staging/import-<opId>.part; cleanup it as well.
                (void)fileStore_.discardStaged({"staging/import-" + std::to_string(op.opId) + ".part", op.objectSha256, 0});
                markFailed(repository_, op.opId, "recovered: import interrupted before staging completed");
                ++actions;
                continue;
            }
            auto payload = parsePayload(op.payloadJson);
            if (!payload.ok) {
                markFailed(repository_, op.opId, "recovered: invalid import payload: " + payload.error.message);
                ++actions;
                continue;
            }
            const ModelDescriptor descriptor = payload.value.first;
            const ModelInstance inst = payload.value.second;
            if (op.stage == "FILE_STAGED") {
                bool objectReady = false;
                const bool hasStaging = !op.stagingPath.empty();
                if (hasStaging) {
                    StagedModelFile staged{op.stagingPath, inst.actualSha256, inst.actualSizeBytes};
                    auto committed = fileStore_.commitStaged(staged, faults);
                    if (committed.ok) {
                        objectReady = true;
                    } else {
                        auto existingObject = fileStore_.objectExists(inst.actualSha256, inst.actualSizeBytes);
                        if (existingObject.ok && existingObject.value) {
                            (void)fileStore_.discardStaged(staged);
                            objectReady = true;
                        }
                    }
                } else {
                    auto existingObject = fileStore_.objectExists(inst.actualSha256, inst.actualSizeBytes);
                    if (existingObject.ok && existingObject.value) objectReady = true;
                }
                if (!objectReady) {
                    markFailed(repository_, op.opId, "recovered: FILE_STAGED but neither valid staging nor object exists");
                    ++actions;
                    continue;
                }
                auto refreshed = repository_.getOperation(op.opId);
                if (!refreshed.ok || !refreshed.value) return Result<int>::failure(ModelErrorCode::DatabaseError, "recovery cannot reload import operation");
                op = *refreshed.value;
                op.stage = "FILE_COMMITTED";
                op.stagingPath.clear();
                op.updatedAt = nowMs();
                auto upd = repository_.updateOperation(op);
                if (!upd.ok) return Result<int>::failure(upd.error.code, "recovery journal advance failed: " + upd.error.message);
                ++actions;
            }
            if (op.stage == "FILE_COMMITTED") {
                auto obj = fileStore_.objectExists(inst.actualSha256, inst.actualSizeBytes);
                if (!obj.ok || !obj.value) {
                    markFailed(repository_, op.opId, "recovered: FILE_COMMITTED object is missing/invalid");
                    ++actions;
                    continue;
                }
                auto existingInst = repository_.getInstance(op.instanceId);
                if (!existingInst.ok) return Result<int>::failure(existingInst.error.code, existingInst.error.message);
                if (existingInst.value) {
                    auto refreshed = repository_.getOperation(op.opId);
                    if (refreshed.ok && refreshed.value && !isTerminalStage(refreshed.value->stage)) {
                        refreshed.value->stage = "DB_COMMITTED";
                        refreshed.value->updatedAt = nowMs();
                        auto upd = repository_.updateOperation(*refreshed.value);
                        if (!upd.ok) return Result<int>::failure(upd.error.code, upd.error.message);
                    }
                    ++actions;
                    continue;
                }
                auto dbc = repository_.commitImportOperation(descriptor, inst, op.opId);
                if (!dbc.ok) return Result<int>::failure(dbc.error.code, "recovery DB commit failed: " + dbc.error.message);
                ++actions;
                continue;
            }
            // Unknown or unexpected import stage: preserve record but make terminal failure explicit.
            markFailed(repository_, op.opId, "recovered: unknown import stage " + op.stage);
            ++actions;
            continue;
        }
        if (op.opType == "DELETE") {
            if (op.stage == "DELETE_STARTED") {
                auto inst = repository_.getInstance(op.instanceId);
                if (!inst.ok) return Result<int>::failure(inst.error.code, inst.error.message);
                if (!inst.value) {
                    auto refreshed = repository_.getOperation(op.opId);
                    if (!refreshed.ok || !refreshed.value) return Result<int>::failure(ModelErrorCode::DatabaseError, "recovery cannot reload delete operation");
                    auto next = *refreshed.value;
                    next.stage = "DB_DELETED";
                    next.updatedAt = nowMs();
                    auto upd = repository_.updateOperation(next);
                    if (!upd.ok) return Result<int>::failure(upd.error.code, upd.error.message);
                } else {
                    // Crash window: object was renamed into quarantine but operation journal still says DELETE_STARTED.
                    // Object is absent from objects/; look for the deterministic quarantine target for this op.
                    auto qList = fileStore_.listQuarantineRelative();
                    if (!qList.ok) return Result<int>::failure(qList.error.code, qList.error.message);
                    const std::string expectedQ = "quarantine/" + std::to_string(op.opId) + "-" + lowerSha(inst.value->actualSha256) + ".bin";
                    if (std::find(qList.value.begin(), qList.value.end(), expectedQ) != qList.value.end()) {
                        auto refreshed = repository_.getOperation(op.opId);
                        if (!refreshed.ok || !refreshed.value) return Result<int>::failure(ModelErrorCode::DatabaseError, "recovery cannot reload delete operation");
                        auto next = *refreshed.value;
                        next.stage = "FILE_QUARANTINED";
                        next.quarantinePath = expectedQ;
                        next.updatedAt = nowMs();
                        auto upd = repository_.updateOperation(next);
                        if (!upd.ok) return Result<int>::failure(upd.error.code, "recovery delete quarantine journal failed: " + upd.error.message);
                        auto finished = repository_.finishDeleteOperation(op.opId, op.instanceId);
                        if (!finished.ok) return Result<int>::failure(finished.error.code, "recovery delete completion failed: " + finished.error.message);
                    } else {
                        markFailed(repository_, op.opId, "recovered: delete interrupted before quarantine; original instance untouched");
                    }
                }
                ++actions;
                continue;
            }
            if (op.stage == "FILE_QUARANTINED") {
                auto inst = repository_.getInstance(op.instanceId);
                if (!inst.ok) return Result<int>::failure(inst.error.code, inst.error.message);
                if (inst.value) {
                    auto finished = repository_.finishDeleteOperation(op.opId, op.instanceId);
                    if (!finished.ok) return Result<int>::failure(finished.error.code, "recovery delete completion failed: " + finished.error.message);
                } else {
                    auto refreshed = repository_.getOperation(op.opId);
                    if (!refreshed.ok || !refreshed.value) return Result<int>::failure(ModelErrorCode::DatabaseError, "recovery cannot reload quarantine operation");
                    auto next = *refreshed.value;
                    next.stage = "DB_DELETED";
                    next.updatedAt = nowMs();
                    auto upd = repository_.updateOperation(next);
                    if (!upd.ok) return Result<int>::failure(upd.error.code, upd.error.message);
                }
                ++actions;
                continue;
            }
            ++actions;
            continue;
        }
        ++actions;
    }
    return Result<int>::success(actions);
}

Result<void> ModelFileService::verifyObject(const std::string &sha256, std::uint64_t expectedSizeBytes) const {
    auto lockResult = lockObserver_ ? fileStore_.beginExclusiveTransaction(ModelFileStoreTransactionObserver{lockObserver_})
                                   : fileStore_.beginExclusiveTransaction();
    if (!lockResult.ok) return Result<void>::failure(lockResult.error.code, "acquire ObjectStore transaction lock failed: " + lockResult.error.message);
    auto storeTransaction = std::move(lockResult.value);
    (void)storeTransaction;  // RAII：覆盖整个 import/delete/recover/GC/reconcile 生命周期事务
    auto exists = fileStore_.objectExists(sha256, expectedSizeBytes);
    if (!exists.ok) return Result<void>::failure(exists.error.code, exists.error.message);
    if (!exists.value) return Result<void>::failure(ModelErrorCode::FileNotFound, "object not found: " + sha256);
    return Result<void>::success();
}

Result<int> ModelFileService::reconcileInstances() {
    auto lockResult = lockObserver_ ? fileStore_.beginExclusiveTransaction(ModelFileStoreTransactionObserver{lockObserver_})
                                   : fileStore_.beginExclusiveTransaction();
    if (!lockResult.ok) return Result<int>::failure(lockResult.error.code, "acquire ObjectStore transaction lock failed: " + lockResult.error.message);
    auto storeTransaction = std::move(lockResult.value);
    (void)storeTransaction;  // RAII：覆盖整个 import/delete/recover/GC/reconcile 生命周期事务
    auto instances = repository_.listInstances();
    if (!instances.ok) return Result<int>::failure(instances.error.code, instances.error.message);
    int changed = 0;
    for (const auto &inst : instances.value) {
        if (inst.origin != ModelOrigin::Imported || inst.localPath.rfind("objects/sha256/", 0) != 0) continue;
        if (inst.integrity != ModelIntegrityStatus::Ready && inst.integrity != ModelIntegrityStatus::Missing && inst.integrity != ModelIntegrityStatus::Corrupted) continue;
        auto exists = fileStore_.objectExists(inst.actualSha256, inst.actualSizeBytes);
        bool usable = exists.ok && exists.value;
        ModelIntegrityStatus desired = ModelIntegrityStatus::Ready;
        std::string errorMessage;
        if (!exists.ok) {
            if (exists.error.code == ModelErrorCode::HashMismatch || exists.error.code == ModelErrorCode::SizeMismatch) {
                desired = ModelIntegrityStatus::Corrupted;
            } else if (exists.error.code == ModelErrorCode::FileNotFound || exists.error.code == ModelErrorCode::FileOperationFailed) {
                desired = ModelIntegrityStatus::Missing;
            } else {
                desired = ModelIntegrityStatus::Error;
            }
            errorMessage = "reconcile: " + exists.error.message;
        } else if (!exists.value) {
            desired = ModelIntegrityStatus::Missing;
            errorMessage = "reconcile: object file is missing";
        }
        if (!usable && inst.integrity != desired) {
            auto updated = repository_.updateInstanceIntegrity(inst.instanceId, desired, errorMessage, inst.lastVerifiedAt);
            if (!updated.ok) return Result<int>::failure(updated.error.code, "reconcile update failed: " + updated.error.message);
            ++changed;
        } else if (usable && inst.integrity != ModelIntegrityStatus::Ready) {
            auto updated = repository_.updateInstanceIntegrity(inst.instanceId, ModelIntegrityStatus::Ready, "", nowMs());
            if (!updated.ok) return Result<int>::failure(updated.error.code, "reconcile update failed: " + updated.error.message);
            ++changed;
        }
    }
    return Result<int>::success(changed);
}

Result<int> ModelFileService::collectGarbage(const ModelFileStoreFaults &faults) {
    if (faults.checkpoint) faults.checkpoint("gc:before-lock");
    auto lockResult = lockObserver_ ? fileStore_.beginExclusiveTransaction(ModelFileStoreTransactionObserver{lockObserver_})
                                   : fileStore_.beginExclusiveTransaction();
    if (!lockResult.ok) return Result<int>::failure(lockResult.error.code, "acquire ObjectStore transaction lock failed: " + lockResult.error.message);
    auto storeTransaction = std::move(lockResult.value);
    (void)storeTransaction;  // RAII：覆盖整个 import/delete/recover/GC/reconcile 生命周期事务
    if (faults.checkpoint) faults.checkpoint("gc:after-lock");
    auto instances = repository_.listInstances();
    if (!instances.ok) return Result<int>::failure(instances.error.code, instances.error.message);
    auto operations = repository_.listOperations();
    if (!operations.ok) return Result<int>::failure(operations.error.code, operations.error.message);
    std::set<std::string> referencedShas;
    for (const auto &inst : instances.value) {
        if (inst.origin == ModelOrigin::Imported && inst.localPath.rfind("objects/sha256/", 0) == 0 && isValidSha256(inst.actualSha256)) {
            referencedShas.insert(lowerSha(inst.actualSha256));
        }
    }
    std::set<std::string> pendingShas;
    std::set<std::string> pendingQuarantine;
    for (const auto &op : operations.value) {
        if (isTerminalStage(op.stage)) continue;
        if (!op.objectSha256.empty() && isValidSha256(op.objectSha256)) pendingShas.insert(lowerSha(op.objectSha256));
        if (!op.quarantinePath.empty()) pendingQuarantine.insert(op.quarantinePath);
    }
    const bool probe = static_cast<bool>(leaseProbe_);
    // 测试/故障注入点：此时引用集合与 pending 集合已读取；整个 GC 仍持有生命周事务锁，
    // 因此 import/delete 不可能插入到扫描与移动之间。
    if (faults.checkpoint) faults.checkpoint("gc:after-reference-scan");
    auto objectShas = fileStore_.listObjectShas();
    if (!objectShas.ok) return Result<int>::failure(objectShas.error.code, objectShas.error.message);
    const std::set<std::string> objectShaSet(objectShas.value.begin(), objectShas.value.end());
    int collected = 0;
    for (const auto &sha : objectShas.value) {
        if (referencedShas.count(sha) || pendingShas.count(sha)) continue;
        if (probe && leaseProbe_(std::string(), sha)) continue;  // Phase4 ModelLease 接入点；活动租约阻止回收
        auto moved = fileStore_.quarantineObject(sha, "gc-" + sha.substr(0, 24), faults);
        if (!moved.ok) return Result<int>::failure(moved.error.code, "GC quarantine failed for " + sha + ": " + moved.error.message);
        ++collected;
    }
    auto quarantined = fileStore_.listQuarantineRelative();
    if (!quarantined.ok) return Result<int>::failure(quarantined.error.code, quarantined.error.message);
    for (const auto &relative : quarantined.value) {
        const std::string sha = shaFromQuarantineName(relative);
        if (pendingQuarantine.count(relative)) continue;
        if (!sha.empty() && pendingShas.count(sha)) continue;
        // 若该 SHA 仍被实例引用，只有 objects/ 中已存在活跃对象时才可清理 quarantine 里的重复副本；
        // 若 objects/ 中不存在，则 quarantine 可能是最后一份，必须保留。
        if (!sha.empty() && referencedShas.count(sha) && objectShaSet.count(sha) == 0) continue;
        if (probe && !sha.empty() && leaseProbe_(std::string(), sha)) continue;
        auto purged = fileStore_.purgeQuarantine(relative);
        if (!purged.ok) return Result<int>::failure(purged.error.code, "GC purge failed for " + relative + ": " + purged.error.message);
        ++collected;
    }
    return Result<int>::success(collected);
}

}  // namespace echolrc
