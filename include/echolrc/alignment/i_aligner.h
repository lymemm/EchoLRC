// EchoLRC Alignment 接口（v0.6.4 框架起步；阶段 5 接入 Qwen3-ForcedAligner 等实际模型）
// ASR 负责识别文本；Alignment 负责把已知文本/识别文本对齐到音频字词时间。
// 歌声对齐与语音对齐是独立接口，不能把语音对齐准确率直接当作歌曲对齐准确率。
#pragma once

#include <string>
#include <vector>

#include "echolrc/timeline_types.h"

namespace echolrc {

struct AlignmentOptions {
    std::string language = "auto";
    std::string modelPath;       // Alignment 模型独立路径（不随 ASR 模型管理）
    int threads = 0;
};

struct AlignmentResult {
    bool ok = false;
    std::string error;
    std::vector<Token> tokens;   // 输入文本/识别文本对应的字词级时间
    TimestampSource timestampSource = TimestampSource::ForcedAlignment;
    double elapsedSeconds = 0.0;
};

class ISpeechAligner {
public:
    virtual ~ISpeechAligner() = default;
    virtual std::string id() const = 0;
    virtual bool isAvailable(std::string *error = nullptr) const = 0;
    virtual AlignmentResult align(const std::string &wavPath, const std::string &text,
                                  const AlignmentOptions &options = {}) = 0;
};

class ISingingAligner {
public:
    virtual ~ISingingAligner() = default;
    virtual std::string id() const = 0;
    virtual bool isAvailable(std::string *error = nullptr) const = 0;
    virtual AlignmentResult alignLyrics(const std::string &wavPath, const std::string &lyrics,
                                        const AlignmentOptions &options = {}) = 0;
};

}  // namespace echolrc
