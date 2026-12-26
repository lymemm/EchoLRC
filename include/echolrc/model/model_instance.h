// EchoLRC v0.6.6 Phase 2 — ModelInstance：本地模型实例；完整性状态与用户启用状态彻底分开。
#pragma once

#include <cstdint>
#include <string>
#include <string_view>

#include "echolrc/model/model_error.h"

namespace echolrc {

// 只描述“本地实例的完整性/可被引擎接受的状态”。不包含 DISABLED——是否启用是用户偏好 enabled，
// 不是完整性状态。IMPORTING/DELETING 属于 Phase 3+ 的 model_operations / 生命周期协调，不塞入本枚举。
enum class ModelIntegrityStatus {
    Verifying = 0,   // 尚未完成校验/正在重新校验；不可用于推理
    Ready,           // 文件存在、大小/SHA/格式校验通过；可被 Resolver 选取（还需 enabled=true）
    Corrupted,       // 文件损坏或摘要不匹配；不可推理
    Incompatible,    // 当前应用/引擎不支持该格式/架构/运行环境；不可推理
    Missing,         // 有实例记录但文件不存在；不可推理
    Error,           // 操作失败/未知 I/O 错误；保留 errorMessage；不可推理
};

inline const char *modelIntegrityStatusName(ModelIntegrityStatus status) {
    switch (status) {
        case ModelIntegrityStatus::Verifying: return "VERIFYING";
        case ModelIntegrityStatus::Ready: return "READY";
        case ModelIntegrityStatus::Corrupted: return "CORRUPTED";
        case ModelIntegrityStatus::Incompatible: return "INCOMPATIBLE";
        case ModelIntegrityStatus::Missing: return "MISSING";
        case ModelIntegrityStatus::Error: return "ERROR";
    }
    return "ERROR";
}

inline bool parseModelIntegrityStatus(std::string_view text, ModelIntegrityStatus *out) {
    if (!out) return false;
    if (text == "VERIFYING") { *out = ModelIntegrityStatus::Verifying; return true; }
    if (text == "READY") { *out = ModelIntegrityStatus::Ready; return true; }
    if (text == "CORRUPTED") { *out = ModelIntegrityStatus::Corrupted; return true; }
    if (text == "INCOMPATIBLE") { *out = ModelIntegrityStatus::Incompatible; return true; }
    if (text == "MISSING") { *out = ModelIntegrityStatus::Missing; return true; }
    if (text == "ERROR") { *out = ModelIntegrityStatus::Error; return true; }
    return false;
}

// 只有 READY && enabled 可以进入推理（后续 Resolver 必须强制；数据库不把 enabled 与完整性混为一个字段）。
inline bool isModelUsableForInference(ModelIntegrityStatus integrity, bool enabled) {
    return integrity == ModelIntegrityStatus::Ready && enabled;
}

enum class ModelOrigin {
    Bundled = 0,
    Imported,
    Legacy,
};

inline const char *modelOriginName(ModelOrigin origin) {
    switch (origin) {
        case ModelOrigin::Bundled: return "bundled";
        case ModelOrigin::Imported: return "imported";
        case ModelOrigin::Legacy: return "legacy";
    }
    return "legacy";
}

inline bool parseModelOrigin(std::string_view text, ModelOrigin *out) {
    if (!out) return false;
    if (text == "bundled") { *out = ModelOrigin::Bundled; return true; }
    if (text == "imported") { *out = ModelOrigin::Imported; return true; }
    if (text == "legacy") { *out = ModelOrigin::Legacy; return true; }
    return false;
}

struct ModelInstance {
    std::string instanceId;
    std::string modelId;
    std::string localPath;
    std::uint64_t actualSizeBytes = 0;
    std::string actualSha256;
    ModelIntegrityStatus integrity = ModelIntegrityStatus::Verifying;
    bool enabled = false;
    int64_t importedAt = 0;
    int64_t lastVerifiedAt = 0;
    ModelOrigin origin = ModelOrigin::Imported;
    std::string errorMessage;
};

// 结构级合法性校验（不访问文件系统）。importedAt 可 0 表示尚未填；READY 时要求
// actualSizeBytes>0 且 actualSha256 为合法 sha256（bundled 大模型也同样必须给出实际值）。
Result<void> validateModelInstance(const ModelInstance &instance);

}  // namespace echolrc
