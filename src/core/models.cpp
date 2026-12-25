// 引擎信息、模型分级、设备适配与配置读写
#include "echolrc/echolrc.h"

#include "nlohmann/json.hpp"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace echolrc {

namespace fs = std::filesystem;
using nlohmann::json;

namespace {
std::string modelsExeDir() {
#ifdef _WIN32
    std::vector<wchar_t> buf(32768);
    DWORD n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
    if (n > 0 && n < buf.size()) return fs::path(std::wstring(buf.data(), n)).parent_path().u8string();
#else
    std::error_code ec;
    const fs::path self = fs::read_symlink("/proc/self/exe", ec);
    if (!ec) return self.parent_path().u8string();
#endif
    return fs::current_path().u8string();
}
}  // namespace

Engine parseEngine(const std::string &id, bool *ok) {
    std::string s = id;
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (ok) *ok = true;
    if (s == "whisper" || s == "whisper.cpp" || s == "whispercpp" || s == "whisper_cpp" || s.empty())
        return Engine::WhisperCpp;
    if (s == "sherpa" || s == "sherpa-onnx" || s == "sherpaonnx" || s == "sensevoice" || s == "paraformer")
        return Engine::SherpaOnnx;
    if (s == "faster-whisper" || s == "fasterwhisper" || s == "faster_whisper" || s == "whisperx")
        return Engine::FasterWhisper;
    if (s == "qwen3-asr" || s == "qwen3_asr" || s == "qwen3asr" || s == "qwen3" || s.rfind("qwen3-asr-", 0) == 0)
        return Engine::Qwen3Asr;
    if (ok) *ok = false;
    return Engine::WhisperCpp;
}

std::string engineId(Engine engine) {
    switch (engine) {
        case Engine::WhisperCpp: return "whisper.cpp";
        case Engine::SherpaOnnx: return "sherpa-onnx";
        case Engine::FasterWhisper: return "faster-whisper";
        case Engine::Qwen3Asr: return "qwen3-asr";
    }
    return "whisper.cpp";
}

std::vector<EngineInfo> listEngines() {
    std::vector<EngineInfo> list;
    {
        EngineInfo e;
        e.id = "whisper.cpp";
        e.name = "whisper.cpp（通用引擎）";
        e.description = "MIT 协议，C/C++ 全本地推理，支持 CPU 与 Vulkan/CUDA 加速；Windows / Linux / Android 通用，自带句级时间戳。";
        e.available = true;
        list.push_back(e);
    }
    {
        EngineInfo e;
        e.id = "qwen3-asr";
        e.name = "Qwen3-ASR（内置 · 中文/多语种高精度）";
        e.description = "transcribe.cpp（MIT，ggml）推理 Qwen3-ASR-0.6B GGUF：简体中文+标点、30 语种自动检测。没有原生时间戳，用 Silero VAD 按停顿分段估算句级时间（非逐词）。Windows 0.6.0 内置 Q8_0；Android 内置 Q4_K_M。";
#ifdef ECHOLRC_HAVE_QWEN3_ASR
        e.available = true;
#else
        e.available = false;
        e.unavailableReason = "此构建未启用 Qwen3-ASR（ECHOLRC_WITH_QWEN3_ASR=OFF）。";
#endif
        list.push_back(e);
    }
    {
        EngineInfo e;
        e.id = "sherpa-onnx";
        e.name = "sherpa-onnx（内置 · 中文增强）";
        e.description = "Apache-2.0/MIT，内置 sherpa-onnx 离线推理（动态加载 C API），支持 SenseVoiceSmall、Paraformer 与 Whisper ONNX 模型；Windows / Linux / Android 通用。";
        e.available = true;
        e.unavailableReason = "";
        list.push_back(e);
    }
    {
        EngineInfo e;
        e.id = "faster-whisper";
        e.name = "faster-whisper / WhisperX（高精度桌面 · 内置运行环境适配器）";
        e.description = "仅 Windows / Linux，CPU int8 或 GPU；安装包内置嵌入式 Python 3.12 运行环境与 faster-whisper/CTranslate2 适配器（Windows），Linux 可使用系统 Python。Android 不可用。";
#ifdef __ANDROID__
        e.desktopOnly = true;
        e.available = false;
        e.unavailableReason = "Android 端不提供 faster-whisper / WhisperX。";
#else
        const char *cmd = std::getenv("ECHOLRC_FASTER_WHISPER_CMD");
        bool fwAvailable = cmd && *cmd;
#ifdef _WIN32
        if (!fwAvailable) {
            std::error_code fec;
            const fs::path b = fs::u8path(modelsExeDir());
            // 安装包内嵌的 Python 3.12 + faster-whisper/CTranslate2 依赖 + 适配器
            if (fs::is_regular_file(b / "engines" / "python" / "python.exe", fec) &&
                fs::is_regular_file(b / "engines" / "adapters" / "faster_whisper_adapter.py", fec) &&
                fs::is_directory(b / "engines" / "python" / "Lib" / "site-packages" / "faster_whisper", fec))
                fwAvailable = true;
        }
#else
        if (!fwAvailable) {
            std::error_code fec;
            if (fs::is_regular_file("/usr/share/echolrc/engines/adapters/faster_whisper_adapter.py", fec))
                fwAvailable = true;
        }
#endif
        e.available = fwAvailable;
        e.unavailableReason = fwAvailable ? "" : "未找到内置 faster-whisper 运行环境（或设置 ECHOLRC_FASTER_WHISPER_CMD），不会联网下载。";
#endif
        list.push_back(e);
    }
    return list;
}

