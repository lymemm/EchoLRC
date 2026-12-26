// EchoLRC 统一时间轴基础类型辅助（v0.6.4 P0）
#include "echolrc/timeline_types.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace echolrc {

const char *timestampSourceName(TimestampSource source) {
    switch (source) {
    case TimestampSource::Native: return "native";
    case TimestampSource::ForcedAlignment: return "forced_alignment";
    case TimestampSource::Estimated: return "estimated";
    case TimestampSource::Manual: return "manual";
    case TimestampSource::Unknown: return "unknown";
    }
    return "unknown";
}

double samplesToSeconds(int64_t samples, const TimelineClock &clock) {
    if (clock.sampleRate <= 0) return 0.0;
    return static_cast<double>(samples) / static_cast<double>(clock.sampleRate);
}
double samplesToSeconds(int64_t samples, int sampleRate) {
    TimelineClock c; c.sampleRate = sampleRate; return samplesToSeconds(samples, c);
}
int64_t secondsToSamples(double seconds, const TimelineClock &clock) {
    // v0.6.5.1 防御：NaN/Inf/非法采样率返回 0；超出 int64 的极端输入饱和到边界，避免 llround 溢出 UB。
    if (clock.sampleRate <= 0 || !std::isfinite(seconds)) return 0;
    const long double scaled = static_cast<long double>(seconds) * static_cast<long double>(clock.sampleRate);
    if (scaled >= static_cast<long double>(std::numeric_limits<int64_t>::max())) return std::numeric_limits<int64_t>::max();
    if (scaled <= static_cast<long double>(std::numeric_limits<int64_t>::min())) return std::numeric_limits<int64_t>::min();
    return static_cast<int64_t>(std::llround(scaled));
}
int64_t secondsToSamples(double seconds, int sampleRate) {
    TimelineClock c; c.sampleRate = sampleRate; return secondsToSamples(seconds, c);
}
TimelineClock asrTimelineClock(int64_t totalSamples) {
    TimelineClock c; c.sampleRate = kAsrTimelineSampleRate; c.totalSamples = std::max<int64_t>(0, totalSamples); return c;
}
bool isValidTimelineClock(const TimelineClock &clock) {
    return clock.sampleRate == kAsrTimelineSampleRate && clock.totalSamples >= 0;
}
bool clampSampleRange(int64_t *startSample, int64_t *endSample, const TimelineClock &clock) {
    if (!startSample || !endSample || clock.sampleRate <= 0) return false;
    int64_t a = *startSample, b = *endSample;
    if (b < a) std::swap(a, b);
    if (clock.totalSamples > 0) {
        a = std::min(a, clock.totalSamples);
        b = std::min(b, clock.totalSamples);
    }
    a = std::max<int64_t>(0, a); b = std::max<int64_t>(0, b);
    *startSample = a; *endSample = b;
    return b > a;
}

}  // namespace echolrc
