// EchoLRC 文本处理接口（v0.6.4 框架起步；OpenCC 适配为后续阶段）
// rawText / normalizedText / editedText 必须分别保存；中文简繁转换只对中文执行，不能破坏日语汉字。
#pragma once

#include <string>

namespace echolrc {

enum class ChineseVariant { Simplified, Traditional, Unchanged };

struct TextProcessingOptions {
    ChineseVariant chineseVariant = ChineseVariant::Simplified;
    bool preserveFillers = true;
    bool preserveRepetitions = true;
    bool autoRemoveDisfluencies = false;
};

class ITextProcessor {
public:
    virtual ~ITextProcessor() = default;
    virtual std::string normalize(const std::string &text, const TextProcessingOptions &options = {}) = 0;
    virtual std::string convertChinese(const std::string &text, ChineseVariant variant) = 0;
};

}  // namespace echolrc
