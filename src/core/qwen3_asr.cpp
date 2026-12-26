// Qwen3-ASR（transcribe.cpp / ggml）语音识别引擎（v0.6.0）
//
// Qwen3-ASR 是音频大语言模型：语音识别本身不返回时间戳。本实现用
// transcribe.cpp 自带的 Silero VAD v6.2 按停顿把语音切成句级片段，
// 再对每个片段调用 Qwen3-ASR-0.6B GGUF 识别；时间取自 VAD 的
// [start_sample, end_sample)。若一个 VAD 片段里有多个句末标点，
// 再按 UTF-8 字符数为这些句子按比例分配该片段的时长。
//
// 这是「句级估算时间」（VAD 边界 + 标点分句），不是逐词 forced-alignment。
#include "echolrc/echolrc.h"
#include "standard_wav.h"

#include <algorithm>
#include <cstdlib>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#ifdef ECHOLRC_HAVE_QWEN3_ASR
#include "transcribe.h"
#include "transcribe/vad.h"
#endif

namespace echolrc {

namespace fs = std::filesystem;

bool hasQwen3AsrSupport() {
#ifdef ECHOLRC_HAVE_QWEN3_ASR
    return true;
#else
    return false;
#endif
}

#ifdef ECHOLRC_HAVE_QWEN3_ASR

namespace {

constexpr int kSampleRate = 16000;
// 同一进程里 transcribe.cpp 的模型/会话不保证并发计算安全；任务队列是串行的，
// 但 CLI/GUI 调用的并发兜底用全局互斥锁。
std::mutex g_qwenMutex;

struct VadModelDeleter {
    void operator()(transcribe_model *m) const { if (m) transcribe_model_free(m); }
};
struct VadSessionDeleter {
    void operator()(transcribe_vad_session *s) const { if (s) transcribe_vad_session_free(s); }
};
struct AsrModelDeleter {
    void operator()(transcribe_model *m) const { if (m) transcribe_model_free(m); }
};
struct AsrSessionDeleter {
    void operator()(transcribe_session *s) const { if (s) transcribe_session_free(s); }
};

bool onQwenAbort(void *user_data) {
    auto *cancel = static_cast<CancelFn *>(user_data);
    return cancel && *cancel && (*cancel)();
}

// 在模型同目录、内置 models 目录中找 Silero VAD GGUF；也可用 ECHOLRC_VAD_MODEL 指定。
std::string findVadModelPath(const std::string &modelPath) {
    std::error_code ec;
    std::vector<fs::path> candidates;
    if (const char *env = std::getenv("ECHOLRC_VAD_MODEL"); env && *env) candidates.emplace_back(fs::u8path(env));
    const fs::path parent = fs::u8path(modelPath).parent_path();
    candidates.push_back(parent / "silero-vad-v6.2-F32.gguf");
    candidates.push_back(fs::u8path(defaultBundledModelsDir()) / "silero-vad-v6.2-F32.gguf");
    candidates.push_back(parent / "silero-vad-v6.2.gguf");
    for (const auto &c : candidates) {
        if (fs::is_regular_file(c, ec)) return c.u8string();
    }
    // 兜底：同目录里任何 silero*vad*.gguf
    for (const auto &entry : fs::directory_iterator(parent, fs::directory_options::skip_permission_denied, ec)) {
        if (!entry.is_regular_file(ec)) continue;
        std::string name = entry.path().filename().u8string();
        std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (name.find("silero") != std::string::npos && name.find(".gguf") != std::string::npos) return entry.path().u8string();
    }
    return {};
}

std::vector<std::string> utf8Codepoints(const std::string &text) {
    std::vector<std::string> out;
    for (std::size_t i = 0; i < text.size();) {
        unsigned char c = static_cast<unsigned char>(text[i]);
        std::size_t len = 1;
        if ((c & 0xE0) == 0xC0) len = 2;
        else if ((c & 0xF0) == 0xE0) len = 3;
        else if ((c & 0xF8) == 0xF0) len = 4;
        if (i + len > text.size()) len = text.size() - i;
        out.push_back(text.substr(i, len));
        i += len;
    }
    return out;
}

bool isSentencePunct(const std::string &cp) {
    static const char *marks[] = {"。", "！", "？", "；", ";", "!", "?", "…", "\n"};
    for (const char *m : marks) if (cp == m) return true;
    return false;
}

// 按句末标点拆成一「句」一条；标点留在该句末尾。
std::vector<std::string> splitSentences(const std::string &raw) {
    std::string text = trim(raw);
    std::vector<std::string> out;
    if (text.empty()) return out;
    const auto cps = utf8Codepoints(text);
    std::string cur;
    for (std::size_t i = 0; i < cps.size(); ++i) {
        cur += cps[i];
        if (isSentencePunct(cps[i])) {
            // 连续的标点、右引号归到当前句
            while (i + 1 < cps.size() && (isSentencePunct(cps[i + 1]) || cps[i + 1] == "”" || cps[i + 1] == "\"" ||
                                          cps[i + 1] == "’" || cps[i + 1] == "'" || cps[i + 1] == "）" || cps[i + 1] == ")")) {
                cur += cps[++i];
            }
            const std::string t = trim(cur);
            if (!t.empty()) out.push_back(t);
            cur.clear();
        }
    }
    const std::string tail = trim(cur);
    if (!tail.empty()) out.push_back(tail);
    return out;
}

std::string statusText(transcribe_status st) {
    const char *s = transcribe_status_string(st);
    return s ? std::string(s) : std::string("未知错误");
}

}  // namespace

TranscribeResult runQwen3Asr(const std::string &wavPath, const std::string &modelPath, const TranscribeOptions &options,
                             ProgressFn progress, CancelFn cancel) {
    TranscribeResult result;
    result.engine = "qwen3-asr";
    result.modelPath = modelPath;
    result.language = options.language.empty() ? "auto" : options.language;
    std::lock_guard<std::mutex> lock(g_qwenMutex);
    auto cancelled = [&]() {
        result.cancelled = true;
        result.error = "已取消";
        return result;
    };
    if (cancel && cancel()) return cancelled();

    std::error_code ec;
    if (modelPath.empty() || !fs::is_regular_file(fs::u8path(modelPath), ec)) {
        result.error = "Qwen3-ASR 模型文件不存在: " + modelPath;
        return result;
    }
    if (progress) progress(3, "读取 16kHz PCM 音频…");
    detail::StandardWav wav(wavPath);
    const auto total = wav.frameCount();
    if (total < 1600) {
        result.error = "需要至少 0.1 秒的 16 kHz 单声道 16-bit PCM WAV";
        return result;
    }
    std::vector<float> pcm;
    if (!wav.readFrames(0, total, pcm) || pcm.size() != total) {
        result.error = "读取 WAV 采样失败";
        return result;
    }
    result.durationSeconds = static_cast<double>(total) / kSampleRate;

    const std::string vadPath = findVadModelPath(modelPath);
    if (vadPath.empty()) {
        result.error = "缺少 VAD 模型 silero-vad-v6.2-F32.gguf（请与 Qwen3-ASR 模型放在同一 models 目录）";
        return result;
    }
    CancelFn cancelLocal = cancel;  // 保持非空回调的有效地址
    if (progress) progress(6, "加载 Silero VAD 模型…");
    transcribe_model *vadRaw = nullptr;
    transcribe_status st = transcribe_model_load_file(vadPath.c_str(), nullptr, &vadRaw);
    if (st != TRANSCRIBE_OK || !vadRaw) {
        result.error = "无法加载 Silero VAD 模型: " + statusText(st) + "（" + vadPath + "）";
        if (vadRaw) transcribe_model_free(vadRaw);
        return result;
    }
    std::unique_ptr<transcribe_model, VadModelDeleter> vadModel(vadRaw);
    transcribe_vad_session *vsRaw = nullptr;
    st = transcribe_vad_session_init(vadModel.get(), nullptr, &vsRaw);
    if (st != TRANSCRIBE_OK || !vsRaw) {
        result.error = "无法初始化 VAD 会话: " + statusText(st);
        return result;
    }
    std::unique_ptr<transcribe_vad_session, VadSessionDeleter> vadSession(vsRaw);
    transcribe_vad_set_abort_callback(vadSession.get(), &onQwenAbort, &cancelLocal);

    if (progress) progress(10, "VAD 检测语音停顿，划分句级片段…");
    transcribe_vad_params vp;
    transcribe_vad_params_init(&vp);
    vp.max_speech_ms = 12000;  // 最长 12s 一段；连续无停顿的长语音会在最长停顿处再切
    st = transcribe_vad_run(vadSession.get(), pcm.data(), static_cast<int>(pcm.size()), &vp);
    if (st == TRANSCRIBE_ERR_ABORTED || (cancel && cancel())) return cancelled();
    if (st != TRANSCRIBE_OK) {
        result.error = "VAD 分段失败: " + statusText(st);
        return result;
    }
    struct Span { std::int64_t first, last; };
    std::vector<Span> spans;
    transcribe_vad_result vr;
    transcribe_vad_result_init(&vr);
    st = transcribe_vad_get_result(vadSession.get(), &vr);
    if (st == TRANSCRIBE_OK) {
        for (int i = 0; i < vr.n_segments; ++i) {
            transcribe_vad_segment vs;
            transcribe_vad_segment_init(&vs);
            if (transcribe_vad_get_segment(vadSession.get(), i, &vs) == TRANSCRIBE_OK && vs.end_sample > vs.start_sample) {
                const std::int64_t a = std::max<std::int64_t>(0, std::min<std::int64_t>(vs.start_sample, static_cast<std::int64_t>(total)));
                const std::int64_t b = std::max<std::int64_t>(0, std::min<std::int64_t>(vs.end_sample, static_cast<std::int64_t>(total)));
                if (b > a) spans.push_back({a, b});
            }
        }
    }
    if (spans.empty()) {
        // 没检测到停顿段（可能整段连续语音或纯音乐）：整段交给 Qwen3-ASR 兜底
        spans.push_back({0, static_cast<std::int64_t>(total)});
    }
    vadSession.reset();
    vadModel.reset();
    if (cancel && cancel()) return cancelled();
    result.chunkCount = static_cast<int>(spans.size());

    if (progress) progress(15, "加载 Qwen3-ASR 模型（首次加载约需数百毫秒）…");
    transcribe_model *asrRaw = nullptr;
    st = transcribe_model_load_file(modelPath.c_str(), nullptr, &asrRaw);
    if (st != TRANSCRIBE_OK || !asrRaw) {
        result.error = "无法加载 Qwen3-ASR 模型: " + statusText(st) + "（" + modelPath + "）";
        if (asrRaw) transcribe_model_free(asrRaw);
        return result;
    }
    std::unique_ptr<transcribe_model, AsrModelDeleter> asrModel(asrRaw);
    transcribe_session_params sp;
    transcribe_session_params_init(&sp);
    if (options.threads > 0) sp.n_threads = options.threads;
    transcribe_session *sessRaw = nullptr;
    st = transcribe_session_init(asrModel.get(), &sp, &sessRaw);
    if (st != TRANSCRIBE_OK || !sessRaw) {
        result.error = "无法初始化 Qwen3-ASR 会话: " + statusText(st);
        return result;
    }
    std::unique_ptr<transcribe_session, AsrSessionDeleter> session(sessRaw);
    transcribe_set_abort_callback(session.get(), &onQwenAbort, &cancelLocal);

    const std::string langHint = (options.language.empty() || options.language == "auto") ? std::string() : options.language;
    std::vector<Segment> allSegments;
    std::string detectedLanguage;
    for (std::size_t idx = 0; idx < spans.size(); ++idx) {
        if (cancel && cancel()) return cancelled();
        const double from = static_cast<double>(spans[idx].first) / kSampleRate;
        const double to = static_cast<double>(spans[idx].last) / kSampleRate;
        if (progress) {
            const int pct = 16 + static_cast<int>((idx * 80.0) / std::max<std::size_t>(1, spans.size()));
            progress(std::min(96, pct), "Qwen3-ASR 识别片段 " + std::to_string(idx + 1) + "/" + std::to_string(spans.size()) + "…");
        }
        transcribe_run_params rp;
        transcribe_run_params_init(&rp);
        rp.timestamps = TRANSCRIBE_TIMESTAMPS_NONE;
        if (!langHint.empty()) rp.language = langHint.c_str();
        const int n = static_cast<int>(spans[idx].last - spans[idx].first);
        st = transcribe_run(session.get(), pcm.data() + spans[idx].first, n, &rp);
        if (st == TRANSCRIBE_ERR_ABORTED || transcribe_was_aborted(session.get()) || (cancel && cancel())) return cancelled();
        if (st != TRANSCRIBE_OK) {
            result.error = "Qwen3-ASR 识别失败（片段 " + std::to_string(idx + 1) + "）: " + statusText(st);
            return result;
        }
        if (detectedLanguage.empty()) {
            if (const char *dl = transcribe_detected_language(session.get()); dl && *dl) detectedLanguage = dl;
        }
        const char *rawText = transcribe_full_text(session.get());
        const auto pieces = splitSentences(rawText ? std::string(rawText) : std::string());
        if (pieces.empty()) continue;
        // 该 VAD 片段的总时长按 UTF-8 码点数分配给各句（短句少分、长句多分）。
        std::size_t totalWeight = 0;
        std::vector<std::size_t> weights;
        for (const auto &piece : pieces) {
            const std::size_t w = std::max<std::size_t>(1, utf8Codepoints(piece).size());
            weights.push_back(w);
            totalWeight += w;
        }
        double cursor = from;
        const double duration = std::max(0.0, to - from);
        for (std::size_t i = 0; i < pieces.size(); ++i) {
            const double end = (i + 1 == pieces.size()) ? to : cursor + duration * static_cast<double>(weights[i]) / static_cast<double>(totalWeight);
            Segment seg;
            seg.start = cursor;
            seg.end = std::max(cursor, end);
            seg.text = pieces[i];
            allSegments.push_back(std::move(seg));
            cursor = end;
        }
    }
    if (allSegments.empty()) {
        result.error = "Qwen3-ASR 未识别出文字（音频可能为静音、纯音乐或语言不受支持）";
        return result;
    }
    if (!detectedLanguage.empty()) result.language = detectedLanguage;
    // v0.6.4：这里所有句子时间来自 VAD 边界/标点字符比例，只能是 Estimated，不是逐词对齐。
    for (auto &seg : allSegments) seg.timestampSource = TimestampSource::Estimated;
    result.segments = std::move(allSegments);
    result.ok = true;
    if (progress) progress(100, "识别完成");
    return result;
}

#else  // !ECHOLRC_HAVE_QWEN3_ASR

TranscribeResult runQwen3Asr(const std::string &, const std::string &, const TranscribeOptions &, ProgressFn, CancelFn) {
    TranscribeResult result;
    result.error = "此构建未启用 Qwen3-ASR（需以 ECHOLRC_WITH_QWEN3_ASR=ON 构建并带 transcribe.cpp 运行时）";
    return result;
}

#endif  // ECHOLRC_HAVE_QWEN3_ASR

}  // namespace echolrc
