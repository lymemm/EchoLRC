// EchoLRC v0.6.6 Phase 3 — 流式 SHA-256（FIPS 180-4），用于对象内容寻址与模型完整性校验。
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

namespace echolrc {

class Sha256 {
public:
    Sha256();
    void update(const void *data, std::size_t length);
    void update(const std::string &text) { update(text.data(), text.size()); }
    // 返回 64 位小写 hex；调用后对象进入已终结状态，不可再 update。
    std::string finalHex();

private:
    void transform(const std::uint8_t block[64]);
    std::array<std::uint32_t, 8> state_{};
    std::array<std::uint8_t, 64> buffer_{};
    std::size_t bufferLength_ = 0;
    std::uint64_t totalBytes_ = 0;
    bool finalized_ = false;
};

std::string sha256Hex(const void *data, std::size_t length);
std::string sha256Hex(const std::string &text);

}  // namespace echolrc
