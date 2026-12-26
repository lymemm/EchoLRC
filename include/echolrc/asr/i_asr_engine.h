// EchoLRC ASR Engine 统一接口（v0.6.4 框架起步；现有 free-function 路径仍可独立使用）
// 上层业务/Aligner 不应依赖具体 Runtime；Adapter 负责把模型接到对应 Runtime。
#pragma once

#include <functional>
#include <string>

namespace echolrc {

struct TranscribeOptions;
struct TranscribeResult;

class IAsrEngine {
public:
    virtual ~IAsrEngine() = default;

    // 稳定引擎标识，如 "whisper.cpp" / "qwen3-asr" / "sherpa-onnx" / "faster-whisper"。
    virtual std::string id() const = 0;
    // 当前构建/平台是否具备该引擎 runtime；不可用时 error 给原因。
    virtual bool isAvailable(std::string *error = nullptr) const = 0;
    // 输入为标准 16kHz/单声道/16-bit WAV。生命周期由调用方保证（loadModel → recognize → unloadModel）。
    virtual TranscribeResult recognize(const std::string &wavPath, const TranscribeOptions &options,
                                       std::function<void(int, const std::string &)> progress = {},
                                       std::function<bool()> cancel = {}) = 0;
    virtual void unloadModel() {}
};

}  // namespace echolrc
