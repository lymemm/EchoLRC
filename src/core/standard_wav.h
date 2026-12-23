#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace echolrc::detail {

// Bounded reader for the WAV produced by FFmpeg and Android's media bridge.
class StandardWav {
public:
    static constexpr unsigned sampleRate = 16000;
    explicit StandardWav(const std::string &path) : in_(std::filesystem::u8path(path), std::ios::binary) {
        unsigned char header[12];
        if (!read(header, sizeof(header)) || std::memcmp(header, "RIFF", 4) || std::memcmp(header + 8, "WAVE", 4)) return;
        in_.seekg(0, std::ios::end);
        const auto end = static_cast<std::streamoff>(in_.tellg());
        in_.seekg(12);
        bool standard = false;
        unsigned char chunk[8];
        while (read(chunk, sizeof(chunk))) {
            const auto size = static_cast<std::streamoff>(little32(chunk + 4));
            const auto pos = static_cast<std::streamoff>(in_.tellg());
            if (pos < 0 || size > end - pos) return;
            if (std::memcmp(chunk, "fmt ", 4) == 0) {
                unsigned char format[16];
                if (size < static_cast<std::streamoff>(sizeof(format)) || !read(format, sizeof(format))) return;
                standard = little16(format) == 1 && little16(format + 2) == 1 && little32(format + 4) == sampleRate &&
                           little16(format + 12) == 2 && little16(format + 14) == 16;
            } else if (std::memcmp(chunk, "data", 4) == 0) {
                if (standard && size % 2 == 0) {
                    data_ = pos;
                    frames_ = static_cast<std::size_t>(size / 2);
                }
                return;
            }
            in_.seekg(pos + size + (size & 1));
        }
    }

    std::size_t frameCount() const { return frames_; }

    bool readFrames(std::size_t first, std::size_t count, std::vector<float> &frames) {
        if (first > frames_ || count > frames_ - first) return false;
        in_.seekg(data_ + 2 * static_cast<std::streamoff>(first));
        frames.resize(count);
        std::array<unsigned char, 16384> chunk;
        for (std::size_t offset = 0; offset < count;) {
            const auto batch = std::min(count - offset, chunk.size() / 2);
            if (!read(chunk.data(), batch * 2)) return false;
            for (std::size_t i = 0; i < batch; ++i) {
                const int sample = little16(chunk.data() + 2 * i);
                frames[offset + i] = (sample < 32768 ? sample : sample - 65536) / 32768.0f;
            }
            offset += batch;
        }
        return true;
    }

private:
    bool read(unsigned char *p, std::size_t size) {
        return static_cast<bool>(in_.read(reinterpret_cast<char *>(p), static_cast<std::streamsize>(size)));
    }
    static unsigned little16(const unsigned char *p) { return p[0] | (static_cast<unsigned>(p[1]) << 8); }
    static std::uint32_t little32(const unsigned char *p) {
        return little16(p) | (static_cast<std::uint32_t>(little16(p + 2)) << 16);
    }
    std::ifstream in_;
    std::streamoff data_ = 0;
    std::size_t frames_ = 0;
};

}  // namespace echolrc::detail
