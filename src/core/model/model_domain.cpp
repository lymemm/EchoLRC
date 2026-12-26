// EchoLRC v0.6.6 Phase 2 — 领域值对象的无 I/O 校验。
#include "echolrc/model/model_descriptor.h"
#include "echolrc/model/model_instance.h"

#include <cctype>

namespace echolrc {
namespace {

Result<void> invalid(const std::string &message) {
    return Result<void>::failure(ModelErrorCode::InvalidMetadata, message);
}

bool hasControlOrSpace(const std::string &text) {
    for (unsigned char c : text) {
        if (std::isspace(c) || std::iscntrl(c)) return true;
    }
    return false;
}

}  // namespace

Result<void> validateModelDescriptor(const ModelDescriptor &descriptor) {
    if (descriptor.id.empty() || descriptor.id.size() > 128) {
        return invalid("model descriptor id must be non-empty and <= 128 bytes");
    }
    if (hasControlOrSpace(descriptor.id)) {
        return invalid("model descriptor id must not contain whitespace/control characters");
    }
    if (descriptor.name.empty()) return invalid("model descriptor name must be non-empty");
    if (!isValidSha256(descriptor.sha256) && !descriptor.sha256.empty()) {
        return invalid("model descriptor sha256 must be empty or 64 hex characters");
    }
    // languages 去重/规范由调用方负责；这里拒绝空语言与带控制字符的语言标签。
    for (const auto &language : descriptor.languages) {
        if (language.empty() || language.size() > 32 || hasControlOrSpace(language)) {
            return invalid("model descriptor language tag is invalid: '" + language + "'");
        }
    }
    if (descriptor.source.size() > 256) return invalid("model descriptor source is too long");
    if (descriptor.description.size() > 8192) return invalid("model descriptor description is too long");
    return Result<void>::success();
}

Result<void> validateModelInstance(const ModelInstance &instance) {
    if (instance.instanceId.empty() || instance.instanceId.size() > 128 || hasControlOrSpace(instance.instanceId)) {
        return invalid("model instance id must be non-empty (<=128) without whitespace/control characters");
    }
    if (instance.modelId.empty() || instance.modelId.size() > 128 || hasControlOrSpace(instance.modelId)) {
        return invalid("model instance modelId must be non-empty (<=128) without whitespace/control characters");
    }
    if (instance.localPath.empty() || instance.localPath.size() > 4096) {
        return invalid("model instance localPath must be non-empty and <= 4096 bytes");
    }
    if (!instance.actualSha256.empty() && !isValidSha256(instance.actualSha256)) {
        return invalid("model instance actualSha256 must be empty or 64 hex characters");
    }
    if (instance.importedAt < 0 || instance.lastVerifiedAt < 0) {
        return invalid("model instance timestamps must be >= 0");
    }
    if (instance.integrity == ModelIntegrityStatus::Ready) {
        if (instance.actualSizeBytes == 0) return invalid("READY model instance requires actualSizeBytes > 0");
        if (!isValidSha256(instance.actualSha256)) return invalid("READY model instance requires a 64-hex actualSha256");
    }
    if (instance.origin == ModelOrigin::Imported &&
        (instance.localPath.rfind("objects/sha256/", 0) != 0 || instance.localPath.find("..") != std::string::npos)) {
        return invalid("imported model instance must use a relative objects/sha256/ path without '..'");
    }
    if (instance.errorMessage.size() > 4096) return invalid("model instance errorMessage is too long");
    return Result<void>::success();
}

}  // namespace echolrc
