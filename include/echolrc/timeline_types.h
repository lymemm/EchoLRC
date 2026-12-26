// EchoLRC 统一时间轴基础类型（v0.6.4 起逐步启用）
// 目标：ASR / Alignment / 导出 / UI 共用同一套可追溯来源的数据结构。
// 当前为兼容期：Segment 仍保留秒级 start/end/text，新字段只追加在末尾。
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace echolrc {

// 时间戳来源：不允许把估算时间伪装成对齐结果。
enum class TimestampSource {
    Unknown = 0,       // 旧数据或引擎未声明
    Native,            // ASR 模型原生 token/segment 时间（如 whisper.cpp）
    ForcedAlignment,   // 独立 Alignment 模型校准
    Estimated,         // VAD/分块/字符比例估算，仅临时展示
    Manual             // 用户手工调整
};

const char *timestampSourceName(TimestampSource source);

// v0.6.5 时间基准：Token/采样位置统一使用 ASR 标准化时钟（16kHz 单声道 s16）。
// 后续 Alignment / 人声分离等模块的输出也必须换算到这个时钟（或显式带 TimelineClock）。
inline constexpr int kAsrTimelineSampleRate = 16000;

// 时间基准描述：采样位置本身不携带采样率，统一由此结构或 kAsrTimelineSampleRate 给出。
struct TimelineClock {
    int sampleRate = kAsrTimelineSampleRate;
    int64_t totalSamples = 0;
};

double samplesToSeconds(int64_t samples, const TimelineClock &clock);
double samplesToSeconds(int64_t samples, int sampleRate = kAsrTimelineSampleRate);
int64_t secondsToSamples(double seconds, const TimelineClock &clock);
int64_t secondsToSamples(double seconds, int sampleRate = kAsrTimelineSampleRate);
TimelineClock asrTimelineClock(int64_t totalSamples = 0);
bool isValidTimelineClock(const TimelineClock &clock);
// 把采样区间限制在 [0,totalSamples]（totalSamples<=0 时不限制上界），返回规范化后的闭区间；无效返回 false。
bool clampSampleRange(int64_t *startSample, int64_t *endSample, const TimelineClock &clock);

// 词/字级时间片（用于逐字、逐词歌词时间轴）；采样位置以 sampleRate 为基准。
struct Token {
    std::string text;
    int64_t startSample = -1;
    int64_t endSample = -1;
    float confidence = -1.0f;
    TimestampSource timestampSource = TimestampSource::Unknown;
};

// 文本三态：原始模型输出、规范化结果、用户编辑结果必须分别保存。
// 兼容期若三者全为空，表示尚未填充，此时以 Segment::text 为准。
struct TranscriptText {
    std::string rawText;
    std::string normalizedText;
    std::string editedText;

    bool empty() const { return rawText.empty() && normalizedText.empty() && editedText.empty(); }
};

// 非语言声音事件（吸气、叹气、笑声、哼唱等），与歌词文本分离。
struct VocalEvent {
    std::string id;
    std::string eventType;
    int64_t startSample = -1;
    int64_t endSample = -1;
    float confidence = -1.0f;
    TimestampSource timestampSource = TimestampSource::Unknown;
};

// 阶段 2 的 TimelineItem 草案：先提供结构，现有导出/UI 仍使用 Segment。
struct TimelineItem {
    int64_t startSample = -1;
    int64_t endSample = -1;
    TranscriptText texts;
    std::vector<Token> tokens;
    std::vector<VocalEvent> vocalEvents;
    float confidence = -1.0f;
    TimestampSource timestampSource = TimestampSource::Unknown;
};

}  // namespace echolrc
