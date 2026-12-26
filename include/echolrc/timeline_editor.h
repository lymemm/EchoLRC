// EchoLRC TimelineEditor：UI/服务层统一编辑入口（v0.6.5）
// 所有会修改 Segment/token/三态文本的操作都经过这里，保证时间戳来源与 Token 不静默丢失。
#pragma once

#include <cstddef>
#include <vector>

#include "echolrc/echolrc.h"

namespace echolrc {

class TimelineEditor {
public:
    static std::vector<Segment> shift(const std::vector<Segment> &segments, double deltaSeconds);
    static bool merge(std::vector<Segment> &segments, std::size_t index);
    static bool split(std::vector<Segment> &segments, std::size_t index, double atSeconds);
    static bool splitByText(std::vector<Segment> &segments, std::size_t index, std::size_t charPos);
    static void normalize(std::vector<Segment> &segments, double audioDuration = 0.0);
    static std::vector<Segment> splitLong(const std::vector<Segment> &segments, std::size_t maxChars);
};

}  // namespace echolrc
