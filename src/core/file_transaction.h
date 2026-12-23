#pragma once

#include <atomic>
#include <cerrno>
#include <chrono>
#include <filesystem>
#include <string>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(__linux__)
#include <fcntl.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

namespace echolrc::detail {

// Stage beside the destination so publication never crosses filesystems.
class ScratchDirectory {
public:
    ScratchDirectory() = default;
    ScratchDirectory(const ScratchDirectory &) = delete;
    ScratchDirectory &operator=(const ScratchDirectory &) = delete;
    ~ScratchDirectory() {
        if (!path.empty()) {
            std::error_code ignored;
            std::filesystem::remove_all(path, ignored);
        }
    }

    bool create(const std::filesystem::path &parent, std::error_code &ec) {
        static std::atomic<unsigned long long> sequence{0};
        const auto tick = std::chrono::steady_clock::now().time_since_epoch().count();
        for (int i = 0; i < 32; ++i) {
            auto candidate = parent / (".echolrc-tmp-" + std::to_string(tick) + "-" + std::to_string(sequence++));
            if (std::filesystem::create_directory(candidate, ec)) {
                path = std::move(candidate);
                return true;
            }
            if (ec && ec != std::errc::file_exists) return false;
        }
        ec = std::make_error_code(std::errc::file_exists);
        return false;
    }

    std::filesystem::path path;
};

inline bool publishFile(const std::filesystem::path &staged, const std::filesystem::path &destination, bool overwrite,
                        std::error_code &ec) {
    ec.clear();
#ifdef _WIN32
    if (MoveFileExW(staged.c_str(), destination.c_str(), overwrite ? MOVEFILE_REPLACE_EXISTING : 0)) return true;
    ec = std::error_code(static_cast<int>(GetLastError()), std::system_category());
#else
    if (overwrite) {
        std::filesystem::rename(staged, destination, ec);
    } else {
#ifdef SYS_renameat2
        // RENAME_NOREPLACE also works on filesystems that do not support hard links.
        constexpr unsigned noReplace = 1;
        if (::syscall(SYS_renameat2, AT_FDCWD, staged.c_str(), AT_FDCWD, destination.c_str(), noReplace) == 0)
            return true;
        if (errno != ENOSYS && errno != EINVAL && errno != EOPNOTSUPP) {
            ec = std::error_code(errno, std::generic_category());
            return false;
        }
#endif
        // link(2) publishes the complete file only if the destination does not exist.
        std::filesystem::create_hard_link(staged, destination, ec);
    }
#endif
    return !ec;
}

}  // namespace echolrc::detail
