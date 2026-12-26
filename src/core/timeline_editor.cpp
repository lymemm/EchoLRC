// EchoLRC TimelineEditor 统一编辑入口（v0.6.5）：转发到保持兼容的 timeline.cpp 实现。
#include "echolrc/timeline_editor.h"

namespace echolrc {

std::vector<Segment> TimelineEditor::shift(const std::vector<Segment> &segments, double deltaSeconds) {
    return shiftSegments(segments, deltaSeconds);
}
bool TimelineEditor::merge(std::vector<Segment> &segments, std::size_t index) {
    return mergeSegments(segments, index);
}
bool TimelineEditor::split(std::vector<Segment> &segments, std::size_t index, double atSeconds) {
    return splitSegment(segments, index, atSeconds);
}
bool TimelineEditor::splitByText(std::vector<Segment> &segments, std::size_t index, std::size_t charPos) {
    return splitSegmentByText(segments, index, charPos);
}
void TimelineEditor::normalize(std::vector<Segment> &segments, double audioDuration) {
    normalizeSegments(segments, audioDuration);
}
std::vector<Segment> TimelineEditor::splitLong(const std::vector<Segment> &segments, std::size_t maxChars) {
    return splitLongSegments(segments, maxChars);
}

}  // namespace echolrc
