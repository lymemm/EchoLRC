// EchoLRC Audio Pipeline 公共辅助（v0.6.4 P1 起步）
#pragma once

#include <string>

namespace echolrc::audio {

// 构造 FFmpeg 音频滤镜链；多个效果合并为单条 -af 参数，顺序：denoise → loudnorm。
// 空字符串表示不添加 -af。
std::string buildAudioFilterChain(bool denoise, bool normalizeLoudness);

}  // namespace echolrc::audio
