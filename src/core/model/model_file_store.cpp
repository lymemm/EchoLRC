// EchoLRC v0.6.6 Phase 3 — 本地 ModelFileStore / ObjectStore 实现。
#include "echolrc/model/model_file_store.h"

#include "echolrc/model/sha256.h"
#include "core/file_transaction.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <system_error>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <fcntl.h>
#include <io.h>
#include <sys/stat.h>
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace echolrc {
namespace {

namespace fs = std::filesystem;
constexpr std::size_t kIoBlock = 8 * 1024 * 1024;

bool validOperationId(const std::string &id) {
    if (id.empty() || id.size() > 64) return false;
    for (unsigned char c : id) {
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_')) return false;
    }
    return true;
}

std::string lowerSha(std::string sha) {
    for (char &c : sha) if (c >= 'A' && c <= 'F') c = static_cast<char>(c - 'A' + 'a');
    return sha;
}

bool isUnderPrefix(const fs::path &path, const fs::path &root, const std::string &prefix) {
    std::error_code ec;
    fs::path expected = fs::weakly_canonical(root / fs::u8path(prefix), ec);
    fs::path actual = fs::weakly_canonical(path, ec);
    if (ec) return false;
    std::string e = expected.lexically_normal().generic_u8string();
    std::string a = actual.lexically_normal().generic_u8string();
    if (e.empty() || a.size() < e.size() || a.compare(0, e.size(), e) != 0) return false;
    return a.size() == e.size() || a[e.size()] == '/';
}

bool syncFile(const fs::path &path) {
#ifdef _WIN32
    int fd = _wopen(path.c_str(), _O_RDWR | _O_BINARY);
    if (fd < 0) fd = _wopen(path.c_str(), _O_RDONLY | _O_BINARY);
    if (fd < 0) return false;
    const bool ok = _commit(fd) == 0;
    _close(fd);
    return ok;
#else
    const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    const bool ok = ::fsync(fd) == 0;
    ::close(fd);
    return ok;
#endif
}

Result<void> ensureDir(const fs::path &path) {
    std::error_code ec;
    fs::create_directories(path, ec);
    if (ec) return Result<void>::failure(ModelErrorCode::FileOperationFailed, "cannot create directory " + path.u8string() + ": " + ec.message());
    return Result<void>::success();
}

Result<std::string> resolveRelativeSafe(const fs::path &root, const std::string &relative, bool requireNonEmpty = true) {
    if (relative.empty()) {
        if (requireNonEmpty) return Result<std::string>::failure(ModelErrorCode::InvalidMetadata, "relative path is empty");
        return Result<std::string>::success(root.u8string());
    }
    const fs::path rel = fs::u8path(relative);
    if (rel.is_absolute() || rel.has_root_directory() || rel.has_root_name()) return Result<std::string>::failure(ModelErrorCode::InvalidMetadata, "absolute path is not allowed: " + relative);
    for (const auto &part : rel) {
        if (part == ".." || part == ".") return Result<std::string>::failure(ModelErrorCode::InvalidMetadata, "path traversal is not allowed: " + relative);
    }
    const fs::path full = root / rel;
    return Result<std::string>::success(full.u8string());
}

Result<void> hashAndSizeFile(const fs::path &path, const std::string &what, std::string *shaOut, uint64_t *sizeOut) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return Result<void>::failure(ModelErrorCode::FileNotFound, what + " not found: " + path.u8string());
    Sha256 hasher;
    std::vector<char> buffer(kIoBlock);
    uint64_t size = 0;
    for (;;) {
        in.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        const std::streamsize got = in.gcount();
        if (got > 0) { hasher.update(buffer.data(), static_cast<std::size_t>(got)); size += static_cast<uint64_t>(got); }
        if (in.eof()) break;
        if (!in) return Result<void>::failure(ModelErrorCode::FileOperationFailed, "read failed for " + what + ": " + path.u8string());
    }
    *shaOut = hasher.finalHex();
    *sizeOut = size;
    return Result<void>::success();
}

#ifdef _WIN32
// v0.6.6 Phase 3 fix2：Windows 目录组件句柄保护。
// Windows 没有 openat；改用 FILE_FLAG_OPEN_REPARSE_POINT 打开目录并验证句柄属性，
// 且使用不含 FILE_SHARE_DELETE 的共享模式，使该目录在 guard 生命周期内不能被 rename/delete/replace。
// 这消除了“检查 reparse point 后路径被替换再执行路径操作”的目录替换竞态；句柄在操作结束才释放。
// 文件层仍用 O_EXCL/CREATE_NEW 独占创建与 no-replace + MOVEFILE_WRITE_THROUGH 发布，绝不覆盖已有/symlink 目标。
bool windowsIsReparsePoint(const fs::path &path) {
    const DWORD attr = GetFileAttributesW(path.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
}

struct WindowsDirChain {
    std::vector<HANDLE> handles;
    ~WindowsDirChain() {
        for (HANDLE h : handles) if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    }
};

// 打开目录并检查 reparse point；打开后保持句柄不共享 DELETE，阻止目录被重命名/替换/删除。
Result<HANDLE> openWindowsDirHandle(const fs::path &path) {
    HANDLE h = CreateFileW(path.c_str(), FILE_LIST_DIRECTORY | SYNCHRONIZE | FILE_READ_ATTRIBUTES,
                           FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                           FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        return Result<HANDLE>::failure(ModelErrorCode::FileOperationFailed,
                                       "cannot open Windows directory safely " + path.u8string() + " (winerror " + std::to_string(GetLastError()) + ")");
    }
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(h, &info)) {
        const DWORD err = GetLastError();
        CloseHandle(h);
        return Result<HANDLE>::failure(ModelErrorCode::FileOperationFailed,
                                       "cannot inspect Windows directory handle " + path.u8string() + " (winerror " + std::to_string(err) + ")");
    }
    if ((info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0 || (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0) {
        CloseHandle(h);
        return Result<HANDLE>::failure(ModelErrorCode::FileOperationFailed,
                                       "unsafe Windows directory component (reparse point/symlink or not directory): " + path.u8string());
    }
    return Result<HANDLE>::success(h);
}

Result<std::shared_ptr<WindowsDirChain>> ensureWindowsSafeDirChain(const fs::path &root, const std::vector<std::wstring> &components) {
    std::error_code ec;
    fs::create_directories(root, ec);
    if (ec) return Result<std::shared_ptr<WindowsDirChain>>::failure(ModelErrorCode::FileOperationFailed, "cannot create Windows models root: " + ec.message());
    auto chain = std::make_shared<WindowsDirChain>();
    auto rootHandle = openWindowsDirHandle(root);
    if (!rootHandle.ok) return Result<std::shared_ptr<WindowsDirChain>>::failure(rootHandle.error.code, rootHandle.error.message);
    chain->handles.push_back(rootHandle.value);
    fs::path current = root;
    for (const std::wstring &component : components) {
        current /= component;
        const DWORD attr = GetFileAttributesW(current.c_str());
        if (attr == INVALID_FILE_ATTRIBUTES) {
            if (!CreateDirectoryW(current.c_str(), nullptr)) {
                const DWORD err = GetLastError();
                if (err != ERROR_ALREADY_EXISTS) {
                    return Result<std::shared_ptr<WindowsDirChain>>::failure(ModelErrorCode::FileOperationFailed,
                                                                              "cannot create safe Windows directory " + current.u8string() + " (winerror " + std::to_string(err) + ")");
                }
            }
        }
        auto dirHandle = openWindowsDirHandle(current);
        if (!dirHandle.ok) return Result<std::shared_ptr<WindowsDirChain>>::failure(dirHandle.error.code, dirHandle.error.message);
        chain->handles.push_back(dirHandle.value);
    }
    return Result<std::shared_ptr<WindowsDirChain>>::success(std::move(chain));
}

// Windows 的持久化策略：文件内容用 FlushFileBuffers/_commit；no-replace 发布/隔离/恢复用 MoveFileExW + MOVEFILE_WRITE_THROUGH。
// Windows 不提供 POSIX 目录 fsync 的等价 API；这里不假装完成了目录 fsync，也不忽略某个同步失败返回值：
// 目录句柄 guard 阻止目录替换，移动语义由 MOVEFILE_WRITE_THROUGH 提供写穿保证；删除 (DeleteFileW) 无法强制目录元数据落盘。
bool publishNoReplaceWindows(const fs::path &source, const fs::path &destination, std::error_code *ec) {
    if (MoveFileExW(source.c_str(), destination.c_str(), MOVEFILE_WRITE_THROUGH)) return true;
    if (ec) *ec = std::error_code(static_cast<int>(GetLastError()), std::system_category());
    return false;
}

// v0.6.6 Phase 3 fix3：Windows 文件级句柄驱动校验。
// 打开文件后全程持有同一个 HANDLE（FILE_FLAG_OPEN_REPARSE_POINT），拒绝 reparse/symlink/目录，
// 用文件句柄读取 SHA-256；发布/隔离/恢复使用“句柄限定最终 rename”并校验文件身份，
// 最后只按已校验句柄关闭/删除路径，不把“先检查路径再按路径打开”的结果当权威。
struct WindowsVerifiedFile {
    HANDLE handle = INVALID_HANDLE_VALUE;
    std::string sha256;
    uint64_t size = 0;
    DWORD volumeSerial = 0;
    DWORD fileIndexHigh = 0;
    DWORD fileIndexLow = 0;
    ~WindowsVerifiedFile() {
        if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle);
    }
    WindowsVerifiedFile() = default;
    WindowsVerifiedFile(const WindowsVerifiedFile &) = delete;
    WindowsVerifiedFile &operator=(const WindowsVerifiedFile &) = delete;
    WindowsVerifiedFile(WindowsVerifiedFile &&other) noexcept : handle(other.handle), sha256(std::move(other.sha256)), size(other.size),
        volumeSerial(other.volumeSerial), fileIndexHigh(other.fileIndexHigh), fileIndexLow(other.fileIndexLow) { other.handle = INVALID_HANDLE_VALUE; }
    WindowsVerifiedFile &operator=(WindowsVerifiedFile &&other) noexcept {
        if (this != &other) {
            if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle);
            handle = other.handle; other.handle = INVALID_HANDLE_VALUE;
            sha256 = std::move(other.sha256); size = other.size; volumeSerial = other.volumeSerial;
            fileIndexHigh = other.fileIndexHigh; fileIndexLow = other.fileIndexLow;
        }
        return *this;
    }
};

std::string windowsWinError(DWORD code);

// 通过已校验句柄删除（FileDispositionInfo），不按可能被替换的路径删除。
Result<void> deleteWindowsFileByHandle(HANDLE handle, const std::string &what) {
    FILE_DISPOSITION_INFO info{};
    info.DeleteFile = TRUE;
    if (!SetFileInformationByHandle(handle, FileDispositionInfo, &info, sizeof(info))) {
        return Result<void>::failure(ModelErrorCode::FileOperationFailed, what + ": " + windowsWinError(GetLastError()));
    }
    return Result<void>::success();
}

bool sameFileIdentity(HANDLE a, HANDLE b) {
    BY_HANDLE_FILE_INFORMATION ia{}, ib{};
    if (!GetFileInformationByHandle(a, &ia) || !GetFileInformationByHandle(b, &ib)) return false;
    return ia.dwVolumeSerialNumber == ib.dwVolumeSerialNumber && ia.nFileIndexHigh == ib.nFileIndexHigh && ia.nFileIndexLow == ib.nFileIndexLow;
}

std::string windowsWinError(DWORD code) {
    char *buffer = nullptr;
    const DWORD len = FormatMessageA(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                                     nullptr, code, 0, reinterpret_cast<char *>(&buffer), 0, nullptr);
    std::string msg = len && buffer ? std::string(buffer, len) : std::string();
    if (buffer) LocalFree(buffer);
    while (!msg.empty() && (msg.back() == '\n' || msg.back() == '\r' || msg.back() == ' ')) msg.pop_back();
    return msg + " (winerror " + std::to_string(code) + ")";
}

Result<WindowsVerifiedFile> openAndHashWindowsFile(const fs::path &path, const std::string &what, bool readAccess = true, bool deleteAccess = false) {
    const DWORD desiredAccess = (readAccess ? (GENERIC_READ | FILE_READ_ATTRIBUTES) : FILE_READ_ATTRIBUTES) | (deleteAccess ? DELETE : 0u);
    HANDLE h = CreateFileW(path.c_str(), desiredAccess,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                           FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        const DWORD err = GetLastError();
        if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND) {
            return Result<WindowsVerifiedFile>::failure(ModelErrorCode::FileNotFound, what + " not found: " + path.u8string());
        }
        return Result<WindowsVerifiedFile>::failure(ModelErrorCode::FileOperationFailed, "cannot open " + what + " handle safely: " + path.u8string() + " " + windowsWinError(err));
    }
    WindowsVerifiedFile result;
    result.handle = h;
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(h, &info) || (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0 ||
        (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0 || (info.dwFileAttributes & FILE_ATTRIBUTE_DEVICE) != 0) {
        CloseHandle(h); result.handle = INVALID_HANDLE_VALUE;
        return Result<WindowsVerifiedFile>::failure(ModelErrorCode::FileOperationFailed, what + " must be a regular file and not a symlink/reparse point: " + path.u8string());
    }
    LARGE_INTEGER sizeValue{};
    if (!GetFileSizeEx(h, &sizeValue) || sizeValue.QuadPart < 0) {
        CloseHandle(h); result.handle = INVALID_HANDLE_VALUE;
        return Result<WindowsVerifiedFile>::failure(ModelErrorCode::FileOperationFailed, "cannot determine " + what + " size from handle: " + path.u8string());
    }
    result.size = static_cast<uint64_t>(sizeValue.QuadPart);
    result.volumeSerial = info.dwVolumeSerialNumber;
    result.fileIndexHigh = info.nFileIndexHigh;
    result.fileIndexLow = info.nFileIndexLow;
    if (readAccess) {
        Sha256 hasher;
        std::vector<char> buffer(kIoBlock);
        LARGE_INTEGER zero{}; zero.QuadPart = 0;
        if (!SetFilePointerEx(h, zero, nullptr, FILE_BEGIN)) {
            CloseHandle(h); result.handle = INVALID_HANDLE_VALUE;
            return Result<WindowsVerifiedFile>::failure(ModelErrorCode::FileOperationFailed, "cannot rewind " + what + " handle: " + path.u8string() + " " + windowsWinError(GetLastError()));
        }
        for (;;) {
            DWORD got = 0;
            if (!ReadFile(h, buffer.data(), static_cast<DWORD>(buffer.size()), &got, nullptr)) {
                const DWORD err = GetLastError();
                CloseHandle(h); result.handle = INVALID_HANDLE_VALUE;
                return Result<WindowsVerifiedFile>::failure(ModelErrorCode::FileOperationFailed, "cannot read " + what + " from handle: " + path.u8string() + " " + windowsWinError(err));
            }
            if (got == 0) break;
            hasher.update(buffer.data(), static_cast<std::size_t>(got));
        }
        result.sha256 = hasher.finalHex();
    }
    return Result<WindowsVerifiedFile>::success(std::move(result));
}

// 把已经通过句柄验证的文件按名字发布到目标；要求目标不存在，绝不覆盖。
// 返回前重新用目标路径打开并核对文件身份等于刚验证的句柄，防止目标在发布窗口被并发替换。
Result<std::string> hashWindowsHandle(HANDLE h, const std::string &what) {
    LARGE_INTEGER zero{}; zero.QuadPart = 0;
    if (!SetFilePointerEx(h, zero, nullptr, FILE_BEGIN)) {
        return Result<std::string>::failure(ModelErrorCode::FileOperationFailed, "cannot rewind " + what + " handle: " + windowsWinError(GetLastError()));
    }
    Sha256 hasher;
    std::vector<char> buffer(kIoBlock);
    for (;;) {
        DWORD got = 0;
        if (!ReadFile(h, buffer.data(), static_cast<DWORD>(buffer.size()), &got, nullptr)) {
            return Result<std::string>::failure(ModelErrorCode::FileOperationFailed, "cannot re-read " + what + " handle: " + windowsWinError(GetLastError()));
        }
        if (got == 0) break;
        hasher.update(buffer.data(), static_cast<std::size_t>(got));
    }
    return Result<std::string>::success(hasher.finalHex());
}

Result<void> publishVerifiedHandleWindows(WindowsVerifiedFile &verified, const fs::path &source,
                                          const fs::path &destination, std::error_code *ec) {
    if (!MoveFileExW(source.c_str(), destination.c_str(), MOVEFILE_WRITE_THROUGH)) {
        const DWORD err = GetLastError();
        if (ec) *ec = std::error_code(static_cast<int>(err), std::system_category());
        return Result<void>::failure(err == ERROR_ALREADY_EXISTS || err == ERROR_FILE_EXISTS ? ModelErrorCode::AlreadyExists : ModelErrorCode::FileOperationFailed,
                                     "handle-verified publish failed (no-replace): " + windowsWinError(err));
    }
    // 用于身份核对的目标 HANDLE 只请求读取属性权限。
    Result<WindowsVerifiedFile> published = openAndHashWindowsFile(destination, "published file", false);
    if (!published.ok || !sameFileIdentity(verified.handle, published.value.handle)) {
        const std::string message = "published destination identity differs from verified source handle: " + destination.u8string();
        (void)MoveFileExW(destination.c_str(), source.c_str(), MOVEFILE_WRITE_THROUGH);
        return Result<void>::failure(ModelErrorCode::FileOperationFailed, message);
    }
    // 发布后再次从已验证文件句柄读取完整 SHA-256：即使同一文件对象在发布窗口被原地改写内容（inode/文件索引不变），也会被拒绝。
    Result<std::string> rehashed = hashWindowsHandle(verified.handle, "published verified source");
    if (!rehashed.ok || rehashed.value != verified.sha256) {
        (void)MoveFileExW(destination.c_str(), source.c_str(), MOVEFILE_WRITE_THROUGH);
        return Result<void>::failure(ModelErrorCode::HashMismatch,
                                     rehashed.ok ? "published handle content hash changed after verification (staging tampered in place)" : rehashed.error.message);
    }
    // 文件内容持久化：FlushFileBuffers 需要可写句柄；用带 GENERIC_WRITE 的同身份句柄刷新已验证对象，失败则尝试回滚发布。
    HANDLE flushHandle = CreateFileW(destination.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                     nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (flushHandle == INVALID_HANDLE_VALUE) {
        const DWORD err = GetLastError();
        (void)MoveFileExW(destination.c_str(), source.c_str(), MOVEFILE_WRITE_THROUGH);
        return Result<void>::failure(ModelErrorCode::FileOperationFailed, "cannot open published handle for flush: " + windowsWinError(err));
    }
    if (!sameFileIdentity(verified.handle, flushHandle)) {
        CloseHandle(flushHandle);
        (void)MoveFileExW(destination.c_str(), source.c_str(), MOVEFILE_WRITE_THROUGH);
        return Result<void>::failure(ModelErrorCode::FileOperationFailed, "flush handle identity differs from verified source handle: " + destination.u8string());
    }
    const BOOL flushed = FlushFileBuffers(flushHandle);
    const DWORD flushErr = flushed ? 0 : GetLastError();
    CloseHandle(flushHandle);
    if (!flushed) {
        (void)MoveFileExW(destination.c_str(), source.c_str(), MOVEFILE_WRITE_THROUGH);
        return Result<void>::failure(ModelErrorCode::FileOperationFailed, "FlushFileBuffers(published handle) failed: " + windowsWinError(flushErr));
    }
    return Result<void>::success();
}
#endif

bool pathIsRegularNonSymlink(const fs::path &path, uint64_t *sizeOut = nullptr) {
    std::error_code ec;
    const fs::file_status st = fs::symlink_status(path, ec);
    if (ec || !fs::is_regular_file(st)) return false;
    if (sizeOut) *sizeOut = static_cast<uint64_t>(fs::file_size(path, ec));
    return !ec;
}

}  // namespace

namespace {

std::mutex &storeLockRegistryMutex() {
    static std::mutex m;
    return m;
}
std::map<std::string, std::weak_ptr<std::recursive_mutex>> &storeLockRegistry() {
    static std::map<std::string, std::weak_ptr<std::recursive_mutex>> registry;
    return registry;
}

std::string storeLockKey(const fs::path &root) {
    std::error_code ec;
    fs::path canonical = fs::weakly_canonical(fs::absolute(root, ec), ec);
    std::string key = (ec ? (fs::absolute(root, ec) / "..").lexically_normal() : canonical).generic_u8string();
#ifdef _WIN32
    for (char &c : key) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
#endif
    return key;
}

class LocalStoreTransaction final : public IModelFileStoreTransaction {
public:
    LocalStoreTransaction(std::shared_ptr<std::recursive_mutex> m, fs::path root, const ModelFileStoreLockObserver *observer = nullptr)
        : mutex_(std::move(m)), lock_(std::make_unique<std::unique_lock<std::recursive_mutex>>(*mutex_)), path_(root / ".locks" / "store.lock") {
        auto notify = [&](const std::string &event) { if (observer && *observer) (*observer)(event); };
        // v0.6.6 Phase 3 fix2：.locks 目录与 store.lock 本身也不能通过 symlink/reparse 绕过协调。
#ifdef _WIN32
        auto chain = ensureWindowsSafeDirChain(root, {L".locks"});
        if (!chain.ok) { error_ = "cannot securely open .locks directory: " + chain.error.message; return; }
        dirChain_ = std::move(chain.value);  // 持有 .locks 目录句柄（不共享 DELETE），阻止其被替换
        constexpr int kMaxAttempts = 3000;
        for (int attempt = 0; attempt < kMaxAttempts; ++attempt) {
            handle_ = CreateFileW(path_.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS,
                                  FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
            if (handle_ != INVALID_HANDLE_VALUE) break;
            const DWORD err = GetLastError();
            // 只有“另一个进程正持有独占句柄”才等待；EACCES/路径是目录等应立刻失败，避免把错误路径当成锁竞争。
            if (err != ERROR_SHARING_VIOLATION) break;
            notify("lock:contention");
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        if (handle_ == INVALID_HANDLE_VALUE) {
            error_ = "cannot acquire cross-process store lock " + path_.u8string() + " (winerror " + std::to_string(GetLastError()) + ")";
            return;
        }
        BY_HANDLE_FILE_INFORMATION info{};
        if (!GetFileInformationByHandle(handle_, &info) ||
            (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0 ||
            (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
            CloseHandle(handle_);
            handle_ = INVALID_HANDLE_VALUE;
            error_ = "unsafe cross-process store lock file (symlink/reparse point or directory rejected): " + path_.u8string();
            return;
        }
        notify("lock:acquired");
#else
        const int rootFd = ::open(root.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        if (rootFd < 0) { error_ = "cannot open models root for store lock: " + std::string(std::strerror(errno)); return; }
        if (::mkdirat(rootFd, ".locks", 0700) != 0 && errno != EEXIST) {
            const int e = errno; ::close(rootFd);
            error_ = "cannot create models root .locks directory: " + std::string(std::strerror(e));
            return;
        }
        const int lockDirFd = ::openat(rootFd, ".locks", O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        const int lockDirErrno = errno;
        ::close(rootFd);
        if (lockDirFd < 0) {
            error_ = "unsafe .locks directory (symlink or not directory rejected): " + std::string(std::strerror(lockDirErrno));
            return;
        }
        fd_ = ::openat(lockDirFd, "store.lock", O_CREAT | O_RDWR | O_NOFOLLOW | O_CLOEXEC, 0600);
        const int lockFileErrno = errno;
        struct stat lockStat{};
        const bool lockRegular = fd_ >= 0 && ::fstat(fd_, &lockStat) == 0 && S_ISREG(lockStat.st_mode);
        ::close(lockDirFd);
        if (fd_ < 0) {
            error_ = "cannot open cross-process store lock safely (symlink rejected): " + path_.u8string() + ": " + std::string(std::strerror(lockFileErrno));
            return;
        }
        if (!lockRegular) {
            ::close(fd_); fd_ = -1;
            error_ = "unsafe cross-process store lock file (not a regular file): " + path_.u8string();
            return;
        }
        constexpr int kMaxAttempts = 3000;
        bool locked = false;
        for (int attempt = 0; attempt < kMaxAttempts; ++attempt) {
            if (::flock(fd_, LOCK_EX | LOCK_NB) == 0) { locked = true; break; }
            if (errno != EWOULDBLOCK && errno != EAGAIN && errno != EINTR) break;
            notify("lock:contention");
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        if (!locked) error_ = "cannot acquire cross-process store lock " + path_.u8string() + ": " + std::strerror(errno);
        if (locked) notify("lock:acquired");
#endif
    }
    ~LocalStoreTransaction() override {
#ifdef _WIN32
        if (handle_ != INVALID_HANDLE_VALUE) { CloseHandle(handle_); handle_ = INVALID_HANDLE_VALUE; }
#else
        if (fd_ >= 0) { ::flock(fd_, LOCK_UN); ::close(fd_); fd_ = -1; }
#endif
        if (lock_) lock_->unlock();
        // dirChain_ 在析构函数体之后释放；此时锁仍已释放（若先释放会开放替换窗口），顺序安全。
    }
    bool ok() const { return error_.empty(); }
    const std::string &error() const { return error_; }

private:
    std::shared_ptr<std::recursive_mutex> mutex_;
    std::unique_ptr<std::unique_lock<std::recursive_mutex>> lock_;
    fs::path path_;
    std::string error_;
#ifdef _WIN32
    std::shared_ptr<WindowsDirChain> dirChain_;
    HANDLE handle_ = INVALID_HANDLE_VALUE;
#else
    int fd_ = -1;
#endif
};

}  // namespace

Result<std::unique_ptr<IModelFileStoreTransaction>> LocalModelFileStore::beginExclusiveTransactionImpl(const ModelFileStoreLockObserver *observer) {
    const fs::path root = fs::u8path(modelsRoot_);
    std::error_code ec;
    // 只创建受信任的 models root 本身；.locks 及 store.lock 由 LocalStoreTransaction 通过防 symlink 的方式创建/打开。
    fs::create_directories(root, ec);
    if (ec) return Result<std::unique_ptr<IModelFileStoreTransaction>>::failure(ModelErrorCode::FileOperationFailed, "cannot create models root: " + ec.message());
    const std::string key = storeLockKey(root);
    std::shared_ptr<std::recursive_mutex> rootMutex;
    {
        std::lock_guard<std::mutex> guard(storeLockRegistryMutex());
        auto &slot = storeLockRegistry()[key];
        rootMutex = slot.lock();
        if (!rootMutex) { rootMutex = std::make_shared<std::recursive_mutex>(); slot = rootMutex; }
    }
    // 同进程、同 root 的另一个线程持锁时也属于真实锁竞争；try_lock 探测后按正常路径阻塞等待。
    if (observer && *observer) {
        if (rootMutex->try_lock()) {
            rootMutex->unlock();
        } else {
            (*observer)("lock:contention");
        }
    }
    auto tx = std::make_unique<LocalStoreTransaction>(rootMutex, root, observer);
    if (!tx->ok()) return Result<std::unique_ptr<IModelFileStoreTransaction>>::failure(ModelErrorCode::DatabaseError, tx->error());
    return Result<std::unique_ptr<IModelFileStoreTransaction>>::success(std::move(tx));
}

Result<std::unique_ptr<IModelFileStoreTransaction>> LocalModelFileStore::beginExclusiveTransaction() {
    return beginExclusiveTransactionImpl(nullptr);
}

Result<std::unique_ptr<IModelFileStoreTransaction>> LocalModelFileStore::beginExclusiveTransaction(const ModelFileStoreTransactionObserver &observer) {
    return beginExclusiveTransactionImpl(&observer.onEvent);
}

#ifndef _WIN32
// v0.6.6 Phase 3 fix1：POSIX 安全文件系统原语。
// 所有 staging/objects/quarantine 路径通过根目录 fd + openat(..., O_NOFOLLOW|O_DIRECTORY) 逐级打开；
// 文件用 openat(O_NOFOLLOW) / O_CREAT|O_EXCL 创建，对象发布用 linkat+unlinkat 的 no-replace 语义，
// 从根源上避免“先 symlink_status 再 path 打开”的 TOCTOU 与目录/目标符号链接跟随。
namespace {

struct PosixFd {
    int fd = -1;
    PosixFd() = default;
    explicit PosixFd(int f) : fd(f) {}
    ~PosixFd() { if (fd >= 0) ::close(fd); }
    PosixFd(const PosixFd &) = delete;
    PosixFd &operator=(const PosixFd &) = delete;
    PosixFd(PosixFd &&other) noexcept : fd(other.fd) { other.fd = -1; }
    PosixFd &operator=(PosixFd &&other) noexcept {
        if (this != &other) { if (fd >= 0) ::close(fd); fd = other.fd; other.fd = -1; }
        return *this;
    }
    bool ok() const { return fd >= 0; }
};

class PosixSecureStore {
public:
    explicit PosixSecureStore(const std::string &root) : root_(fs::u8path(root)) {}

    Result<StagedModelFile> stageFile(const std::string &operationId, const std::string &sourcePath,
                                      const ModelFileStoreFaults &faults) {
        if (!validOperationId(operationId)) return Result<StagedModelFile>::failure(ModelErrorCode::InvalidMetadata, "operationId must be 1..64 chars of [A-Za-z0-9_-]");
        auto root = openRoot(true);
        if (!root.ok) return Result<StagedModelFile>::failure(root.error.code, root.error.message);
        auto staging = childDir(root.value.fd, "staging", true);
        if (!staging.ok) return Result<StagedModelFile>::failure(staging.error.code, staging.error.message);
        const std::string name = "import-" + operationId + ".part";
        // 删除旧 staging 名字（unlinkat 删除的是名字本身，不会跟随 symlink；如果是目录则报错，不递归）。
        if (::unlinkat(staging.value.fd, name.c_str(), 0) != 0 && errno != ENOENT) {
            return Result<StagedModelFile>::failure(ModelErrorCode::FileOperationFailed,
                                                   "cannot clear stale staging entry safely: " + std::string(std::strerror(errno)));
        }
        const fs::path source = fs::u8path(sourcePath);
        PosixFd sourceFd(::open(source.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC));
        if (!sourceFd.ok()) {
            return Result<StagedModelFile>::failure(ModelErrorCode::FileOperationFailed,
                                                   "source must be an existing regular file and not a symlink: " + sourcePath + " (" + std::strerror(errno) + ")");
        }
        struct stat sourceStat{};
        if (::fstat(sourceFd.fd, &sourceStat) != 0 || !S_ISREG(sourceStat.st_mode)) {
            return Result<StagedModelFile>::failure(ModelErrorCode::FileOperationFailed, "source is not a regular file: " + sourcePath);
        }
        const uint64_t sourceSize = sourceStat.st_size > 0 ? static_cast<uint64_t>(sourceStat.st_size) : 0;
        if (faults.checkpoint) faults.checkpoint("stage:before-write");
        // O_EXCL|O_NOFOLLOW：staging 目标已存在（含恶意符号链接）时失败，绝不跟随/截断外部文件。
        PosixFd targetFd(::openat(staging.value.fd, name.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600));
        if (!targetFd.ok()) {
            return Result<StagedModelFile>::failure(ModelErrorCode::FileOperationFailed,
                                                   "cannot create exclusive staging file (existing target/symlink rejected): " + std::string(std::strerror(errno)));
        }
        Sha256 hasher;
        std::vector<char> buffer(kIoBlock);
        uint64_t written = 0;
        auto failWrite = [&](const std::string &what) {
            ::unlinkat(staging.value.fd, name.c_str(), 0);
            return Result<StagedModelFile>::failure(ModelErrorCode::FileOperationFailed, what);
        };
        for (;;) {
            const ssize_t got = ::read(sourceFd.fd, buffer.data(), buffer.size());
            if (got < 0) {
                if (errno == EINTR) continue;
                return failWrite("read failed for source model: " + std::string(std::strerror(errno)));
            }
            if (got == 0) break;
            hasher.update(buffer.data(), static_cast<std::size_t>(got));
            std::size_t offset = 0;
            while (offset < static_cast<std::size_t>(got)) {
                const ssize_t put = ::write(targetFd.fd, buffer.data() + offset, static_cast<std::size_t>(got) - offset);
                if (put < 0) {
                    if (errno == EINTR) continue;
                    return failWrite("write failed for staging file: " + std::string(std::strerror(errno)));
                }
                offset += static_cast<std::size_t>(put);
            }
            written += static_cast<uint64_t>(got);
        }
        if (written != sourceSize) return failWrite("copied size differs from source size");
        if (faults.checkpoint) faults.checkpoint("stage:after-write");
        if (::fsync(targetFd.fd) != 0) return failWrite("fsync failed for staging file: " + std::string(std::strerror(errno)));
        auto syncedDir = syncDir(staging.value.fd, "staging");
        if (!syncedDir.ok) return failWrite(syncedDir.error.message);
        targetFd = PosixFd();
        sourceFd = PosixFd();
        if (faults.checkpoint) faults.checkpoint("stage:after-fsync");
        StagedModelFile result;
        result.relativePath = "staging/" + name;
        result.sha256 = hasher.finalHex();
        result.sizeBytes = written;
        return Result<StagedModelFile>::success(std::move(result));
    }

    Result<void> discardStaged(const StagedModelFile &staged) {
        const std::string name = stagingName(staged.relativePath);
        if (name.empty()) return Result<void>::failure(ModelErrorCode::InvalidMetadata, "staged path is not under staging/: " + staged.relativePath);
        auto root = openRoot(false);
        if (!root.ok) return Result<void>::failure(root.error.code, root.error.message);
        bool missing = false;
        auto staging = childDir(root.value.fd, "staging", false, &missing);
        if (!staging.ok) return Result<void>::failure(staging.error.code, staging.error.message);
        if (missing) return Result<void>::success();
        if (::unlinkat(staging.value.fd, name.c_str(), 0) != 0 && errno != ENOENT) {
            return Result<void>::failure(ModelErrorCode::FileOperationFailed, "cannot discard staging entry: " + std::string(std::strerror(errno)));
        }
        return syncDir(staging.value.fd, "staging");
    }

    Result<bool> objectExists(const std::string &sha256, uint64_t sizeBytes) {
        if (!isValidSha256(sha256)) return Result<bool>::failure(ModelErrorCode::InvalidMetadata, "invalid object sha256");
        const std::string sha = lowerSha(sha256);
        bool missing = false;
        auto bucket = openBucket(sha, false, &missing);
        if (!bucket.ok) return Result<bool>::failure(bucket.error.code, bucket.error.message);
        if (missing) return Result<bool>::success(false);
        PosixFd file(::openat(bucket.value.fd, sha.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC));
        if (!file.ok()) {
            if (errno == ENOENT) return Result<bool>::success(false);
            return Result<bool>::failure(ModelErrorCode::FileOperationFailed, "object is not a safe regular file: " + std::string(std::strerror(errno)));
        }
        struct stat st{};
        if (::fstat(file.fd, &st) != 0 || !S_ISREG(st.st_mode)) return Result<bool>::failure(ModelErrorCode::FileOperationFailed, "object is not a regular file");
        if (static_cast<uint64_t>(st.st_size) != sizeBytes) return Result<bool>::failure(ModelErrorCode::SizeMismatch, "object size mismatch");
        std::string actualSha; uint64_t actualSize = 0;
        auto hashed = hashFd(file.fd, &actualSha, &actualSize);
        if (!hashed.ok) return Result<bool>::failure(hashed.error.code, hashed.error.message);
        if (actualSha != sha) return Result<bool>::failure(ModelErrorCode::HashMismatch, "object sha256 mismatch for " + sha);
        return Result<bool>::success(true);
    }

    Result<void> commitStaged(const StagedModelFile &staged, const ModelFileStoreFaults &faults) {
        if (!isValidSha256(staged.sha256)) return Result<void>::failure(ModelErrorCode::InvalidMetadata, "invalid staged sha256");
        const std::string stagingFile = stagingName(staged.relativePath);
        if (stagingFile.empty()) return Result<void>::failure(ModelErrorCode::InvalidMetadata, "staged path is not under staging/: " + staged.relativePath);
        const std::string sha = lowerSha(staged.sha256);
        auto root = openRoot(true);
        if (!root.ok) return Result<void>::failure(root.error.code, root.error.message);
        auto staging = childDir(root.value.fd, "staging", false);
        if (!staging.ok) return Result<void>::failure(staging.error.code, staging.error.message);
        PosixFd stagedFd(::openat(staging.value.fd, stagingFile.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC));
        if (!stagedFd.ok()) return Result<void>::failure(ModelErrorCode::FileNotFound, "staged file missing or symlink rejected: " + std::string(std::strerror(errno)));
        struct stat st{};
        if (::fstat(stagedFd.fd, &st) != 0 || !S_ISREG(st.st_mode)) return Result<void>::failure(ModelErrorCode::FileOperationFailed, "staged entry is not a regular file");
        if (static_cast<uint64_t>(st.st_size) != staged.sizeBytes) return Result<void>::failure(ModelErrorCode::SizeMismatch, "staged file size mismatch");
        std::string actualSha; uint64_t actualSize = 0;
        auto hashed = hashFd(stagedFd.fd, &actualSha, &actualSize);
        if (!hashed.ok) return Result<void>::failure(hashed.error.code, hashed.error.message);
        if (actualSha != sha) return Result<void>::failure(ModelErrorCode::HashMismatch, "staged file sha256 mismatch");
        stagedFd = PosixFd();
        auto bucket = openBucket(sha, true);
        if (!bucket.ok) return Result<void>::failure(bucket.error.code, bucket.error.message);

        PosixFd existing(::openat(bucket.value.fd, sha.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC));
        if (existing.ok()) {
            auto valid = verifyOpenObject(existing.fd, sha, staged.sizeBytes);
            if (!valid.ok) return Result<void>::failure(valid.error.code, "existing object is invalid and is not overwritten: " + valid.error.message);
            if (::unlinkat(staging.value.fd, stagingFile.c_str(), 0) != 0)
                return Result<void>::failure(ModelErrorCode::FileOperationFailed, "cannot remove deduplicated staging file: " + std::string(std::strerror(errno)));
            (void)syncDir(staging.value.fd, "staging");
            return Result<void>::success();
        }
        if (errno != ENOENT) return Result<void>::failure(ModelErrorCode::FileOperationFailed, "object target is unsafe (symlink or permission): " + std::string(std::strerror(errno)));
        if (faults.checkpoint) faults.checkpoint("commit:before-publish");
        // linkat 原子创建目标名字且绝不覆盖已有目标；完成后 unlink staging。无 rename 覆盖窗口。
        if (::linkat(staging.value.fd, stagingFile.c_str(), bucket.value.fd, sha.c_str(), 0) != 0) {
            if (errno == EEXIST) {
                PosixFd raced(::openat(bucket.value.fd, sha.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC));
                if (raced.ok()) {
                    auto valid = verifyOpenObject(raced.fd, sha, staged.sizeBytes);
                    if (valid.ok) {
                        if (::unlinkat(staging.value.fd, stagingFile.c_str(), 0) == 0) return Result<void>::success();
                    }
                }
            }
            return Result<void>::failure(ModelErrorCode::FileOperationFailed, "atomic no-replace object publish failed: " + std::string(std::strerror(errno)));
        }
        if (::unlinkat(staging.value.fd, stagingFile.c_str(), 0) != 0) {
            return Result<void>::failure(ModelErrorCode::FileOperationFailed, "object linked but staging unlink failed: " + std::string(std::strerror(errno)));
        }
        PosixFd objectFd(::openat(bucket.value.fd, sha.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC));
        if (!objectFd.ok()) return Result<void>::failure(ModelErrorCode::FileOperationFailed, "cannot reopen published object safely: " + std::string(std::strerror(errno)));
        if (::fsync(objectFd.fd) != 0) return Result<void>::failure(ModelErrorCode::FileOperationFailed, "fsync published object failed: " + std::string(std::strerror(errno)));
        auto syncBucket = syncDir(bucket.value.fd, "objects/sha256 bucket");
        if (!syncBucket.ok) return Result<void>::failure(syncBucket.error.code, syncBucket.error.message);
        auto syncStaging = syncDir(staging.value.fd, "staging");
        if (!syncStaging.ok) return Result<void>::failure(syncStaging.error.code, syncStaging.error.message);
        if (faults.checkpoint) faults.checkpoint("commit:after-publish");
        return Result<void>::success();
    }

    Result<std::string> quarantineObject(const std::string &sha256, const std::string &operationId,
                                         const ModelFileStoreFaults &faults) {
        if (!isValidSha256(sha256)) return Result<std::string>::failure(ModelErrorCode::InvalidMetadata, "invalid object sha256");
        if (!validOperationId(operationId)) return Result<std::string>::failure(ModelErrorCode::InvalidMetadata, "operationId is invalid for quarantine");
        const std::string sha = lowerSha(sha256);
        auto root = openRoot(true);
        if (!root.ok) return Result<std::string>::failure(root.error.code, root.error.message);
        auto bucket = openBucket(sha, false);
        if (!bucket.ok) return Result<std::string>::failure(bucket.error.code, bucket.error.message);
        PosixFd objectFd(::openat(bucket.value.fd, sha.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC));
        if (!objectFd.ok()) return Result<std::string>::failure(ModelErrorCode::FileNotFound, "object to quarantine not found or symlink rejected");
        struct stat st{};
        if (::fstat(objectFd.fd, &st) != 0 || !S_ISREG(st.st_mode)) return Result<std::string>::failure(ModelErrorCode::FileOperationFailed, "object to quarantine is not a regular file");
        auto quarantine = childDir(root.value.fd, "quarantine", true);
        if (!quarantine.ok) return Result<std::string>::failure(quarantine.error.code, quarantine.error.message);
        const std::string name = operationId + "-" + sha + ".bin";
        struct stat existing{};
        if (::fstatat(quarantine.value.fd, name.c_str(), &existing, AT_SYMLINK_NOFOLLOW) == 0) {
            return Result<std::string>::failure(ModelErrorCode::AlreadyExists, "quarantine target already exists: quarantine/" + name);
        }
        if (errno != ENOENT) return Result<std::string>::failure(ModelErrorCode::FileOperationFailed, "cannot inspect quarantine target: " + std::string(std::strerror(errno)));
        if (faults.checkpoint) faults.checkpoint("quarantine:before-move");
        if (::linkat(bucket.value.fd, sha.c_str(), quarantine.value.fd, name.c_str(), 0) != 0) {
            return Result<std::string>::failure(ModelErrorCode::FileOperationFailed, "quarantine no-replace link failed: " + std::string(std::strerror(errno)));
        }
        if (::unlinkat(bucket.value.fd, sha.c_str(), 0) != 0) {
            ::unlinkat(quarantine.value.fd, name.c_str(), 0);
            return Result<std::string>::failure(ModelErrorCode::FileOperationFailed, "quarantine unlink source failed: " + std::string(std::strerror(errno)));
        }
        auto syncQ = syncDir(quarantine.value.fd, "quarantine");
        if (!syncQ.ok) return Result<std::string>::failure(syncQ.error.code, syncQ.error.message);
        auto syncBucket = syncDir(bucket.value.fd, "objects/sha256 bucket");
        if (!syncBucket.ok) return Result<std::string>::failure(syncBucket.error.code, syncBucket.error.message);
        if (faults.checkpoint) faults.checkpoint("quarantine:after-move");
        return Result<std::string>::success("quarantine/" + name);
    }

    Result<void> restoreQuarantined(const std::string &quarantineRelative, const std::string &sha256,
                                    const ModelFileStoreFaults &faults) {
        if (!isValidSha256(sha256)) return Result<void>::failure(ModelErrorCode::InvalidMetadata, "invalid sha256");
        const std::string qName = quarantineName(quarantineRelative);
        if (qName.empty()) return Result<void>::failure(ModelErrorCode::InvalidMetadata, "quarantine path is not under quarantine/: " + quarantineRelative);
        const std::string sha = lowerSha(sha256);
        auto root = openRoot(false);
        if (!root.ok) return Result<void>::failure(root.error.code, root.error.message);
        auto quarantine = childDir(root.value.fd, "quarantine", false);
        if (!quarantine.ok) return Result<void>::failure(quarantine.error.code, quarantine.error.message);
        PosixFd qFd(::openat(quarantine.value.fd, qName.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC));
        if (!qFd.ok()) return Result<void>::failure(ModelErrorCode::FileNotFound, "quarantined file missing or symlink rejected");
        struct stat st{};
        if (::fstat(qFd.fd, &st) != 0 || !S_ISREG(st.st_mode)) return Result<void>::failure(ModelErrorCode::FileOperationFailed, "quarantined entry is not a regular file");
        std::string qSha; uint64_t qSize = 0;
        auto qHash = hashFd(qFd.fd, &qSha, &qSize);
        if (!qHash.ok) return Result<void>::failure(qHash.error.code, qHash.error.message);
        if (qSha != sha) return Result<void>::failure(ModelErrorCode::HashMismatch, "quarantined file content does not match its object sha256");
        auto bucket = openBucket(sha, true);
        if (!bucket.ok) return Result<void>::failure(bucket.error.code, bucket.error.message);
        PosixFd existing(::openat(bucket.value.fd, sha.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC));
        if (existing.ok()) {
            auto valid = verifyOpenObject(existing.fd, sha, qSize);
            if (!valid.ok) return Result<void>::failure(ModelErrorCode::AlreadyExists, "object destination exists and is not the same valid object");
            if (::unlinkat(quarantine.value.fd, qName.c_str(), 0) != 0)
                return Result<void>::failure(ModelErrorCode::FileOperationFailed, "cannot drop duplicate quarantined file: " + std::string(std::strerror(errno)));
            (void)syncDir(quarantine.value.fd, "quarantine");
            return Result<void>::success();
        }
        if (errno != ENOENT) return Result<void>::failure(ModelErrorCode::FileOperationFailed, "object destination is unsafe: " + std::string(std::strerror(errno)));
        if (faults.checkpoint) faults.checkpoint("restore:before-publish");
        if (::linkat(quarantine.value.fd, qName.c_str(), bucket.value.fd, sha.c_str(), 0) != 0) {
            return Result<void>::failure(ModelErrorCode::FileOperationFailed, "restore quarantine no-replace link failed: " + std::string(std::strerror(errno)));
        }
        if (::unlinkat(quarantine.value.fd, qName.c_str(), 0) != 0) {
            ::unlinkat(bucket.value.fd, sha.c_str(), 0);
            return Result<void>::failure(ModelErrorCode::FileOperationFailed, "restore quarantine unlink failed: " + std::string(std::strerror(errno)));
        }
        auto syncBucket = syncDir(bucket.value.fd, "objects/sha256 bucket");
        if (!syncBucket.ok) return Result<void>::failure(syncBucket.error.code, syncBucket.error.message);
        auto syncQ = syncDir(quarantine.value.fd, "quarantine");
        if (!syncQ.ok) return Result<void>::failure(syncQ.error.code, syncQ.error.message);
        if (faults.checkpoint) faults.checkpoint("restore:after-publish");
        return Result<void>::success();
    }

    Result<void> purgeQuarantine(const std::string &quarantineRelative) {
        const std::string qName = quarantineName(quarantineRelative);
        if (qName.empty()) return Result<void>::failure(ModelErrorCode::InvalidMetadata, "quarantine path is not under quarantine/: " + quarantineRelative);
        auto root = openRoot(false);
        if (!root.ok) return Result<void>::failure(root.error.code, root.error.message);
        auto quarantine = childDir(root.value.fd, "quarantine", false);
        if (!quarantine.ok) return Result<void>::failure(quarantine.error.code, quarantine.error.message);
        // unlinkat 移除名字本身（symlink 只删除链接，不跟随到外部目标）。
        if (::unlinkat(quarantine.value.fd, qName.c_str(), 0) != 0) {
            if (errno == ENOENT) return Result<void>::failure(ModelErrorCode::FileNotFound, "quarantined file not found: " + quarantineRelative);
            return Result<void>::failure(ModelErrorCode::FileOperationFailed, "purge quarantine failed: " + std::string(std::strerror(errno)));
        }
        return syncDir(quarantine.value.fd, "quarantine");
    }

private:
    Result<PosixFd> openRoot(bool create) {
        std::error_code ec;
        if (create) { fs::create_directories(root_, ec); if (ec) return Result<PosixFd>::failure(ModelErrorCode::FileOperationFailed, "cannot create models root: " + ec.message()); }
        PosixFd fd(::open(root_.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC));
        if (!fd.ok()) return Result<PosixFd>::failure(ModelErrorCode::FileOperationFailed, "cannot open models root safely: " + std::string(std::strerror(errno)));
        return Result<PosixFd>::success(std::move(fd));
    }
    Result<PosixFd> childDir(int parentFd, const std::string &name, bool create, bool *missing = nullptr) {
        if (create) {
            if (::mkdirat(parentFd, name.c_str(), 0700) != 0 && errno != EEXIST) {
                return Result<PosixFd>::failure(ModelErrorCode::FileOperationFailed, "cannot create directory component '" + name + "': " + std::string(std::strerror(errno)));
            }
        }
        PosixFd fd(::openat(parentFd, name.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
        if (!fd.ok()) {
            const int e = errno;
            if (!create && missing && e == ENOENT) { *missing = true; return Result<PosixFd>::success(PosixFd()); }
            return Result<PosixFd>::failure(ModelErrorCode::FileOperationFailed,
                                           "directory component '" + name + "' missing, symlink, or not a directory: " + std::string(std::strerror(e)));
        }
        return Result<PosixFd>::success(std::move(fd));
    }
    Result<PosixFd> openBucket(const std::string &sha, bool create, bool *missing = nullptr) {
        auto root = openRoot(create);
        if (!root.ok) return root;
        PosixFd current = std::move(root.value);
        bool localMissing = false;
        auto objects = childDir(current.fd, "objects", create, &localMissing);
        if (!objects.ok) return objects;
        if (!objects.value.ok()) { if (missing) *missing = true; return Result<PosixFd>::success(PosixFd()); }
        current = std::move(objects.value);
        auto shaDir = childDir(current.fd, "sha256", create, &localMissing);
        if (!shaDir.ok) return shaDir;
        if (!shaDir.value.ok()) { if (missing) *missing = true; return Result<PosixFd>::success(PosixFd()); }
        current = std::move(shaDir.value);
        auto bucket = childDir(current.fd, sha.substr(0, 2), create, &localMissing);
        if (!bucket.ok) return bucket;
        if (!bucket.value.ok()) { if (missing) *missing = true; return Result<PosixFd>::success(PosixFd()); }
        return bucket;
    }
    static std::string stagingName(const std::string &relative) {
        constexpr const char *prefix = "staging/";
        if (relative.rfind(prefix, 0) != 0) return {};
        const std::string name = relative.substr(std::strlen(prefix));
        if (name.empty() || name == "." || name == ".." || name.find('/') != std::string::npos) return {};
        return name;
    }
    static std::string quarantineName(const std::string &relative) {
        constexpr const char *prefix = "quarantine/";
        if (relative.rfind(prefix, 0) != 0) return {};
        const std::string name = relative.substr(std::strlen(prefix));
        if (name.empty() || name == "." || name == ".." || name.find('/') != std::string::npos) return {};
        return name;
    }
    static Result<void> syncDir(int fd, const std::string &what) {
        if (::fsync(fd) == 0) return Result<void>::success();
        const int e = errno;
        // EINVAL/ENOTSUP/EOPNOTSUPP：文件系统不支持目录 fsync，按明确的降级策略处理；
        // EACCES/ENOENT/EIO/EBADF 等真实错误必须上报，不能假装持久化成功。
        if (e == EINVAL || e == ENOTSUP || e == EOPNOTSUPP) return Result<void>::success();
        return Result<void>::failure(ModelErrorCode::FileOperationFailed, "directory fsync failed for " + what + ": " + std::string(std::strerror(e)));
    }
    static Result<void> hashFd(int fd, std::string *shaOut, uint64_t *sizeOut) {
        if (::lseek(fd, 0, SEEK_SET) == static_cast<off_t>(-1)) return Result<void>::failure(ModelErrorCode::FileOperationFailed, "lseek failed: " + std::string(std::strerror(errno)));
        Sha256 hasher;
        std::vector<char> buffer(kIoBlock);
        uint64_t total = 0;
        for (;;) {
            const ssize_t got = ::read(fd, buffer.data(), buffer.size());
            if (got < 0) {
                if (errno == EINTR) continue;
                return Result<void>::failure(ModelErrorCode::FileOperationFailed, "read failed: " + std::string(std::strerror(errno)));
            }
            if (got == 0) break;
            hasher.update(buffer.data(), static_cast<std::size_t>(got));
            total += static_cast<uint64_t>(got);
        }
        *shaOut = hasher.finalHex();
        *sizeOut = total;
        return Result<void>::success();
    }
    static Result<void> verifyOpenObject(int fd, const std::string &sha, uint64_t size) {
        struct stat st{};
        if (::fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) return Result<void>::failure(ModelErrorCode::FileOperationFailed, "object is not a regular file");
        if (static_cast<uint64_t>(st.st_size) != size) return Result<void>::failure(ModelErrorCode::SizeMismatch, "object size mismatch");
        std::string actual; uint64_t actualSize = 0;
        auto hashed = hashFd(fd, &actual, &actualSize);
        if (!hashed.ok) return Result<void>::failure(hashed.error.code, hashed.error.message);
        if (actual != sha) return Result<void>::failure(ModelErrorCode::HashMismatch, "object sha256 mismatch");
        return Result<void>::success();
    }
    fs::path root_;
};

}  // namespace
#endif  // !_WIN32

LocalModelFileStore::LocalModelFileStore(std::string modelsRoot) : modelsRoot_(std::move(modelsRoot)) {}

Result<std::string> LocalModelFileStore::resolveRelative(const std::string &relativePath) const {
    return resolveRelativeSafe(fs::u8path(modelsRoot_), relativePath);
}

Result<std::string> LocalModelFileStore::objectRelativePath(const std::string &sha256) const {
    if (!isValidSha256(sha256)) return Result<std::string>::failure(ModelErrorCode::InvalidMetadata, "invalid object sha256");
    const std::string sha = lowerSha(sha256);
    return Result<std::string>::success("objects/sha256/" + sha.substr(0, 2) + "/" + sha);
}

Result<bool> LocalModelFileStore::objectExists(const std::string &sha256, uint64_t sizeBytes) const {
#ifdef _WIN32
    const std::string safeSha = lowerSha(sha256);
    if (!isValidSha256(sha256)) return Result<bool>::failure(ModelErrorCode::InvalidMetadata, "invalid object sha256");
    const Result<std::string> rel = objectRelativePath(sha256);
    if (!rel.ok) return Result<bool>::failure(rel.error.code, rel.error.message);
    const auto safeDirs = ensureWindowsSafeDirChain(fs::u8path(modelsRoot_), {L"objects", L"sha256", std::wstring(safeSha.begin(), safeSha.end()).substr(0, 2)});
    if (!safeDirs.ok) return Result<bool>::failure(safeDirs.error.code, safeDirs.error.message);
    const fs::path full = fs::u8path(modelsRoot_) / fs::u8path(rel.value);
    // fix3：全程通过同一个文件句柄验证 reparse/regular/大小/SHA，不先 stat 路径再按路径重开。
    Result<WindowsVerifiedFile> verified = openAndHashWindowsFile(full, "object");
    if (!verified.ok) {
        if (verified.error.code == ModelErrorCode::FileNotFound) return Result<bool>::success(false);
        return Result<bool>::failure(verified.error.code, verified.error.message);
    }
    if (verified.value.size != sizeBytes) return Result<bool>::failure(ModelErrorCode::SizeMismatch, "object size mismatch: expected " + std::to_string(sizeBytes) + ", actual " + std::to_string(verified.value.size));
    if (verified.value.sha256 != safeSha) return Result<bool>::failure(ModelErrorCode::HashMismatch, "object sha256 mismatch for " + rel.value);
    return Result<bool>::success(true);
#else
    return PosixSecureStore(modelsRoot_).objectExists(sha256, sizeBytes);
#endif
}

Result<StagedModelFile> LocalModelFileStore::stageFile(const std::string &operationId, const std::string &sourcePath,
                                                       const ModelFileStoreFaults &faults) {
#ifdef _WIN32
    if (!validOperationId(operationId)) return Result<StagedModelFile>::failure(ModelErrorCode::InvalidMetadata, "operationId must be 1..64 chars of [A-Za-z0-9_-]");
    const fs::path source = fs::u8path(sourcePath);
    const fs::path root = fs::u8path(modelsRoot_);
    const auto safeDirs = ensureWindowsSafeDirChain(root, {L"staging"});
    if (!safeDirs.ok) return Result<StagedModelFile>::failure(safeDirs.error.code, safeDirs.error.message);
    const std::string relative = "staging/import-" + operationId + ".part";
    const fs::path staged = root / fs::u8path(relative);
    // CreateFileW + FILE_FLAG_OPEN_REPARSE_POINT：直接持有源文件句柄并检查 reparse point，避免检查后换文件的 TOCTOU。
    HANDLE sourceHandle = CreateFileW(source.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                      nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (sourceHandle == INVALID_HANDLE_VALUE) {
        return Result<StagedModelFile>::failure(ModelErrorCode::FileNotFound, "source model not found or inaccessible: " + sourcePath + " (winerror " + std::to_string(GetLastError()) + ")");
    }
    BY_HANDLE_FILE_INFORMATION sourceInfo{};
    LARGE_INTEGER sourceSizeValue{};
    if (!GetFileInformationByHandle(sourceHandle, &sourceInfo) || !GetFileSizeEx(sourceHandle, &sourceSizeValue) ||
        (sourceInfo.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0 || (sourceInfo.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
        CloseHandle(sourceHandle);
        return Result<StagedModelFile>::failure(ModelErrorCode::FileOperationFailed, "source must be a regular file and not a symlink/reparse point: " + sourcePath);
    }
    const uint64_t sourceSize = sourceSizeValue.QuadPart > 0 ? static_cast<uint64_t>(sourceSizeValue.QuadPart) : 0;
    if (faults.checkpoint) faults.checkpoint("stage:before-write");
    // 先移除同名旧条目（std::filesystem::remove 只删除 symlink 本身，不跟随）；随后用 O_EXCL 独占创建。
    std::error_code rec;
    fs::remove(staged, rec);
    const int outFd = _wopen(staged.c_str(), _O_WRONLY | _O_CREAT | _O_EXCL | _O_BINARY | _O_NOINHERIT, _S_IREAD | _S_IWRITE);
    if (outFd < 0) {
        CloseHandle(sourceHandle);
        return Result<StagedModelFile>::failure(ModelErrorCode::FileOperationFailed, "cannot create exclusive staging file (existing target/symlink rejected): " + staged.u8string());
    }
    Sha256 hasher;
    std::vector<char> buffer(kIoBlock);
    uint64_t written = 0;
    auto failWrite = [&](const std::string &what) {
        _close(outFd);
        CloseHandle(sourceHandle);
        std::error_code ec; fs::remove(staged, ec);
        return Result<StagedModelFile>::failure(ModelErrorCode::FileOperationFailed, what);
    };
    for (;;) {
        DWORD got = 0;
        if (!ReadFile(sourceHandle, buffer.data(), static_cast<DWORD>(buffer.size()), &got, nullptr)) {
            return failWrite("read failed for source: " + sourcePath + " (winerror " + std::to_string(GetLastError()) + ")");
        }
        if (got == 0) break;
        hasher.update(buffer.data(), static_cast<std::size_t>(got));
        std::size_t offset = 0;
        while (offset < static_cast<std::size_t>(got)) {
            const int put = _write(outFd, buffer.data() + offset, static_cast<unsigned int>(static_cast<std::size_t>(got) - offset));
            if (put <= 0) return failWrite("write failed for staging file: " + staged.u8string());
            offset += static_cast<std::size_t>(put);
        }
        written += static_cast<uint64_t>(got);
    }
    if (written != sourceSize) return failWrite("staging copied size differs from source");
    if (_commit(outFd) != 0) return failWrite("fsync failed for staging file: " + staged.u8string());
    _close(outFd);
    CloseHandle(sourceHandle);
    if (faults.checkpoint) faults.checkpoint("stage:after-write");
    if (faults.checkpoint) faults.checkpoint("stage:after-fsync");
    StagedModelFile result;
    result.relativePath = relative;
    result.sha256 = hasher.finalHex();
    result.sizeBytes = written;
    return Result<StagedModelFile>::success(std::move(result));

#else
    return PosixSecureStore(modelsRoot_).stageFile(operationId, sourcePath, faults);
#endif
}

Result<void> LocalModelFileStore::discardStaged(const StagedModelFile &staged) {
#ifdef _WIN32
    const fs::path root = fs::u8path(modelsRoot_);
    const auto safeDirs = ensureWindowsSafeDirChain(root, {L"staging"});
    if (!safeDirs.ok) return Result<void>::failure(safeDirs.error.code, safeDirs.error.message);
    const Result<std::string> abs = resolveRelativeSafe(root, staged.relativePath);
    if (!abs.ok) return Result<void>::failure(abs.error.code, abs.error.message);
    const fs::path p = fs::u8path(abs.value);
    if (!isUnderPrefix(p, root, "staging")) return Result<void>::failure(ModelErrorCode::InvalidMetadata, "staged path is not under staging/: " + staged.relativePath);
    Result<WindowsVerifiedFile> existing = openAndHashWindowsFile(p, "staged file to discard", false, true);
    if (!existing.ok) {
        if (existing.error.code == ModelErrorCode::FileNotFound) return Result<void>::success();
        return Result<void>::failure(existing.error.code, existing.error.message);
    }
    auto removed = deleteWindowsFileByHandle(existing.value.handle, "cannot discard staging entry");
    if (!removed.ok) return Result<void>::failure(removed.error.code, removed.error.message);
    return Result<void>::success();
#else
    return PosixSecureStore(modelsRoot_).discardStaged(staged);
#endif
}

Result<void> LocalModelFileStore::commitStaged(const StagedModelFile &staged, const ModelFileStoreFaults &faults) {
#ifdef _WIN32
    const fs::path root = fs::u8path(modelsRoot_);
    const std::string commitSha = lowerSha(staged.sha256);
    const auto stagingSafe = ensureWindowsSafeDirChain(root, {L"staging"});
    if (!stagingSafe.ok) return Result<void>::failure(stagingSafe.error.code, stagingSafe.error.message);
    const auto objectsSafe = ensureWindowsSafeDirChain(root, {L"objects", L"sha256"});
    if (!objectsSafe.ok) return Result<void>::failure(objectsSafe.error.code, objectsSafe.error.message);
    if (isValidSha256(commitSha)) {
        const std::wstring bucket(commitSha.begin(), commitSha.end());
        const auto bucketSafe = ensureWindowsSafeDirChain(root, {L"objects", L"sha256", bucket.substr(0, 2)});
        if (!bucketSafe.ok) return Result<void>::failure(bucketSafe.error.code, bucketSafe.error.message);
    }
    const Result<std::string> stagedAbsRes = resolveRelativeSafe(root, staged.relativePath);
    if (!stagedAbsRes.ok) return Result<void>::failure(stagedAbsRes.error.code, stagedAbsRes.error.message);
    const fs::path stagedAbs = fs::u8path(stagedAbsRes.value);
    if (!isUnderPrefix(stagedAbs, root, "staging")) return Result<void>::failure(ModelErrorCode::InvalidMetadata, "staged path is not under staging/");
    // fix3：同一个句柄完成 reparse/regular/大小/SHA-256 校验；发布后核对目标身份仍等于该句柄。
    Result<WindowsVerifiedFile> verified = openAndHashWindowsFile(stagedAbs, "staged file");
    if (!verified.ok) return Result<void>::failure(verified.error.code, verified.error.message);
    if (verified.value.size != staged.sizeBytes) return Result<void>::failure(ModelErrorCode::SizeMismatch, "staged file size mismatch");
    if (verified.value.sha256 != lowerSha(staged.sha256)) return Result<void>::failure(ModelErrorCode::HashMismatch, "staged file sha256 mismatch");

    const Result<std::string> rel = objectRelativePath(staged.sha256);
    if (!rel.ok) return Result<void>::failure(rel.error.code, rel.error.message);
    const fs::path objectAbs = root / fs::u8path(rel.value);
    std::error_code ec;
    if (fs::exists(objectAbs, ec)) {
        const Result<bool> valid = objectExists(staged.sha256, staged.sizeBytes);
        if (!valid.ok) return Result<void>::failure(valid.error.code, "existing object is invalid and is not overwritten: " + valid.error.message);
        if (valid.value) { discardStaged(staged); return Result<void>::success(); }
    }
    if (faults.checkpoint) faults.checkpoint("commit:before-publish");
    auto published = publishVerifiedHandleWindows(verified.value, stagedAbs, objectAbs, &ec);
    if (!published.ok) {
        // 并发导入已发布相同对象：不覆盖，复用已验证对象并丢弃自己的 staging。
        if (fs::exists(objectAbs, ec)) {
            const Result<bool> valid = objectExists(staged.sha256, staged.sizeBytes);
            if (valid.ok && valid.value) { discardStaged(staged); return Result<void>::success(); }
        }
        return published;
    }
    // Windows: published.handle 经 FlushFileBuffers；发布使用 MOVEFILE_WRITE_THROUGH。无 POSIX 目录 fsync 等价 API。
    if (faults.checkpoint) faults.checkpoint("commit:after-publish");
    return Result<void>::success();
#else
    return PosixSecureStore(modelsRoot_).commitStaged(staged, faults);
#endif
}

Result<std::string> LocalModelFileStore::quarantineObject(const std::string &sha256, const std::string &operationId,
                                                          const ModelFileStoreFaults &faults) {
#ifdef _WIN32
    const Result<std::string> objRel = objectRelativePath(sha256);
    if (!objRel.ok) return Result<std::string>::failure(objRel.error.code, objRel.error.message);
    if (!validOperationId(operationId)) return Result<std::string>::failure(ModelErrorCode::InvalidMetadata, "operationId is invalid for quarantine");
    if (!isValidSha256(sha256)) return Result<std::string>::failure(ModelErrorCode::InvalidMetadata, "invalid object sha256");
    const fs::path root = fs::u8path(modelsRoot_);
    const std::string qSha = lowerSha(sha256);
    const auto objectsSafe = ensureWindowsSafeDirChain(root, {L"objects", L"sha256"});
    if (!objectsSafe.ok) return Result<std::string>::failure(objectsSafe.error.code, objectsSafe.error.message);
    const auto bucketSafe = ensureWindowsSafeDirChain(root, {L"objects", L"sha256", std::wstring(qSha.begin(), qSha.end()).substr(0, 2)});
    if (!bucketSafe.ok) return Result<std::string>::failure(bucketSafe.error.code, bucketSafe.error.message);
    const auto quarantineSafe = ensureWindowsSafeDirChain(root, {L"quarantine"});
    if (!quarantineSafe.ok) return Result<std::string>::failure(quarantineSafe.error.code, quarantineSafe.error.message);
    const fs::path objectAbs = root / fs::u8path(objRel.value);
    Result<WindowsVerifiedFile> verified = openAndHashWindowsFile(objectAbs, "object to quarantine");
    if (!verified.ok) return Result<std::string>::failure(verified.error.code, verified.error.message);
    if (verified.value.sha256 != qSha) return Result<std::string>::failure(ModelErrorCode::HashMismatch, "object to quarantine content hash mismatch");
    const std::string rel = "quarantine/" + operationId + "-" + lowerSha(sha256) + ".bin";
    const fs::path target = root / fs::u8path(rel);
    std::error_code ec;
    if (fs::exists(target, ec)) return Result<std::string>::failure(ModelErrorCode::AlreadyExists, "quarantine target already exists: " + rel);
    if (faults.checkpoint) faults.checkpoint("quarantine:before-move");
    auto moved = publishVerifiedHandleWindows(verified.value, objectAbs, target, &ec);
    if (!moved.ok) return Result<std::string>::failure(moved.error.code, "quarantine move failed: " + moved.error.message);
    if (faults.checkpoint) faults.checkpoint("quarantine:after-move");
    return Result<std::string>::success(rel);
#else
    return PosixSecureStore(modelsRoot_).quarantineObject(sha256, operationId, faults);
#endif
}

Result<void> LocalModelFileStore::restoreQuarantined(const std::string &quarantineRelative, const std::string &sha256,
                                                     const ModelFileStoreFaults &faults) {
#ifdef _WIN32
    const fs::path root = fs::u8path(modelsRoot_);
    const std::string restoreSha = lowerSha(sha256);
    const auto quarantineSafe = ensureWindowsSafeDirChain(root, {L"quarantine"});
    if (!quarantineSafe.ok) return Result<void>::failure(quarantineSafe.error.code, quarantineSafe.error.message);
    const auto objectsSafe = ensureWindowsSafeDirChain(root, {L"objects", L"sha256"});
    if (!objectsSafe.ok) return Result<void>::failure(objectsSafe.error.code, objectsSafe.error.message);
    if (isValidSha256(restoreSha)) {
        const std::wstring bucket(restoreSha.begin(), restoreSha.end());
        const auto bucketSafe = ensureWindowsSafeDirChain(root, {L"objects", L"sha256", bucket.substr(0, 2)});
        if (!bucketSafe.ok) return Result<void>::failure(bucketSafe.error.code, bucketSafe.error.message);
    }
    const Result<std::string> qAbsRes = resolveRelativeSafe(root, quarantineRelative);
    if (!qAbsRes.ok) return Result<void>::failure(qAbsRes.error.code, qAbsRes.error.message);
    const fs::path quarantineAbs = fs::u8path(qAbsRes.value);
    if (!isUnderPrefix(quarantineAbs, root, "quarantine")) return Result<void>::failure(ModelErrorCode::InvalidMetadata, "quarantine path is not under quarantine/");
    Result<WindowsVerifiedFile> verified = openAndHashWindowsFile(quarantineAbs, "quarantined file");
    if (!verified.ok) return Result<void>::failure(verified.error.code, verified.error.message);
    if (verified.value.sha256 != restoreSha) return Result<void>::failure(ModelErrorCode::HashMismatch, "quarantined file content hash does not match object sha256");
    const Result<std::string> objRel = objectRelativePath(sha256);
    if (!objRel.ok) return Result<void>::failure(objRel.error.code, objRel.error.message);
    const fs::path objectAbs = root / fs::u8path(objRel.value);
    std::error_code ec;
    if (fs::exists(objectAbs, ec)) {
        const Result<bool> valid = objectExists(sha256, verified.value.size);
        if (valid.ok && valid.value) {
            // 目标已有相同有效对象：可以丢弃 quarantine 副本。但必须按路径句柄/删除标识校验后删除。
            Result<WindowsVerifiedFile> existing = openAndHashWindowsFile(quarantineAbs, "duplicate quarantined file", false, true);
            if (!existing.ok) return Result<void>::failure(existing.error.code, existing.error.message);
            auto removed = deleteWindowsFileByHandle(existing.value.handle, "cannot delete duplicate quarantined handle");
            if (!removed.ok) return Result<void>::failure(removed.error.code, removed.error.message);
            return Result<void>::success();
        }
        return Result<void>::failure(ModelErrorCode::AlreadyExists, "object destination already exists and is not the same valid object");
    }
    if (faults.checkpoint) faults.checkpoint("restore:before-publish");
    auto moved = publishVerifiedHandleWindows(verified.value, quarantineAbs, objectAbs, &ec);
    if (!moved.ok) return Result<void>::failure(moved.error.code, "restore quarantine move failed: " + moved.error.message);
    if (faults.checkpoint) faults.checkpoint("restore:after-publish");
    return Result<void>::success();
#else
    return PosixSecureStore(modelsRoot_).restoreQuarantined(quarantineRelative, sha256, faults);
#endif
}

Result<void> LocalModelFileStore::purgeQuarantine(const std::string &quarantineRelative) {
#ifdef _WIN32
    const fs::path root = fs::u8path(modelsRoot_);
    const auto safeDirs = ensureWindowsSafeDirChain(root, {L"quarantine"});
    if (!safeDirs.ok) return Result<void>::failure(safeDirs.error.code, safeDirs.error.message);
    const Result<std::string> qAbsRes = resolveRelativeSafe(root, quarantineRelative);
    if (!qAbsRes.ok) return Result<void>::failure(qAbsRes.error.code, qAbsRes.error.message);
    const fs::path qAbs = fs::u8path(qAbsRes.value);
    if (!isUnderPrefix(qAbs, root, "quarantine")) return Result<void>::failure(ModelErrorCode::InvalidMetadata, "quarantine path is not under quarantine/");
    Result<WindowsVerifiedFile> existing = openAndHashWindowsFile(qAbs, "quarantined file to purge", false, true);
    if (!existing.ok) return Result<void>::failure(existing.error.code, existing.error.message);
    // fix3：通过已校验文件句柄的 FileDispositionInfo 删除，不按可能被替换的名字直接 DeleteFile。
    auto removed = deleteWindowsFileByHandle(existing.value.handle, "purge quarantine failed");
    if (!removed.ok) return removed;
    // Windows: 句柄关闭后删除生效；Delete/FileDisposition 不提供 POSIX 目录 fsync 持久化保证。
    return Result<void>::success();
#else
    return PosixSecureStore(modelsRoot_).purgeQuarantine(quarantineRelative);
#endif
}

Result<std::vector<std::string>> LocalModelFileStore::listObjectShas() const {
    std::vector<std::string> out;
    const fs::path root = fs::u8path(modelsRoot_) / "objects" / "sha256";
    std::error_code ec;
    if (!fs::is_directory(root, ec)) return Result<std::vector<std::string>>::success(out);
    for (const auto &bucket : fs::directory_iterator(root, ec)) {
        if (ec) break;
        if (!bucket.is_directory(ec)) continue;
        for (const auto &entry : fs::directory_iterator(bucket.path(), ec)) {
            if (ec) break;
            if (!pathIsRegularNonSymlink(entry.path())) continue;
            const std::string name = entry.path().filename().u8string();
            if (isValidSha256(name) && name.size() == 64) out.push_back(lowerSha(name));
        }
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return Result<std::vector<std::string>>::success(std::move(out));
}

Result<std::vector<std::string>> LocalModelFileStore::listQuarantineRelative() const {
    std::vector<std::string> out;
    const fs::path root = fs::u8path(modelsRoot_);
    const fs::path q = root / "quarantine";
    std::error_code ec;
    if (!fs::is_directory(q, ec)) return Result<std::vector<std::string>>::success(out);
    for (const auto &entry : fs::directory_iterator(q, ec)) {
        if (ec) break;
        if (!pathIsRegularNonSymlink(entry.path())) continue;
        out.push_back("quarantine/" + entry.path().filename().u8string());
    }
    std::sort(out.begin(), out.end());
    return Result<std::vector<std::string>>::success(std::move(out));
}

}  // namespace echolrc
