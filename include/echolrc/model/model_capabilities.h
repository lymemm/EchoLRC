// EchoLRC v0.6.6 Phase 2 — 模型静态能力声明（不是运行时组合后的有效能力）。
#pragma once

#include <string>
#include <string_view>

namespace echolrc {

enum class TimestampCapability {
    None = 0,
    Segment,
    Word,
    Token,
};

inline const char *timestampCapabilityName(TimestampCapability capability) {
    switch (capability) {
        case TimestampCapability::None: return "NONE";
        case TimestampCapability::Segment: return "SEGMENT";
        case TimestampCapability::Word: return "WORD";
        case TimestampCapability::Token: return "TOKEN";
    }
    return "NONE";
}

inline bool parseTimestampCapability(std::string_view text, TimestampCapability *out) {
    if (!out) return false;
    if (text == "NONE") { *out = TimestampCapability::None; return true; }
    if (text == "SEGMENT") { *out = TimestampCapability::Segment; return true; }
    if (text == "WORD") { *out = TimestampCapability::Word; return true; }
    if (text == "TOKEN") { *out = TimestampCapability::Token; return true; }
    return false;
}

// 该结构描述“模型声明能做什么”。VAD/Alignment 等组合后的有效能力由后续 Resolver 以
// ResolvedCapability（provider / modelInstanceId / nativeCapability）表达，不能写回本结构冒充原生能力。
struct ModelCapabilities {
    bool supportsTranscription = false;
    bool supportsTranslation = false;
    TimestampCapability timestampCapability = TimestampCapability::None;
    bool supportsStreaming = false;
    bool supportsSpeakerDiarization = false;
    // “模型原生支持长音频”。应用层 chunk 后支持长音频是另一件事，不能通过本字段声称原生支持。
    bool supportsLongAudioNative = false;
};

}  // namespace echolrc
