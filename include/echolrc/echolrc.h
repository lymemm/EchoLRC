// EchoLRC 统一核心接口（libasrcore）
// 所有平台（CLI / Qt 桌面 / Android JNI）共用同一套 C++ 核心。
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "echolrc/timeline_types.h"

namespace echolrc {

inline constexpr const char *kVersion = "0.6.5.1";
inline constexpr const char *kAppName = "EchoLRC";

// ---------------------------------------------------------------- 基础结构
struct Segment {
    double start = 0.0;  // 秒
    double end = 0.0;    // 秒
    std::string text;    // UTF-8 文本（旧接口；兼容期仍为显示/导出的规范文本）
    // v0.6.4 P0：以下为兼容扩展（追加在末尾，旧 {start,end,text} 聚合初始化仍然有效）
    TimestampSource timestampSource = TimestampSource::Unknown;  // 时间来源，见 timeline_types.h
    std::vector<Token> tokens;        // 原生/对齐 token；目前 whisper.cpp 能提供 Native tokens
    TranscriptText texts;             // 三态文本；兼容期为空时以 text 为准
    float confidence = -1.0f;
};

struct LrcMetadata {
    std::string title;
    std::string artist;
    std::string album;
    std::string by;
};

// ---------------------------------------------------------------- 时间轴
std::string toLrc(const std::vector<Segment> &segments, const LrcMetadata &meta = {},
                  bool includeMetadata = true, double offsetSeconds = 0.0);
std::string toSrt(const std::vector<Segment> &segments, double offsetSeconds = 0.0);
std::string toVtt(const std::vector<Segment> &segments, double offsetSeconds = 0.0);
std::string toTxt(const std::vector<Segment> &segments, double offsetSeconds = 0.0);

// 解析标准 LRC（支持一行多时间标签与 [offset:ms]）
std::vector<Segment> parseLrc(const std::string &lrc);
LrcMetadata parseLrcMetadata(const std::string &lrc);

// 编辑操作
std::vector<Segment> shiftSegments(const std::vector<Segment> &segments, double deltaSeconds);
bool mergeSegments(std::vector<Segment> &segments, std::size_t index);
bool splitSegment(std::vector<Segment> &segments, std::size_t index, double atSeconds);
bool splitSegmentByText(std::vector<Segment> &segments, std::size_t index, std::size_t charPos);
// 排序、修正负数/重叠/零时长/空白文本
void normalizeSegments(std::vector<Segment> &segments, double audioDuration = 0.0);
// 对超长识别结果按字符数切分（中英文混合按近似宽度）
std::vector<Segment> splitLongSegments(const std::vector<Segment> &segments, std::size_t maxChars);

std::string trim(const std::string &text);
bool writeTextFile(const std::string &path, const std::string &content, std::string *error = nullptr,
                   bool overwrite = true);
std::string readTextFile(const std::string &path, bool *ok = nullptr);

// ---------------------------------------------------------------- 模型与引擎
enum class Engine { WhisperCpp = 0, SherpaOnnx = 1, FasterWhisper = 2, Qwen3Asr = 3 };

struct EngineInfo {
    std::string id;
    std::string name;
    std::string description;
    bool available = false;
    bool desktopOnly = false;
    std::string unavailableReason;
};

Engine parseEngine(const std::string &id, bool *ok = nullptr);
std::string engineId(Engine engine);
std::vector<EngineInfo> listEngines();

struct ModelInfo {
    std::string path;
    std::string fileName;
    std::string family;  // whisper.cpp / sherpa-onnx / faster-whisper / unknown
    std::string tier;    // light / balanced / high / chinese / other
    std::string note;
    long long bytes = 0;
    bool mobileFriendly = true;
};

ModelInfo classifyModel(const std::string &path);
std::string tierLabel(const std::string &tier);
std::string tierLabelEn(const std::string &tier);
// 扫描模型库目录：ggml-*.bin 文件、sherpa-onnx 模型目录与 faster-whisper CTranslate2 模型目录
std::vector<ModelInfo> scanModels(const std::string &directory);
// 将本地模型（文件或目录）复制到模型库
bool importModel(const std::string &sourcePath, const std::string &modelsDir, ModelInfo *imported = nullptr,
                 std::string *error = nullptr);
// 用户可写的模型库目录（Windows: %LOCALAPPDATA%\EchoLRC\models；Linux: $XDG_DATA_HOME/echolrc/models 或 ~/.local/share/echolrc/models）
std::string defaultUserModelsDir();
// 内置只读模型目录（可执行文件旁 models/；Android 由 Java 传入）
std::string defaultBundledModelsDir();
// 从 ZIP 模型包导入到模型库（包内路径相对于模型库根：ggml-*.bin / sherpa/<名>/ / faster-whisper/<名>/）
bool importModelPack(const std::string &packPath, const std::string &modelsDir, std::vector<ModelInfo> *imported = nullptr,
                     std::string *error = nullptr);
// 解析模型入参：允许绝对/相对路径，或其文件名/内置短名（如 sense-voice、whisper-base、base）
std::string resolveModelPath(const std::string &modelPath, const std::string &engine);
// 扫描所有模型库（用户库 + 内置库 + 可选额外目录），按规范化路径去重；用户库优先
std::vector<ModelInfo> scanModelLibraries(const std::string &extraDir = "");

struct DeviceRecommendation {
    std::string tierHint;
    std::vector<std::string> suggestedTiers;
    std::string deviceSummary;
};
DeviceRecommendation recommendForDevice();

// ---------------------------------------------------------------- 配置
struct Config {
    std::string engine = "whisper.cpp";
    std::string language = "zh";                 // v0.5.0 默认中文（旧配置缺省 "auto" 在首次升级时迁移为 zh）
    std::string modelDir;
    std::string outputDir;
    std::vector<std::string> formats = {"lrc", "txt"};  // v0.5.0 默认勾选 LRC + TXT
    std::string ffmpegPath;
    std::string separationCommand;
    bool embedMp3 = true;         // 兼容旧配置：任意一种内嵌开启即为 true；新代码分别使用 embedUslt / embedSylt
    bool embedUslt = false;       // ID3v2 USLT：无时间轴的纯文本歌词
    bool embedSylt = true;        // ID3v2 SYLT：带时间轴的同步歌词（v0.5.0 默认勾选）
    bool backup = true;
    bool denoise = false;          // 保留字段兼容旧配置/CLI；桌面界面自 v0.5.0 不再提供该选项
    bool normalizeLoudness = false; // 同上
    bool translate = false;
    bool useGpu = true;           // v0.5.0 默认勾选 GPU 加速（仅 whisper.cpp 生效）
    int threads = 0;
    double offsetSeconds = 0.0;
    int maxSegmentChars = 0;
    // v0.6.2 播放器：左右方向键快退/快进步长（秒）与长按倍速快进/快退（不改音频音调，按倍速连续定位）
    int seekStepSeconds = 5;
    bool longPressSpeed = true;
    double longPressSpeedFactor = 2.0;
    bool logging = false;      // 本地日志，默认关闭；在设置中显式开启后才写入日志文件
    int defaultsRevision = 3;  // 3 = v0.6.0 Qwen3-ASR 默认引擎（仅带 Qwen 运行时的构建）；旧配置自动迁移
};
std::string defaultConfigPath();
Config loadConfig(const std::string &path, std::string *error = nullptr);
bool saveConfig(const std::string &path, const Config &config, std::string *error = nullptr);
std::vector<std::string> splitFormats(const std::string &csv);

// ---------------------------------------------------------------- 音频处理
struct ProcessResult {
    int exitCode = -1;
    std::string output;  // stdout + stderr
};
ProcessResult runProcessArgs(const std::vector<std::string> &args);
std::string findFfmpeg(const std::string &explicitPath = {});
std::string findFfprobe(const std::string &ffmpegPath = {});
bool probeAudioDuration(const std::string &stdWavPath, double *durationSeconds);

// ---------------------------------------------------------------- 识别
struct TranscribeOptions {
    std::string engine = "whisper.cpp";
    std::string modelPath;
    std::string language = "auto";
    int threads = 0;
    bool translate = false;
    bool useGpu = false;
    bool normalizeLoudness = false;
    bool denoise = false;
    std::string initialPrompt;
    double offsetSeconds = 0.0;
    int maxSegmentChars = 0;
    std::string ffmpegPath;
    std::string separationCommand;
};

using ProgressFn = std::function<void(int percent, const std::string &message)>;
using CancelFn = std::function<bool()>;

struct TranscribeResult {
    bool ok = false;
    std::string error;
    std::vector<Segment> segments;
    std::string engine;
    std::string modelPath;
    std::string language;
    double durationSeconds = 0.0;
    double elapsedSeconds = 0.0;
    int chunkCount = 1;
    bool cancelled = false;
};

// 完整管线：FFmpeg 标准化 → 可选人声分离 → whisper.cpp 识别 → 时间轴校正
TranscribeResult transcribeFile(const std::string &audioPath, const TranscribeOptions &options,
                                ProgressFn progress = {}, CancelFn cancel = {});
// 直接识别已经标准化的 16kHz/单声道/16bit PCM WAV（Android 层使用）
TranscribeResult transcribeStandardWav(const std::string &wavPath, const TranscribeOptions &options,
                                       ProgressFn progress = {}, CancelFn cancel = {});
// 仅执行 whisper.cpp 推理，返回原始分段（不写文件）
TranscribeResult runWhisperEngine(const std::string &wavPath, const std::string &modelPath,
                                  const TranscribeOptions &options, ProgressFn progress, CancelFn cancel);
// Qwen3-ASR（transcribe.cpp）引擎：Silero VAD 分段 + Qwen3-ASR 逐段识别，返回句级估算时间（v0.6.0）
TranscribeResult runQwen3Asr(const std::string &wavPath, const std::string &modelPath,
                             const TranscribeOptions &options, ProgressFn progress = {}, CancelFn cancel = {});
bool hasQwen3AsrSupport();
// 从标准 WAV 读取时长
double wavDurationSeconds(const std::string &wavPath);

// ---------------------------------------------------------------- MP3 内嵌歌词
struct EmbeddedLyrics {
    bool hasUslt = false;
    bool hasSylt = false;
    std::string usltText;
    std::vector<Segment> syltSegments;
};

// 写入 ID3v2 歌词：writeUslt=无时间轴歌词(USLT)，writeSylt=同步歌词(SYLT)。
// v0.5.0 起写入后会回读校验（USLT 文本一致 / SYLT 时间与文本一致），失败自动重试最多 3 次，
// 仍失败时 error 为："往 <文件> 文件中导入歌词失败，原因：“<原因>”"。
bool writeMp3Lyrics(const std::string &mp3Path, const std::vector<Segment> &segments, const LrcMetadata &meta,
                    bool backup = true, std::string *error = nullptr,
                    bool writeUslt = true, bool writeSylt = true);
EmbeddedLyrics readMp3Lyrics(const std::string &mp3Path, std::string *error = nullptr);

// ---------------------------------------------------------------- 导出文件
struct ExportOptions {
    std::string outputDir;                      // 空则输出到音频同目录
    std::vector<std::string> formats = {"lrc", "txt"};
    bool embedMp3 = false;                      // 兼容旧调用：embedUslt/embedSylt 都未开启且此标记为 true 时视为两者都写
    bool embedUslt = false;                     // 仅写 ID3v2 USLT（无时间轴歌词）
    bool embedSylt = false;                     // 仅写 ID3v2 SYLT（同步歌词）
    bool backup = true;
    std::string baseName;                       // 空则使用音频文件主名
    LrcMetadata metadata;
    bool overwrite = false;  // false: 旧文件保留原名，新产物使用编号
};
struct ExportResult {
    std::vector<std::string> files;
    bool ok = false;
    std::string error;
    std::string warning;
};
std::string escapeVtt(const std::string &text);
ExportResult exportOutputs(const std::string &audioPath, const std::vector<Segment> &segments,
                           const ExportOptions &options);

// 环境自检（GUI 关于/诊断对话框使用）
struct Diagnostics {
    std::string version;
    std::string ffmpegPath;
    std::string whisperModel;
    bool taglibEnabled = false;
    bool whisperEnabled = false;
    int cpuThreads = 0;
    std::string platform;
};
Diagnostics diagnostics();

}  // namespace echolrc

// v0.6.4：新分层接口从聚合头也会可见；旧 API 保持兼容。
#include "echolrc/asr/i_asr_engine.h"
#include "echolrc/alignment/i_aligner.h"
#include "echolrc/text/i_text_processor.h"
#include "echolrc/timeline_editor.h"
