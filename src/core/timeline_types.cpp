// EchoLRC 统一时间轴基础类型辅助（v0.6.4 P0）
#include "echolrc/timeline_types.h"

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

}  // namespace echolrc
