// EchoLRC v0.6.6 Phase 2 — ModelDescriptor：模型的静态身份/声明。
// 本地文件实例见 model_instance.h；ModelDescriptor 不依赖任何引擎实现或 UI。
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "echolrc/model/model_capabilities.h"
#include "echolrc/model/model_error.h"

namespace echolrc {

enum class ModelType {
    Asr = 0,
    Vad,
    Alignment,
    Diarization,
    Punctuation,
    Unknown,
};

enum class ModelFormat {
    Unknown = 0,
    Gguf,
    Onnx,
    WhisperGgml,
    Safetensors,
    Ct2Directory,
};

inline const char *modelTypeName(ModelType type) {
    switch (type) {
        case ModelType::Asr: return "ASR";
        case ModelType::Vad: return "VAD";
        case ModelType::Alignment: return "ALIGNMENT";
        case ModelType::Diarization: return "DIARIZATION";
        case ModelType::Punctuation: return "PUNCTUATION";
        case ModelType::Unknown: return "UNKNOWN";
    }
    return "UNKNOWN";
}

inline bool parseModelType(std::string_view text, ModelType *out) {
    if (!out) return false;
    if (text == "ASR") { *out = ModelType::Asr; return true; }
    if (text == "VAD") { *out = ModelType::Vad; return true; }
    if (text == "ALIGNMENT") { *out = ModelType::Alignment; return true; }
    if (text == "DIARIZATION") { *out = ModelType::Diarization; return true; }
    if (text == "PUNCTUATION") { *out = ModelType::Punctuation; return true; }
    if (text == "UNKNOWN") { *out = ModelType::Unknown; return true; }
    return false;
}

inline const char *modelFormatName(ModelFormat format) {
    switch (format) {
        case ModelFormat::Gguf: return "GGUF";
        case ModelFormat::Onnx: return "ONNX";
        case ModelFormat::WhisperGgml: return "WHISPER_GGML";
        case ModelFormat::Safetensors: return "SAFETENSORS";
        case ModelFormat::Ct2Directory: return "CT2_DIRECTORY";
        case ModelFormat::Unknown: return "UNKNOWN";
    }
    return "UNKNOWN";
}

inline bool parseModelFormat(std::string_view text, ModelFormat *out) {
    if (!out) return false;
    if (text == "GGUF") { *out = ModelFormat::Gguf; return true; }
    if (text == "ONNX") { *out = ModelFormat::Onnx; return true; }
    if (text == "WHISPER_GGML") { *out = ModelFormat::WhisperGgml; return true; }
    if (text == "SAFETENSORS") { *out = ModelFormat::Safetensors; return true; }
    if (text == "CT2_DIRECTORY") { *out = ModelFormat::Ct2Directory; return true; }
    if (text == "UNKNOWN") { *out = ModelFormat::Unknown; return true; }
    return false;
}

inline bool isValidSha256(const std::string &text) {
    if (text.size() != 64) return false;
    for (unsigned char c : text) {
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) return false;
    }
    return true;
}

// 官方模型的 sha256 = manifest 预期值；用户模型在 Inspector/Importer 生成 descriptor 时
// 可以先留空，导入验证后把计算出的 actualSha256 写入 instance（后续 Phase 3/5 的导入器
// 也可以把用户模型的实际 sha 作为 descriptor 的内容摘要，但必须来自真实计算，不得猜）。
struct ModelDescriptor {
    std::string id;
    std::string name;
    std::string version;
    ModelFormat format = ModelFormat::Unknown;
    ModelType modelType = ModelType::Unknown;
    std::string architecture;
    std::vector<std::string> languages;
    ModelCapabilities capabilities;
    std::uint64_t sizeBytes = 0;
    std::string sha256;       // 预期内容摘要；空 = 未知/用户模型尚未记录（不能当成已校验）
    std::string source = "user";
    std::string description;
};

// 结构级合法性校验（不含文件 I/O / 哈希）。失败返回 INVALID_METADATA + 可读原因。
Result<void> validateModelDescriptor(const ModelDescriptor &descriptor);

}  // namespace echolrc