ModelInfo classifyModel(const std::string &path) {
    ModelInfo info;
    info.path = path;
    fs::path p(fs::u8path(path));
    info.fileName = p.filename().u8string();
    std::error_code ec;
    info.bytes = fs::exists(p, ec) ? static_cast<long long>(fs::file_size(p, ec)) : 0;
    std::string name = p.filename().u8string();
    std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    std::string parentName = p.parent_path().filename().u8string();
    std::string combined = parentName + "/" + name;
    std::transform(combined.begin(), combined.end(), combined.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

    // 目录型模型（sherpa-onnx / faster-whisper）：以目录为单元，family 由目录内容与命名决定
    if (fs::is_directory(p, ec)) {
        const bool isFaster = fs::is_regular_file(p / "model.bin", ec);
        if (isFaster) {
            info.family = "faster-whisper";
            info.fileName = p.filename().u8string();
            if (combined.find("large-v3-turbo") != std::string::npos) {
                info.tier = "high";
                info.note = "faster-whisper large-v3-turbo（CTranslate2 · CPU int8 约 6GB+ 内存），桌面高配设备推荐。";
                info.mobileFriendly = false;
            } else if (combined.find("large") != std::string::npos) {
                info.tier = "high";
                info.note = "faster-whisper large 系列（CTranslate2），桌面高配设备专用。";
                info.mobileFriendly = false;
            } else if (combined.find("medium") != std::string::npos || combined.find("small") != std::string::npos) {
                info.tier = "balanced";
                info.note = "faster-whisper small / medium（CTranslate2），均衡主力识别。";
            } else if (combined.find("base") != std::string::npos || combined.find("tiny") != std::string::npos) {
                info.tier = "light";
                info.note = "faster-whisper tiny / base（CTranslate2），轻量级。";
            } else {
                info.tier = "light";
                info.note = "faster-whisper（CTranslate2）本地模型目录。";
            }
            info.bytes = static_cast<long long>(fs::file_size(p / "model.bin", ec));
            return info;
        }
        const bool hasArk = fs::is_regular_file(p / "tokens.txt", ec);
        const bool hasWhisperOnnx = fs::exists(p / "base-encoder.onnx", ec) || fs::exists(p / "base-encoder.int8.onnx", ec);
        if (hasArk || hasWhisperOnnx) {
            info.family = "sherpa-onnx";
            info.fileName = p.filename().u8string();
            info.tier = (combined.find("sense") != std::string::npos || combined.find("paraformer") != std::string::npos) ? "chinese" : "balanced";
            if (combined.find("paraformer") != std::string::npos) {
                info.note = "sherpa-onnx Paraformer 中文模型（内置引擎）。";
            } else if (combined.find("sense") != std::string::npos) {
                info.note = "sherpa-onnx SenseVoice 多语种中文增强模型（内置引擎），含标点与 ITN。";
            } else {
                info.note = "sherpa-onnx Whisper ONNX 模型（内置引擎），适合英文/多语种。";
            }
            info.mobileFriendly = true;
            info.bytes = 0;
            for (const auto &entry : fs::directory_iterator(p, ec)) {
                if (entry.is_regular_file(ec)) info.bytes += static_cast<long long>(fs::file_size(entry.path(), ec));
            }
            return info;
        }
    }

    if (name.find("silero") != std::string::npos) {
        info.family = "vad";
        info.tier = "other";
        info.note = "Silero VAD 语音活动检测模型：Qwen3-ASR 分段辅助模型，不用于直接语音识别。";
        return info;
    }
    if (name.find("qwen3-asr") != std::string::npos || name.find("qwen3_asr") != std::string::npos) {
        info.family = "qwen3-asr";
        info.tier = "balanced";
        if (name.find("q8_0") != std::string::npos)
            info.note = "Qwen3-ASR 0.6B Q8_0（transcribe.cpp GGUF）：Windows 桌面内置；简体+标点，VAD 句级时间。";
        else if (name.find("q4_k_m") != std::string::npos)
            info.note = "Qwen3-ASR 0.6B Q4_K_M（transcribe.cpp GGUF）：Android 内置；简体+标点，VAD 句级时间。";
        else
            info.note = "Qwen3-ASR 0.6B（transcribe.cpp GGUF）：用 Silero VAD 分段估算句级时间。";
        return info;
    }
    if (combined.find("sensevoice") != std::string::npos || combined.find("sense-voice") != std::string::npos || combined.find("paraformer") != std::string::npos) {
        info.family = "sherpa-onnx";
        info.tier = "chinese";
        info.note = "中文专属：SenseVoiceSmall / Paraformer 中文识别增强。";
        info.mobileFriendly = true;
        return info;
    }
    if (name.find(".onnx") != std::string::npos) {
        info.family = "sherpa-onnx";
        info.tier = "balanced";
        info.note = "ONNX 模型，可由内置 sherpa-onnx 引擎加载。";
        return info;
    }
    if (name.find("large") != std::string::npos) {
        info.family = "whisper.cpp";
        info.tier = "high";
        info.note = "高精度级：large-v3-turbo 等，桌面高配设备专用，移动端不推荐（易内存不足）。";
        info.mobileFriendly = false;
    } else if (name.find("medium") != std::string::npos) {
        info.family = "whisper.cpp";
        info.tier = "balanced";
        info.note = "均衡级：medium Q5/Q8，全设备通用主力模型，移动端建议 Q5。";
    } else if (name.find("small") != std::string::npos) {
        info.family = "whisper.cpp";
        info.tier = "balanced";
        info.note = "均衡级：small Q5/Q8，识别质量与速度较均衡。";
    } else if (name.find("base") != std::string::npos) {
        info.family = "whisper.cpp";
        info.tier = "light";
        info.note = "轻量级：base，老旧设备可用。";
    } else if (name.find("tiny") != std::string::npos) {
        info.family = "whisper.cpp";
        info.tier = "light";
        info.note = "轻量级：tiny，适合老旧设备与快速预览，精度有限。";
    } else if (name.find(".gguf") != std::string::npos) {
        info.family = "whisper.cpp";
        info.tier = "other";
        info.note = "GGUF 模型文件；请确认与推理引擎兼容。";
    } else {
        info.family = "unknown";
        info.tier = "other";
        info.note = "未识别的模型文件，请确认格式与所选引擎匹配。";
    }
    return info;
}

std::string tierLabel(const std::string &tier) {
    if (tier == "light") return "轻量级";
    if (tier == "balanced") return "均衡主力";
    if (tier == "high") return "高精度";
    if (tier == "chinese") return "中文优化";
    return "其他";
}

std::string tierLabelEn(const std::string &tier) {
    if (tier == "light") return "Light";
    if (tier == "balanced") return "Balanced";
    if (tier == "high") return "High accuracy";
    if (tier == "chinese") return "Chinese-optimised";
    return "Other";
}

std::vector<ModelInfo> scanModels(const std::string &directory) {
    std::vector<ModelInfo> out;
    if (directory.empty()) return out;
    std::error_code ec;
    fs::path dir(fs::u8path(directory));
    if (!fs::exists(dir, ec)) return out;
    // 看起来是模型目录本身（含 tokens.txt / model.bin）时，直接以该目录作为模型条目
    {
        const bool dirModel = fs::is_regular_file(dir / "model.bin", ec) || fs::is_regular_file(dir / "tokens.txt", ec);
        if (dirModel) {
            out.push_back(classifyModel(dir.u8string()));
            return out;
        }
    }
    auto isDirModel = [&](const fs::path &q) {
        return fs::is_regular_file(q / "model.bin", ec) || fs::is_regular_file(q / "tokens.txt", ec) ||
               fs::is_regular_file(q / "base-encoder.onnx", ec) || fs::is_regular_file(q / "base-encoder.int8.onnx", ec);
    };
    // 深度优先遍历至多 4 层，识别模型目录（sherpa-onnx / faster-whisper）与散落的 ggml/onnx 文件
    std::vector<std::pair<fs::path, int>> pending;
    pending.push_back({dir, 0});
    while (!pending.empty()) {
        const auto cur = pending.back();
        pending.pop_back();
        const fs::path &curDir = cur.first;
        if (cur.second > 0 && isDirModel(curDir)) {
            out.push_back(classifyModel(curDir.u8string()));
            continue;
        }
        if (cur.second >= 4) continue;
        for (const auto &entry : fs::directory_iterator(curDir, fs::directory_options::skip_permission_denied, ec)) {
            if (ec) break;
            if (entry.is_directory(ec)) {
                pending.push_back({entry.path(), cur.second + 1});
                continue;
            }
            if (!entry.is_regular_file(ec)) continue;
            std::string name = entry.path().filename().u8string();
            std::string lower = name;
            std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (lower.size() >= 4 && (lower.substr(lower.size() - 4) == ".bin" || lower.substr(lower.size() - 4) == ".onnx" ||
                                      lower.substr(lower.size() - 5) == ".gguf")) {
                if (lower.find("tokenizer") != std::string::npos || lower.find("tokens.txt") != std::string::npos) continue;
                out.push_back(classifyModel(entry.path().u8string()));
            }
        }
    }
    std::sort(out.begin(), out.end(), [](const ModelInfo &a, const ModelInfo &b) { return a.fileName < b.fileName; });
    return out;
}

namespace {
std::string lowerAscii(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

// 读取 ONNX 文件尾部（protobuf metadata 位于文件末尾附近）判断 sherpa-onnx 模型类型
std::string sniffSherpaOnnxKind(const fs::path &dir) {
    std::error_code ec;
    for (const auto &entry : fs::directory_iterator(dir, fs::directory_options::skip_permission_denied, ec)) {
        if (!entry.is_regular_file(ec)) continue;
        const std::string n = lowerAscii(entry.path().filename().u8string());
        if (n.size() < 5 || n.substr(n.size() - 5) != ".onnx") continue;
        if (n.find("encoder") != std::string::npos && n.find("base") != std::string::npos) return "whisper";
        std::ifstream in(entry.path(), std::ios::binary | std::ios::ate);
        const auto size = fs::file_size(entry.path(), ec);
        if (!in || ec || size < 1024) continue;
        in.seekg(size - std::min<long long>(size, 65536));
        std::vector<char> tail(65536);
        in.read(tail.data(), static_cast<std::streamsize>(tail.size()));
        const std::string s(tail.data(), static_cast<std::size_t>(in.gcount()));
        if (s.find("paraformer") != std::string::npos) return "paraformer";
        if (s.find("sense_voice") != std::string::npos || s.find("SenseVoice") != std::string::npos) return "sense_voice";
        return "sense_voice";
    }
    return {};
}

// 将导入源规范为 (被复制的源文件/目录, 目标完整路径)
bool planModelImport(const fs::path &source, const fs::path &modelsRoot, fs::path *srcOut, fs::path *dstOut,
                     std::string *error) {
    std::error_code ec;
    fs::path src = source;
    bool dirSource = fs::is_directory(src, ec);
    if (!dirSource) {
        // 用户直接选中模型目录里的文件（如 model.bin、config.json、model.int8.onnx、tokens.txt）→ 导入整个模型目录
        const fs::path parent = src.parent_path();
        const std::string fn = lowerAscii(src.filename().u8string());
        const bool inFaster = fs::is_regular_file(parent / "model.bin", ec) && fs::is_regular_file(parent / "config.json", ec);
        const bool isFasterAux = fn == "model.bin" || fn == "config.json" || fn == "tokenizer.json" ||
                                 fn == "vocabulary.txt" || fn == "vocabulary.json" || fn == "preprocessor_config.json";
        const bool inSherpa = fs::is_regular_file(parent / "tokens.txt", ec) || fs::exists(parent / "base-encoder.onnx", ec) ||
                              fs::exists(parent / "base-encoder.int8.onnx", ec);
        const bool isSherpaAux = fn == "tokens.txt" || fn == "model.onnx" || fn == "model.int8.onnx" || fn == "tokens.json" ||
                                 fn == "config.yaml" || fn == "am.mvn" || fn.find(".onnx") != std::string::npos;
        if ((inFaster && isFasterAux) || (inSherpa && isSherpaAux) || (inSherpa && fn.find("tokens") != std::string::npos)) {
            src = parent;
            dirSource = true;
        }
    }
    fs::path dst;
    if (dirSource) {
        src = src.lexically_normal();
        const bool faster = fs::is_regular_file(src / "model.bin", ec) && fs::is_regular_file(src / "config.json", ec);
        bool sherpa = fs::is_regular_file(src / "tokens.txt", ec) || fs::exists(src / "base-encoder.onnx", ec) ||
                      fs::exists(src / "base-encoder.int8.onnx", ec) || fs::exists(src / "base-encoder.int8.onnx", ec);
        if (!sherpa && !faster) {
            for (const auto &entry : fs::directory_iterator(src, fs::directory_options::skip_permission_denied, ec)) {
                const std::string fn = lowerAscii(entry.path().filename().u8string());
                if (fn.size() > 12 && fn.compare(fn.size() - 12, 12, "-encoder.onnx") == 0) { sherpa = true; break; }
            }
        }
        if (faster || sherpa) {
            const std::string fam = faster ? "faster-whisper" : "sherpa";
            std::string name = src.filename().u8string();
            if (sherpa) {
                const std::string low = lowerAscii(name);
                const std::string kind = sniffSherpaOnnxKind(src);
                if (kind == "whisper" || fs::exists(src / "base-encoder.onnx", ec) || fs::exists(src / "base-encoder.int8.onnx", ec)) name = "whisper-base";
                else if (low.find("paraformer") != std::string::npos || kind == "paraformer") name = "paraformer-zh";
                else if (low.find("sense") != std::string::npos || low.find("sensevoice") != std::string::npos || kind == "sense_voice") name = "sense-voice";
                else if (low.find("whisper") != std::string::npos) name = "whisper-base";
            }
            dst = modelsRoot / fam / name;
        } else {
            dst = modelsRoot / src.filename();
        }
    } else {
        dst = modelsRoot / src.filename();
    }
    *srcOut = src;
    *dstOut = dst;
    if (error) error->clear();
    return true;
}

}  // namespace

bool importModel(const std::string &sourcePath, const std::string &modelsDir, ModelInfo *imported, std::string *error) {
    std::error_code ec;
    fs::path src(fs::u8path(sourcePath));
    fs::path dstDir(fs::u8path(modelsDir));
    if (!fs::exists(src, ec)) {
        if (error) *error = "模型路径不存在: " + sourcePath;
        return false;
    }
    fs::create_directories(dstDir, ec);
    if (ec) {
        if (error) *error = "无法创建模型目录: " + modelsDir;
        return false;
    }
    fs::path planSrc, dst;
    if (!planModelImport(src, dstDir, &planSrc, &dst, error)) return false;
    src = planSrc;
    const bool dirSource = fs::is_directory(src, ec);
    if (fs::equivalent(src, dst, ec)) {
        // 已在模型库中，无需复制
    } else {
        if (fs::exists(dst, ec)) {
            if (dirSource) {
                // 同一模型目录重复导入（如逐文件选中 model.bin 与 config.json）：关键文件同名同大小视为已导入，幂等返回
                for (const char *key : {"model.bin", "tokens.txt", "model.int8.onnx", "model.onnx", "base-encoder.int8.onnx",
                                        "base-encoder.onnx", "base-tokens.txt"}) {
                    const fs::path a = src / key, b = dst / key;
                    std::error_code sec;
                    if (fs::is_regular_file(a, sec) && fs::is_regular_file(b, sec) &&
                        fs::file_size(a, sec) == fs::file_size(b, sec) && !sec) {
                        if (imported) *imported = classifyModel(dst.u8string());
                        return true;
                    }
                }
                const std::string base = dst.filename().u8string();
                const fs::path parent = dst.parent_path();
                int n = 1;
                do { dst = parent / (base + "-" + std::to_string(n++)); } while (fs::exists(dst, ec));
            } else {
                const std::string stem = dst.stem().u8string();
                const std::string ext = dst.extension().u8string();
                const fs::path parent = dst.parent_path();
                int n = 1;
                do { dst = parent / (stem + "-" + std::to_string(n++) + ext); } while (fs::exists(dst, ec));
            }
        }
        if (dirSource) {
            fs::create_directories(dst.parent_path(), ec);
            fs::copy(src, dst, fs::copy_options::recursive, ec);
        } else {
            fs::copy_file(src, dst, ec);
        }
        if (ec) {
            if (error) *error = "导入模型失败: " + ec.message();
            return false;
        }
    }
    if (imported) *imported = classifyModel(dst.u8string());
    return true;
}

DeviceRecommendation recommendForDevice() {
    DeviceRecommendation rec;
    unsigned hw = std::thread::hardware_concurrency();
    rec.suggestedTiers = {"light", "balanced"};
    rec.tierHint = "light";
#ifdef __ANDROID__
    rec.deviceSummary = "Android 移动设备（" + std::to_string(hw) + " 线程）";
    rec.tierHint = "均衡级（small Q5/Q8）为上限，推荐先试 tiny/base；不推荐 large 系列，避免内存不足。";
    rec.suggestedTiers = {"light", "balanced"};
#else
    rec.deviceSummary = "桌面设备（" + std::to_string(hw) + " 个逻辑线程）";
    if (hw >= 8) {
        rec.suggestedTiers = {"light", "balanced", "high"};
        rec.tierHint = "可用 tiny/base 快速预览、small/medium 均衡识别；内存 ≥ 8GB 时可尝试 large-v3-turbo。";
    } else {
        rec.suggestedTiers = {"light", "balanced"};
        rec.tierHint = "建议优先 tiny/base 或 small；medium 及以上可能较慢且占用较多内存。";
    }
#endif
    return rec;
}

std::string defaultConfigPath() {
#ifdef _WIN32
    const wchar_t *appdata = _wgetenv(L"APPDATA");
    fs::path base = (appdata && *appdata) ? fs::path(appdata) / "EchoLRC" : fs::current_path() / ".echolrc";
#elif defined(__ANDROID__)
    fs::path base = fs::temp_directory_path() / "echolrc";  // Android 由 Java 层传入私有目录
#else
    const char *xdg = std::getenv("XDG_CONFIG_HOME");
    const char *home = std::getenv("HOME");
    fs::path base;
    if (xdg && *xdg) base = fs::u8path(xdg) / "echolrc";
    else if (home && *home) base = fs::u8path(home) / ".config" / "echolrc";
    else base = fs::current_path() / ".echolrc";
#endif
    return (base / "config.json").u8string();
}

std::vector<std::string> splitFormats(const std::string &csv) {
    std::vector<std::string> out;
    std::stringstream ss(csv);
    std::string item;
    while (std::getline(ss, item, ',')) {
        item = trim(item);
        std::transform(item.begin(), item.end(), item.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (item.empty()) continue;
        if (item == "all") {
            out = {"lrc", "srt", "vtt", "txt"};
            return out;
        }
        if (item == "lrc" || item == "srt" || item == "vtt" || item == "txt") {
            if (std::find(out.begin(), out.end(), item) == out.end()) out.push_back(item);
        }
    }
    return out;
}

Config loadConfig(const std::string &path, std::string *error) {
    Config config;
    std::error_code ec;
    if (!fs::exists(fs::u8path(path), ec)) {
#ifdef ECHOLRC_HAVE_QWEN3_ASR
        // v0.6.0：带 Qwen3-ASR 运行时的构建，无配置文件时默认使用 Qwen3-ASR（若无模型，GUI 会提示无可用模型）
        config.engine = "qwen3-asr";
#endif
        return config;
    }
    bool ok = false;
    std::string text = readTextFile(path, &ok);
    if (!ok) {
        if (error) *error = "无法读取配置: " + path;
        return config;
    }
    try {
        json j = json::parse(text);
        if (j.contains("engine") && j["engine"].is_string()) config.engine = j["engine"].get<std::string>();
        if (j.contains("language") && j["language"].is_string()) config.language = j["language"].get<std::string>();
        if (j.contains("modelDir") && j["modelDir"].is_string()) config.modelDir = j["modelDir"].get<std::string>();
        if (j.contains("outputDir") && j["outputDir"].is_string()) config.outputDir = j["outputDir"].get<std::string>();
        if (j.contains("formats") && j["formats"].is_array()) {
            config.formats.clear();
            for (const auto &f : j["formats"])
                if (f.is_string()) config.formats.push_back(f.get<std::string>());
        }
        if (j.contains("ffmpegPath") && j["ffmpegPath"].is_string()) config.ffmpegPath = j["ffmpegPath"].get<std::string>();
        if (j.contains("separationCommand") && j["separationCommand"].is_string())
            config.separationCommand = j["separationCommand"].get<std::string>();
        const int rev = j.value("defaultsRevision", 1);
        const bool legacyEembed = j.contains("embedMp3") ? j.value("embedMp3", false) : config.embedMp3;
        config.embedMp3 = legacyEembed;
        if (j.contains("embedUslt")) config.embedUslt = j.value("embedUslt", false);
        if (j.contains("embedSylt")) config.embedSylt = j.value("embedSylt", false);
        else config.embedSylt = legacyEembed;  // 旧单开关 true → 迁移为 SYLT（v0.5.0 默认项）
        if (j.contains("backup")) config.backup = j.value("backup", true);
        if (j.contains("denoise")) config.denoise = j.value("denoise", false);
        if (j.contains("normalizeLoudness")) config.normalizeLoudness = j.value("normalizeLoudness", false);
        if (j.contains("translate")) config.translate = j.value("translate", false);
        if (j.contains("useGpu")) config.useGpu = j.value("useGpu", true);
        if (j.contains("threads")) config.threads = j.value("threads", 0);
        if (j.contains("offsetSeconds")) config.offsetSeconds = j.value("offsetSeconds", 0.0);
        if (j.contains("maxSegmentChars")) config.maxSegmentChars = j.value("maxSegmentChars", 0);
        if (j.contains("seekStepSeconds")) config.seekStepSeconds = j.value("seekStepSeconds", 5);
        if (j.contains("longPressSpeed")) config.longPressSpeed = j.value("longPressSpeed", true);
        if (j.contains("longPressSpeedFactor")) config.longPressSpeedFactor = j.value("longPressSpeedFactor", 2.0);
        config.seekStepSeconds = std::max(1, std::min(120, config.seekStepSeconds));
        config.longPressSpeedFactor = std::max(1.0, std::min(8.0, config.longPressSpeedFactor));
        if (j.contains("logging")) config.logging = j.value("logging", false);
        config.defaultsRevision = std::max(rev, 1);
        if (rev < 2) {
            // v0.5.0 新默认值迁移（旧配置首次加载）：中文 / LRC+TXT / GPU 加速 / 默认 SYLT
            if (config.language.empty() || config.language == "auto") config.language = "zh";
            if (config.formats == std::vector<std::string>{"lrc", "srt", "vtt", "txt"}) config.formats = {"lrc", "txt"};
            config.useGpu = true;
            config.embedSylt = true;
            config.embedUslt = false;
            config.embedMp3 = true;
            // 降噪/响度归一化已从桌面界面移除：升级配置时一并关闭，避免用户无法在界面里关闭它们
            config.denoise = false;
            config.normalizeLoudness = false;
            config.defaultsRevision = 2;
        }
        config.embedMp3 = config.embedUslt || config.embedSylt;
        if (rev < 3) {
            // v0.6.0：带 Qwen3-ASR 运行时且模型库里确实有 Qwen 模型时，把旧默认 whisper.cpp 迁到 qwen3-asr；
            // 否则（如 Linux 构建未带 Qwen，或用户选择过 sherpa/faster）保持原引擎。
#ifdef ECHOLRC_HAVE_QWEN3_ASR
            try {
                bool hasQwen = false;
                for (const auto &mi : scanModelLibraries()) if (mi.family == "qwen3-asr") { hasQwen = true; break; }
                if (hasQwen && (config.engine.empty() || config.engine == "whisper.cpp")) config.engine = "qwen3-asr";
            } catch (...) {
            }
#endif
            config.defaultsRevision = 3;
        }
    } catch (const std::exception &ex) {
        if (error) *error = std::string("配置文件解析失败: ") + ex.what();
    }
    return config;
}

bool saveConfig(const std::string &path, const Config &config, std::string *error) {
    json j;
    j["engine"] = config.engine;
    j["language"] = config.language;
    j["modelDir"] = config.modelDir;
    j["outputDir"] = config.outputDir;
    j["formats"] = config.formats;
    j["ffmpegPath"] = config.ffmpegPath;
    j["separationCommand"] = config.separationCommand;
    j["embedMp3"] = config.embedUslt || config.embedSylt;
    j["embedUslt"] = config.embedUslt;
    j["embedSylt"] = config.embedSylt;
    j["defaultsRevision"] = 3;
    j["backup"] = config.backup;
    j["denoise"] = config.denoise;
    j["normalizeLoudness"] = config.normalizeLoudness;
    j["translate"] = config.translate;
    j["useGpu"] = config.useGpu;
    j["threads"] = config.threads;
    j["offsetSeconds"] = config.offsetSeconds;
    j["maxSegmentChars"] = config.maxSegmentChars;
    j["seekStepSeconds"] = config.seekStepSeconds;
    j["longPressSpeed"] = config.longPressSpeed;
    j["longPressSpeedFactor"] = config.longPressSpeedFactor;
    j["logging"] = config.logging;
    return writeTextFile(path, j.dump(2) + "\n", error);
}

}  // namespace echolrc
