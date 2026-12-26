// EchoLRC 长音频分块调度（v0.6.4 P1 起步；从 transcriber.cpp 抽出的纯规划逻辑）
#pragma once

#include <cstdint>
#include <vector>

namespace echolrc::audio {

struct ChunkSpan {
    std::int64_t beginSample = 0;
    std::int64_t frameCount = 0;
};

struct ChunkPolicy {
    std::int64_t targetFrames = 0;     // 目标分块长度（采样帧）
    std::int64_t minimumFrames = 0;    // 末尾短于此长度则并入前一块
    std::int64_t overlapFrames = 0;    // 预留：重叠区间（本版不合并重叠结果，默认 0）
};

// 语音/whisper.cpp 的当前兼容策略：16kHz、300 秒、无重叠、合并极小尾块。
ChunkPolicy whisperSpeechPolicy();
// 通用纯函数：把 totalFrames 按 targetFrames 切块；若最后剩余 < minimumFrames 且已有前块，则将其并入最后一块。
// 返回的块按采样位置连续；具体 ASR 的重叠/去重策略在后续阶段实现，本函数不静默丢音频。
std::vector<ChunkSpan> planChunks(std::int64_t totalFrames, const ChunkPolicy &policy);

}  // namespace echolrc::audio
