#include "echolrc/audio/chunk_scheduler.h"

#include <algorithm>

namespace echolrc::audio {

ChunkPolicy whisperSpeechPolicy() {
    // 与 v0.6.3 行为一致：16kHz * 300s = 4,800,000 frames；尾块 < 0.1s 时并入前一块（由 planChunks 统一处理）。
    ChunkPolicy p;
    p.targetFrames = 300 * 16000;
    p.minimumFrames = 1600;  // 0.1s @16k，对应 transcriber.cpp 原来的 kMinimumFrames
    p.overlapFrames = 0;     // 重叠与去重留待 ChunkScheduler 下一阶段
    return p;
}

std::vector<ChunkSpan> planChunks(std::int64_t totalFrames, const ChunkPolicy &policy) {
    std::vector<ChunkSpan> out;
    if (totalFrames <= 0 || policy.targetFrames <= 0) return out;
    const std::int64_t target = std::max<std::int64_t>(1, policy.targetFrames);
    std::int64_t count = (totalFrames + target - 1) / target;
    const std::int64_t tail = totalFrames % target;
    if (totalFrames > target && tail > 0 && tail < policy.minimumFrames && count > 1) --count;
    out.reserve(static_cast<std::size_t>(count));
    for (std::int64_t i = 0; i < count; ++i) {
        const std::int64_t begin = i * target;
        const std::int64_t end = (i + 1 == count) ? totalFrames : std::min(totalFrames, begin + target);
        out.push_back({begin, end - begin});
    }
    return out;
}

}  // namespace echolrc::audio
