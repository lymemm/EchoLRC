#include "echolrc/audio/audio_pipeline.h"

namespace echolrc::audio {

std::string buildAudioFilterChain(bool denoise, bool normalizeLoudness) {
    std::string filter;
    if (denoise) filter = "afftdn=nf=-25";
    if (normalizeLoudness) {
        if (!filter.empty()) filter += ",";
        filter += "loudnorm=I=-16:TP=-1.5:LRA=11";
    }
    return filter;
}

}  // namespace echolrc::audio
