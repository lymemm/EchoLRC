// 语音识别管线：FFmpeg 标准化 → 可选人声分离/降噪 → 分块 → whisper.cpp → 时间轴校正
#include "echolrc/echolrc.h"
#include "echolrc/audio/audio_pipeline.h"
#include "echolrc/audio/chunk_scheduler.h"
#include "echolrc/log.hpp"

#include "transcribe_internal.h"
#include "file_transaction.h"
#include "standard_wav.h"
#include "echolrc/sherpa_engine.h"

#include <algorithm>
#include <chrono>
#include <climits>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <mutex>
#include <sstream>
#include <thread>
#include <atomic>
#include <fstream>
#include <cstring>
#include <cstdint>
#include <cstdio>

#ifdef ECHOLRC_HAVE_JSON
#include "nlohmann/json.hpp"
#endif

#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif

#ifdef ECHOLRC_HAVE_WHISPER
#include "whisper.h"
#endif

namespace echolrc {

namespace fs = std::filesystem;

bool hasWhisperSupport() {
#ifdef ECHOLRC_HAVE_WHISPER
    return true;
#else
    return false;
#endif
}

namespace {

#ifdef ECHOLRC_HAVE_WHISPER
std::mutex g_whisperMutex;
constexpr std::size_t kMinimumFrames = detail::StandardWav::sampleRate / 10;
TranscribeResult runWhisperPcm(const std::vector<float> &pcm, const std::string &modelPath,
                               const TranscribeOptions &options, ProgressFn progress, CancelFn cancel);
#endif

std::string formatTimestamp(double seconds) {
    char buf[64];
    int total = static_cast<int>(std::floor(seconds));
    std::snprintf(buf, sizeof(buf), "%02d:%02d:%02d", total / 3600, (total / 60) % 60, total % 60);
    return buf;
}

}  // namespace

double wavDurationSeconds(const std::string &wavPath);

// ------------------------------------------------------------------ FFmpeg 预处理
namespace {

struct PreparedAudio {
    std::string wavPath;
    double duration = 0.0;
    bool ok = false;
    std::string error;
};

bool runFfmpegToWav(const std::string &ffmpeg, const std::string &input, const std::string &output,
                    const TranscribeOptions &options) {
    std::vector<std::string> args = {ffmpeg, "-hide_banner", "-nostdin", "-loglevel", "error", "-y", "-i", input};
    // v0.6.4：滤镜链抽到 Audio Pipeline；多个效果合并为单条 -af，避免同名参数互相覆盖。
    const std::string audioFilter = audio::buildAudioFilterChain(options.denoise, options.normalizeLoudness);
    if (!audioFilter.empty()) args.insert(args.end(), {"-af", audioFilter});
    args.insert(args.end(), {"-vn", "-map_metadata", "-1", "-ac", "1", "-ar", "16000", "-sample_fmt", "s16", "-c:a",
                             "pcm_s16le", "-f", "wav", output});
    ProcessResult r = runProcessArgs(args);
    if (std::getenv("ECHOLRC_DEBUG_PROCESS")) {
        for (const auto &s : args) fprintf(stderr, "[arg] %s\n", s.c_str());
        fprintf(stderr, "[exit] %d\n[out] %s\n", r.exitCode, r.output.c_str());
    }
    return r.exitCode == 0;
}

PreparedAudio prepareAudio(const std::string &audioPath, const TranscribeOptions &options, ProgressFn &progress,
                           CancelFn &cancel, detail::ScratchDirectory &scratch) {
    PreparedAudio prep;
    std::error_code ec;
    if (!fs::exists(fs::u8path(audioPath), ec)) {
        prep.error = "音频文件不存在: " + audioPath;
        logError("transcribe", prep.error);
        return prep;
    }
    const std::string ffmpeg = options.ffmpegPath.empty() ? findFfmpeg() : options.ffmpegPath;
    if (ffmpeg.empty()) {
        prep.error = "未找到 FFmpeg。请安装 FFmpeg 并加入 PATH，或在配置中设置 ffmpegPath。";
        logError("transcribe", prep.error);
        return prep;
    }
    auto parent = fs::temp_directory_path(ec);
    if (ec || !scratch.create(parent, ec)) {
        parent = fs::current_path(ec);
        if (ec || !scratch.create(parent, ec)) {
            prep.error = "无法创建音频预处理目录: " + ec.message();
            return prep;
        }
    }
    const auto &tmpRoot = scratch.path;
    logDebug("transcribe", "临时目录: " + tmpRoot.u8string() + "；FFmpeg: " + ffmpeg);

    std::string sourceForAsr = audioPath;

    // 可选高级模块：人声分离（用户自定义本地命令，{input}/{output} 占位符）
    if (!options.separationCommand.empty()) {
        if (progress) progress(4, "正在执行本地人声分离…");
        std::string sepOut = (tmpRoot / "separated.wav").u8string();
        std::string cmd = options.separationCommand;
        auto replaceAll = [](std::string &s, const std::string &from, const std::string &to) {
            std::size_t pos = 0;
            while ((pos = s.find(from, pos)) != std::string::npos) {
                s.replace(pos, from.size(), to);
                pos += to.size();
            }
        };
        replaceAll(cmd, "{input}", audioPath);
        replaceAll(cmd, "{output}", sepOut);
#ifdef _WIN32
        ProcessResult r = runProcessArgs({"cmd.exe", "/d", "/s", "/c", cmd});
#else
        ProcessResult r = runProcessArgs({"/bin/sh", "-c", cmd});
#endif
        if (r.exitCode == 0 && fs::exists(fs::u8path(sepOut), ec)) {
            sourceForAsr = sepOut;
        } else if (progress) {
            progress(5, "人声分离命令失败，改为直接使用原音频");
        }
        if (cancel && cancel()) {
            prep.error = "已取消";
            return prep;
        }
    }

    std::string fullWav = (tmpRoot / "full.wav").u8string();
    if (progress) progress(8, "正在用 FFmpeg 标准化音频（16kHz 单声道 16bit PCM）…");
    if (!runFfmpegToWav(ffmpeg, sourceForAsr, fullWav, options)) {
        prep.error = "FFmpeg 音频解码失败（文件可能损坏或格式不受支持）";
        return prep;
    }
    prep.wavPath = fullWav;
    prep.duration = wavDurationSeconds(fullWav);
    prep.ok = true;
    return prep;
}

// 分段读取标准 PCM，桌面和 Android 共用，不另外启动 FFmpeg 或写分块文件。
TranscribeResult transcribePrepared(const PreparedAudio &prep, const TranscribeOptions &options, ProgressFn progress,
                                    CancelFn cancel) {
    TranscribeResult result;
    result.engine = options.engine.empty() ? "whisper.cpp" : options.engine;
    result.modelPath = options.modelPath;
    result.language = options.language.empty() ? "auto" : options.language;
    result.durationSeconds = prep.duration;
    auto started = std::chrono::steady_clock::now();
    logInfo("transcribe", "开始引擎识别: engine=" + result.engine + " model=" + options.modelPath + " wavDuration=" + std::to_string(prep.duration) + "s language=" + result.language);

    bool engineOk = true;
    Engine engineType = parseEngine(options.engine, &engineOk);
    if (!engineOk) {
        result.error = "未知的识别引擎: " + options.engine;
        logError("transcribe", result.error);
        return result;
    }

    std::vector<Segment> allSegments;

    if (engineType == Engine::WhisperCpp) {
#ifdef ECHOLRC_HAVE_WHISPER
        if (options.modelPath.empty() || !fs::exists(fs::u8path(options.modelPath))) {
            result.error = "模型文件不存在: " + options.modelPath + "。请导入 ggml-*.bin 模型。";
            return result;
        }
        detail::StandardWav wav(prep.wavPath);
        const auto total = wav.frameCount();
        if (total < kMinimumFrames) {
            result.error = "需要至少 0.1 秒的 16 kHz 单声道 16-bit PCM WAV";
            return result;
        }
        // v0.6.4：分块长度/尾块合并由 ChunkScheduler 纯函数规划（当前沿用 300s 无重叠兼容策略）。
        const auto chunkPlan = audio::planChunks(static_cast<int64_t>(total), audio::whisperSpeechPolicy());
        if (chunkPlan.empty()) {
            result.error = "分块调度失败（音频太短或无有效帧）";
            return result;
        }
        result.chunkCount = static_cast<int>(chunkPlan.size());
        result.durationSeconds = static_cast<double>(total) / detail::StandardWav::sampleRate;
        std::vector<float> pcm;
        for (std::size_t chunk = 0; chunk < chunkPlan.size(); ++chunk) {
            if (cancel && cancel()) {
                result.error = "已取消";
                result.cancelled = true;
                return result;
            }
            const auto first = static_cast<std::size_t>(chunkPlan[chunk].beginSample);
            const auto count = static_cast<std::size_t>(chunkPlan[chunk].frameCount);
            if (!wav.readFrames(first, count, pcm)) {
                result.error = "读取 WAV 采样失败";
                return result;
            }
            const double chunkStart = static_cast<double>(first) / detail::StandardWav::sampleRate;
            auto chunkProgress = [&](int percent, const std::string &message) {
                if (!progress) return;
                const double overall = (static_cast<double>(chunk) + std::max(0, std::min(100, percent)) / 100.0) /
                                       static_cast<double>(chunkPlan.size()) * 100.0;
                progress(std::max(10, std::min(99, static_cast<int>(overall))), message);
            };
            TranscribeResult partial = runWhisperPcm(pcm, options.modelPath, options, chunkProgress, cancel);
            if (!partial.ok) {
                if (partial.cancelled) {
                    result.cancelled = true;
                    result.error = "已取消";
                    return result;
                }
                result.error = partial.error;
                return result;
            }
            if (chunk == 0 && !partial.language.empty()) result.language = partial.language;
            for (auto seg : partial.segments) {
                seg.start += chunkStart;
                seg.end += chunkStart;
                // 原生 token 时间同样加全局 chunk 偏移（16kHz 采样位置）。
                for (auto &tok : seg.tokens) {
                    if (tok.startSample >= 0) tok.startSample += static_cast<int64_t>(first);
                    if (tok.endSample >= 0) tok.endSample += static_cast<int64_t>(first);
                }
                allSegments.push_back(std::move(seg));
            }
        }
#else
        result.error = "构建时未启用 whisper.cpp（ECHOLRC_WITH_WHISPER=OFF）";
        return result;
#endif
    } else if (engineType == Engine::Qwen3Asr) {
        TranscribeResult partial = runQwen3Asr(prep.wavPath, options.modelPath, options, progress, cancel);
        if (!partial.ok) {
            result.error = partial.error;
            result.cancelled = partial.cancelled;
            return result;
        }
        allSegments = std::move(partial.segments);
        // v0.6.4：Qwen3-ASR 无原生时间戳；当前输出是 VAD 边界/字符比例的句级估算，必须显式标注。
        for (auto &seg : allSegments) seg.timestampSource = TimestampSource::Estimated;
        result.chunkCount = partial.chunkCount;
        if (!partial.language.empty()) result.language = partial.language;
    } else if (engineType == Engine::SherpaOnnx) {
        result.chunkCount = 1;
        TranscribeResult partial = runSherpaEngine(prep.wavPath, options.modelPath, options, progress, cancel);
        if (!partial.ok) {
            result.error = partial.error;
            result.cancelled = partial.cancelled;
            return result;
        }
        allSegments = std::move(partial.segments);
        if (!partial.language.empty()) result.language = partial.language;
    } else {
        result.chunkCount = 1;
        TranscribeResult partial = runExternalEngine(prep.wavPath, options, engineType, progress, cancel);
        if (!partial.ok) {
            result.error = partial.error;
            result.cancelled = partial.cancelled;
            return result;
        }
        allSegments = partial.segments;
    }

    // 时间轴校正
    const int64_t offsetSamples = static_cast<int64_t>(std::llround(options.offsetSeconds * 16000.0));
    for (auto &seg : allSegments) {
        seg.start += options.offsetSeconds;
        seg.end += options.offsetSeconds;
        for (auto &tok : seg.tokens) {
            if (tok.startSample >= 0) tok.startSample += offsetSamples;
            if (tok.endSample >= 0) tok.endSample += offsetSamples;
        }
    }
    if (options.maxSegmentChars > 0) allSegments = TimelineEditor::splitLong(allSegments, static_cast<std::size_t>(options.maxSegmentChars));
    TimelineEditor::normalize(allSegments, result.durationSeconds > 0 ? result.durationSeconds + std::max(0.0, options.offsetSeconds) : 0.0);
    // v0.6.4 P0 兼容填充：text 仍为规范字段；三态文本初值取引擎输出，后续编辑/规范化再分别更新。
    for (auto &seg : allSegments) {
        if (seg.texts.empty()) {
            seg.texts.rawText = seg.text;
            seg.texts.normalizedText = seg.text;
            seg.texts.editedText = seg.text;
        }
    }
    result.segments = std::move(allSegments);
    result.ok = true;
    result.elapsedSeconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
    logInfo("transcribe", "引擎识别完成: engine=" + result.engine + " language=" + result.language + " duration=" + std::to_string(result.durationSeconds) + "s chunks=" +
                          std::to_string(result.chunkCount) + " segments=" + std::to_string(result.segments.size()) + " elapsed=" + std::to_string(result.elapsedSeconds) + "s");
    if (progress) progress(100, "识别完成");
    return result;
}

}  // namespace

TranscribeResult transcribeStandardWav(const std::string &wavPath, const TranscribeOptions &options, ProgressFn progress,
                                       CancelFn cancel) {
    PreparedAudio prep;
    std::error_code ec;
    if (!fs::exists(fs::u8path(wavPath), ec)) {
        TranscribeResult r;
        r.error = "WAV 文件不存在: " + wavPath;
        return r;
    }
    prep.wavPath = wavPath;
    prep.duration = wavDurationSeconds(wavPath);
    prep.ok = true;
    return transcribePrepared(prep, options, progress, cancel);
}

TranscribeResult transcribeFile(const std::string &audioPath, const TranscribeOptions &options, ProgressFn progress,
                                CancelFn cancel) {
    logInfo("transcribe", "transcribeFile 开始: file=" + audioPath + " engine=" + options.engine + " model=" + options.modelPath +
                          " language=" + options.language + " threads=" + std::to_string(options.threads) + " gpu=" + (options.useGpu ? "1" : "0") +
                          " translate=" + (options.translate ? "1" : "0") + " offset=" + std::to_string(options.offsetSeconds) +
                          " maxChars=" + std::to_string(options.maxSegmentChars) + " ffmpeg=" + options.ffmpegPath);
    if (cancel && cancel()) {
        TranscribeResult r;
        r.error = "已取消";
        r.cancelled = true;
        return r;
    }
    if (progress) progress(2, "准备音频…");
    detail::ScratchDirectory scratch;
    PreparedAudio prep = prepareAudio(audioPath, options, progress, cancel, scratch);
    TranscribeResult result;
    if (!prep.ok) {
        result.error = prep.error;
        result.cancelled = (prep.error == "已取消");
        logError("transcribe", "音频预处理失败: file=" + audioPath + " error=" + prep.error);
        return result;
    }
    logInfo("transcribe", "音频预处理完成: wav=" + prep.wavPath + " duration=" + std::to_string(prep.duration) + "s");
    return transcribePrepared(prep, options, progress, cancel);
}

// ------------------------------------------------------------------ whisper.cpp
#ifdef ECHOLRC_HAVE_WHISPER
namespace {

struct WhisperProgressState {
    ProgressFn *progress = nullptr;
    std::mutex mutex;
};

void onWhisperProgress(struct whisper_context * /*ctx*/, struct whisper_state * /*state*/, int progress, void *userData) {
    auto *st = static_cast<WhisperProgressState *>(userData);
    if (!st || !st->progress || !*st->progress) return;
    // whisper.cpp 的进度按编码器位置给出（0~100），映射到 10~97 区间
    int mapped = 10 + static_cast<int>(progress * 0.87);
    std::lock_guard<std::mutex> lock(st->mutex);
    (*st->progress)(std::max(10, std::min(97, mapped)), "whisper.cpp 推理中…");
}

struct CancelState {
    CancelFn *cancel = nullptr;
};

bool onWhisperAbort(void *userData) {
    auto *st = static_cast<CancelState *>(userData);
    // BUGFIX: 这里必须真正调用取消回调函数；写成 *st->cancel 只是 std::function::operator bool，
    // 对任何非空回调恒为 true，导致 whisper 的 abort_callback 总是请求中止（单文件 CLI
    // 传空 CancelFn 时侥幸正常，而 GUI/批量队列传入非空回调后 encoder 立即返回失败 -6）。
    if (st && st->cancel && *st->cancel && (*st->cancel)()) return true;
    return false;
}

TranscribeResult runWhisperPcm(const std::vector<float> &pcm, const std::string &modelPath,
                               const TranscribeOptions &options, ProgressFn progress, CancelFn cancel) {
    TranscribeResult result;
    result.modelPath = modelPath;
    std::lock_guard<std::mutex> lock(g_whisperMutex);
    if (cancel && cancel()) {
        result.error = "已取消";
        result.cancelled = true;
        return result;
    }

    whisper_context_params cparams = whisper_context_default_params();
    cparams.use_gpu = options.useGpu;
    whisper_context *ctx = whisper_init_from_file_with_params(modelPath.c_str(), cparams);
    if (!ctx) {
        result.error = "无法加载 whisper 模型: " + modelPath + "（请确认是 ggml-*.bin 格式）";
        return result;
    }

    whisper_full_params params = whisper_full_default_params(WHISPER_SAMPLING_BEAM_SEARCH);
    params.print_realtime = false;
    params.print_progress = false;
    params.print_timestamps = false;
    params.print_special = false;
    params.translate = options.translate;
    params.n_threads = options.threads > 0 ? options.threads : std::max(1, static_cast<int>(std::thread::hardware_concurrency()));
    params.language = (options.language.empty() || options.language == "auto") ? "auto" : options.language.c_str();
    // whisper.cpp: language="auto" enables auto detection; detect_language=true means detect-only (no transcription).
    params.detect_language = false;
    params.no_timestamps = false;
    params.token_timestamps = true;
    params.beam_search.beam_size = 5;
    params.max_len = 0;
    params.split_on_word = false;
    params.suppress_nst = true;
    if (!options.initialPrompt.empty()) params.initial_prompt = options.initialPrompt.c_str();

    WhisperProgressState progressState;
    progressState.progress = &progress;
    params.progress_callback = &onWhisperProgress;
    params.progress_callback_user_data = &progressState;
    CancelState cancelState;
    cancelState.cancel = &cancel;
    params.abort_callback = &onWhisperAbort;
    params.abort_callback_user_data = &cancelState;

    if (cancel && cancel()) {
        whisper_free(ctx);
        result.error = "已取消";
        result.cancelled = true;
        return result;
    }

    int ret = whisper_full(ctx, params, pcm.data(), static_cast<int>(pcm.size()));
    bool zhFallback = false;
    if (ret != 0 && (options.language.empty() || options.language == "auto") && !(cancel && cancel())) {
        // whisper.cpp 自动语言检测在部分平台/短音频上可能失败（本机 Linux 实测 -3/-6）。
        // 不更换引擎：彻底丢弃失败后的 context（其内部状态可能已被破坏），重新加载同一模型，
        // 以中文（常见使用场景）显式解码。仅当用户语言为 auto 时触发。
        whisper_free(ctx);
        params.detect_language = false;
        params.language = "zh";
        ctx = whisper_init_from_file_with_params(modelPath.c_str(), cparams);
        if (!ctx) {
            result.error = "自动语言检测失败，重新加载模型也失败: " + modelPath;
            return result;
        }
        ret = whisper_full(ctx, params, pcm.data(), static_cast<int>(pcm.size()));
        zhFallback = (ret == 0);
    }
    if (ret != 0) {
        whisper_free(ctx);
        if (cancel && cancel()) {
            result.error = "已取消";
            result.cancelled = true;
        } else {
            result.error = "whisper.cpp 推理失败（错误码 " + std::to_string(ret) + "）。可尝试在界面上把识别语言从 auto 改为具体语言（如 zh 或 en）。";
        }
        return result;
    }

    const int n = whisper_full_n_segments(ctx);
    for (int i = 0; i < n; ++i) {
        const char *text = whisper_full_get_segment_text(ctx, i);
        if (!text) continue;
        Segment seg;
        seg.start = static_cast<double>(whisper_full_get_segment_t0(ctx, i)) * 0.01;  // whisper.cpp 时间单位 10ms
        seg.end = static_cast<double>(whisper_full_get_segment_t1(ctx, i)) * 0.01;
        seg.text = trim(std::string(text));
        seg.timestampSource = TimestampSource::Native;
        // v0.6.4 P0：把已启用的 token_timestamps 从底层读入统一结果。
        // whisper token 时间 t0/t1 单位为 10ms；16000Hz 下 10ms = 160 samples。
        const int nTokens = whisper_full_n_tokens(ctx, i);
        const int firstSpecial = static_cast<int>(whisper_token_eot(ctx));
        for (int j = 0; j < nTokens; ++j) {
            const whisper_token_data td = whisper_full_get_token_data(ctx, i, j);
            if (static_cast<int>(td.id) >= firstSpecial) continue;  // 跳过控制/时间戳等特殊 token
            const char *tokText = whisper_full_get_token_text(ctx, i, j);
            if (!tokText || !*tokText) continue;
            Token tok;
            tok.text = tokText;
            tok.startSample = static_cast<int64_t>(td.t0) * 160;  // 10ms @ 16kHz
            tok.endSample = static_cast<int64_t>(td.t1) * 160;
            if (tok.endSample < tok.startSample) tok.endSample = tok.startSample;
            tok.confidence = td.p;
            tok.timestampSource = TimestampSource::Native;
            seg.tokens.push_back(std::move(tok));
        }
        if (!seg.text.empty()) result.segments.push_back(std::move(seg));
    }
    if (zhFallback) {
        result.language = "zh";
    } else {
        const int langId = whisper_full_lang_id(ctx);
        const char *lang = langId >= 0 ? whisper_lang_str(langId) : nullptr;
        if (lang) result.language = lang;
    }
    whisper_free(ctx);
    result.ok = true;
    return result;
}
}  // namespace

TranscribeResult runWhisperEngine(const std::string &wavPath, const std::string &modelPath,
                                  const TranscribeOptions &options, ProgressFn progress, CancelFn cancel) {
    detail::StandardWav wav(wavPath);
    std::vector<float> pcm;
    if (wav.frameCount() < kMinimumFrames || wav.frameCount() > static_cast<std::size_t>(INT_MAX) ||
        !wav.readFrames(0, wav.frameCount(), pcm)) {
        TranscribeResult result;
        result.error = "无法读取标准 PCM WAV: " + wavPath;
        return result;
    }
    return runWhisperPcm(pcm, modelPath, options, std::move(progress), std::move(cancel));
}
#else
TranscribeResult runWhisperEngine(const std::string &, const std::string &, const TranscribeOptions &,
                                  ProgressFn, CancelFn) {
    TranscribeResult r;
    r.error = "构建时未启用 whisper.cpp";
    return r;
}
#endif

}  // namespace echolrc
