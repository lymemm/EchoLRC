// EchoLRC v0.6.6 Phase 3 — 本地 ModelFileStore / ObjectStore 实现。
#include "echolrc/model/model_file_store.h"

#include "echolrc/model/sha256.h"
#include "core/file_transaction.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <system_error>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <fcntl.h>
#include <io.h>
#include <windows.h>
#else
#include <fcntl.h>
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

bool syncDirectory(const fs::path &path) {
#ifdef _WIN32
    (void)path;  // Windows MoveFileEx 发布 + 文件 FlushFileBuffers；目录 fsync 不适用
    return true;
#else
    const int fd = ::open(path.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0) return true;  // 某些 Android/FUSE 文件系统不支持目录 fsync：不把成功发布变成失败
    const int rc = ::fsync(fd);
    ::close(fd);
    return rc == 0 || errno == EINVAL || errno == ENOTSUP;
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

bool pathIsRegularNonSymlink(const fs::path &path, uint64_t *sizeOut = nullptr) {
    std::error_code ec;
    const fs::file_status st = fs::symlink_status(path, ec);
    if (ec || !fs::is_regular_file(st)) return false;
    if (sizeOut) *sizeOut = static_cast<uint64_t>(fs::file_size(path, ec));
    return !ec;
}

}  // namespace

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
    const Result<std::string> rel = objectRelativePath(sha256);
    if (!rel.ok) return Result<bool>::failure(rel.error.code, rel.error.message);
    const fs::path full = fs::u8path(modelsRoot_) / fs::u8path(rel.value);
    std::error_code ec;
    if (!fs::exists(full, ec)) return Result<bool>::success(false);
    uint64_t actualSize = 0;
    if (!pathIsRegularNonSymlink(full, &actualSize)) return Result<bool>::failure(ModelErrorCode::FileOperationFailed, "object path is not a regular file (symlink rejected): " + rel.value);
    if (actualSize != sizeBytes) return Result<bool>::failure(ModelErrorCode::SizeMismatch, "object size mismatch: expected " + std::to_string(sizeBytes) + ", actual " + std::to_string(actualSize));
    std::string actualSha;
    uint64_t hashedSize = 0;
    const Result<void> hashed = hashAndSizeFile(full, "object", &actualSha, &hashedSize);
    if (!hashed.ok) return Result<bool>::failure(hashed.error.code, hashed.error.message);
    if (actualSha != lowerSha(sha256)) return Result<bool>::failure(ModelErrorCode::HashMismatch, "object sha256 mismatch for " + rel.value);
    return Result<bool>::success(true);
}

Result<StagedModelFile> LocalModelFileStore::stageFile(const std::string &operationId, const std::string &sourcePath,
                                                       const ModelFileStoreFaults &faults) {
    if (!validOperationId(operationId)) return Result<StagedModelFile>::failure(ModelErrorCode::InvalidMetadata, "operationId must be 1..64 chars of [A-Za-z0-9_-]");
    const fs::path source = fs::u8path(sourcePath);
    uint64_t sourceSize = 0;
    if (!pathIsRegularNonSymlink(source, &sourceSize)) {
        return Result<StagedModelFile>::failure(ModelErrorCode::FileOperationFailed, "source must be a regular file and not a symlink: " + sourcePath);
    }
    const fs::path root = fs::u8path(modelsRoot_);
    const Result<void> dirs = ensureDir(root / "staging");
    if (!dirs.ok) return Result<StagedModelFile>::failure(dirs.error.code, dirs.error.message);
    const std::string relative = "staging/import-" + operationId + ".part";
    const fs::path staged = root / fs::u8path(relative);
    if (faults.checkpoint) faults.checkpoint("stage:before-write");
    std::ifstream in(source, std::ios::binary);
    if (!in) return Result<StagedModelFile>::failure(ModelErrorCode::FileNotFound, "source model not found: " + sourcePath);
    std::ofstream out(staged, std::ios::binary | std::ios::trunc);
    if (!out) return Result<StagedModelFile>::failure(ModelErrorCode::FileOperationFailed, "cannot open staging file: " + staged.u8string());
    Sha256 hasher;
    std::vector<char> buffer(kIoBlock);
    uint64_t written = 0;
    for (;;) {
        in.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        const std::streamsize got = in.gcount();
        if (got > 0) {
            hasher.update(buffer.data(), static_cast<std::size_t>(got));
            out.write(buffer.data(), got);
            if (!out) {
                in.close(); out.close(); std::error_code ec; fs::remove(staged, ec);
                return Result<StagedModelFile>::failure(ModelErrorCode::FileOperationFailed, "write failed for staging file: " + staged.u8string());
            }
            written += static_cast<uint64_t>(got);
        }
        if (in.eof()) break;
        if (!in) {
            in.close(); out.close(); std::error_code ec; fs::remove(staged, ec);
            return Result<StagedModelFile>::failure(ModelErrorCode::FileOperationFailed, "read failed for source: " + sourcePath);
        }
    }
    out.flush();
    if (!out) {
        out.close(); std::error_code ec; fs::remove(staged, ec);
        return Result<StagedModelFile>::failure(ModelErrorCode::FileOperationFailed, "flush failed for staging file");
    }
    out.close();
    in.close();
    if (written != sourceSize) {
        std::error_code ec; fs::remove(staged, ec);
        return Result<StagedModelFile>::failure(ModelErrorCode::SizeMismatch, "staging copied size differs from source");
    }
    if (faults.checkpoint) faults.checkpoint("stage:after-write");
    if (!syncFile(staged)) {
        std::error_code ec; fs::remove(staged, ec);
        return Result<StagedModelFile>::failure(ModelErrorCode::FileOperationFailed, "fsync failed for staging file: " + staged.u8string());
    }
    syncDirectory(root / "staging");
    if (faults.checkpoint) faults.checkpoint("stage:after-fsync");
    StagedModelFile result;
    result.relativePath = relative;
    result.sha256 = hasher.finalHex();
    result.sizeBytes = written;
    return Result<StagedModelFile>::success(std::move(result));
}

Result<void> LocalModelFileStore::discardStaged(const StagedModelFile &staged) {
    const fs::path root = fs::u8path(modelsRoot_);
    const Result<std::string> abs = resolveRelativeSafe(root, staged.relativePath);
    if (!abs.ok) return Result<void>::failure(abs.error.code, abs.error.message);
    const fs::path p = fs::u8path(abs.value);
    if (!isUnderPrefix(p, root, "staging")) return Result<void>::failure(ModelErrorCode::InvalidMetadata, "staged path is not under staging/: " + staged.relativePath);
    std::error_code ec;
    const bool removed = fs::remove(p, ec);
    if (!removed && ec) return Result<void>::failure(ModelErrorCode::FileOperationFailed, "cannot discard staging file: " + ec.message());
    return Result<void>::success();
}

Result<void> LocalModelFileStore::commitStaged(const StagedModelFile &staged, const ModelFileStoreFaults &faults) {
    const fs::path root = fs::u8path(modelsRoot_);
    const Result<std::string> stagedAbsRes = resolveRelativeSafe(root, staged.relativePath);
    if (!stagedAbsRes.ok) return Result<void>::failure(stagedAbsRes.error.code, stagedAbsRes.error.message);
    const fs::path stagedAbs = fs::u8path(stagedAbsRes.value);
    if (!isUnderPrefix(stagedAbs, root, "staging")) return Result<void>::failure(ModelErrorCode::InvalidMetadata, "staged path is not under staging/");
    uint64_t actualSize = 0;
    if (!pathIsRegularNonSymlink(stagedAbs, &actualSize)) return Result<void>::failure(ModelErrorCode::FileNotFound, "staged file missing or not regular (symlink rejected)");
    if (actualSize != staged.sizeBytes) return Result<void>::failure(ModelErrorCode::SizeMismatch, "staged file size mismatch");
    std::string actualSha;
    uint64_t hashed = 0;
    const Result<void> hash = hashAndSizeFile(stagedAbs, "staged file", &actualSha, &hashed);
    if (!hash.ok) return Result<void>::failure(hash.error.code, hash.error.message);
    if (actualSha != lowerSha(staged.sha256)) return Result<void>::failure(ModelErrorCode::HashMismatch, "staged file sha256 mismatch");

    const Result<std::string> rel = objectRelativePath(staged.sha256);
    if (!rel.ok) return Result<void>::failure(rel.error.code, rel.error.message);
    const fs::path objectAbs = root / fs::u8path(rel.value);
    std::error_code ec;
    const bool objectPresent = fs::exists(objectAbs, ec);
    if (objectPresent) {
        const Result<bool> valid = objectExists(staged.sha256, staged.sizeBytes);
        if (!valid.ok) return Result<void>::failure(valid.error.code, "existing object is invalid and is not overwritten: " + valid.error.message);
        if (valid.value) { discardStaged(staged); return Result<void>::success(); }
    }
    const Result<void> dirs = ensureDir(objectAbs.parent_path());
    if (!dirs.ok) return Result<void>::failure(dirs.error.code, dirs.error.message);
    if (faults.checkpoint) faults.checkpoint("commit:before-publish");
    if (!detail::publishFile(stagedAbs, objectAbs, false, ec)) {
        // 并发的另一个导入可能已发布相同对象：不覆盖，复用已验证对象并丢弃自己的 staging。
        if (fs::exists(objectAbs, ec)) {
            const Result<bool> valid = objectExists(staged.sha256, staged.sizeBytes);
            if (valid.ok && valid.value) { discardStaged(staged); return Result<void>::success(); }
        }
        const std::string msg = ec ? ec.message() : "publish target already exists";
        return Result<void>::failure(ModelErrorCode::FileOperationFailed, "atomic publish to object store failed: " + msg);
    }
    if (!syncFile(objectAbs)) return Result<void>::failure(ModelErrorCode::FileOperationFailed, "fsync failed after publishing object: " + rel.value);
    syncDirectory(objectAbs.parent_path());
    if (faults.checkpoint) faults.checkpoint("commit:after-publish");
    return Result<void>::success();
}

Result<std::string> LocalModelFileStore::quarantineObject(const std::string &sha256, const std::string &operationId,
                                                          const ModelFileStoreFaults &faults) {
    const Result<std::string> objRel = objectRelativePath(sha256);
    if (!objRel.ok) return Result<std::string>::failure(objRel.error.code, objRel.error.message);
    if (!validOperationId(operationId)) return Result<std::string>::failure(ModelErrorCode::InvalidMetadata, "operationId is invalid for quarantine");
    const fs::path root = fs::u8path(modelsRoot_);
    const fs::path objectAbs = root / fs::u8path(objRel.value);
    uint64_t actual = 0;
    if (!pathIsRegularNonSymlink(objectAbs, &actual)) return Result<std::string>::failure(ModelErrorCode::FileNotFound, "object to quarantine not found or not regular");
    const Result<void> dirs = ensureDir(root / "quarantine");
    if (!dirs.ok) return Result<std::string>::failure(dirs.error.code, dirs.error.message);
    const std::string rel = "quarantine/" + operationId + "-" + lowerSha(sha256) + ".bin";
    const fs::path target = root / fs::u8path(rel);
    std::error_code ec;
    if (fs::exists(target, ec)) return Result<std::string>::failure(ModelErrorCode::AlreadyExists, "quarantine target already exists: " + rel);
    if (faults.checkpoint) faults.checkpoint("quarantine:before-move");
    if (!detail::publishFile(objectAbs, target, false, ec)) {
        return Result<std::string>::failure(ModelErrorCode::FileOperationFailed, "quarantine move failed: " + (ec ? ec.message() : std::string("target exists")));
    }
    syncDirectory(target.parent_path());
    syncDirectory(objectAbs.parent_path());
    if (faults.checkpoint) faults.checkpoint("quarantine:after-move");
    return Result<std::string>::success(rel);
}

Result<void> LocalModelFileStore::restoreQuarantined(const std::string &quarantineRelative, const std::string &sha256,
                                                     const ModelFileStoreFaults &faults) {
    const fs::path root = fs::u8path(modelsRoot_);
    const Result<std::string> qAbsRes = resolveRelativeSafe(root, quarantineRelative);
    if (!qAbsRes.ok) return Result<void>::failure(qAbsRes.error.code, qAbsRes.error.message);
    const fs::path quarantineAbs = fs::u8path(qAbsRes.value);
    if (!isUnderPrefix(quarantineAbs, root, "quarantine")) return Result<void>::failure(ModelErrorCode::InvalidMetadata, "quarantine path is not under quarantine/");
    uint64_t size = 0;
    if (!pathIsRegularNonSymlink(quarantineAbs, &size)) return Result<void>::failure(ModelErrorCode::FileNotFound, "quarantined file not found or not regular");
    const Result<std::string> objRel = objectRelativePath(sha256);
    if (!objRel.ok) return Result<void>::failure(objRel.error.code, objRel.error.message);
    const fs::path objectAbs = root / fs::u8path(objRel.value);
    std::error_code ec;
    if (fs::exists(objectAbs, ec)) {
        const Result<bool> valid = objectExists(sha256, size);
        if (valid.ok && valid.value) {
            std::error_code removeEc;
            fs::remove(quarantineAbs, removeEc);
            return Result<void>::success();
        }
        return Result<void>::failure(ModelErrorCode::AlreadyExists, "object destination already exists and is not the same valid object");
    }
    const Result<void> dirs = ensureDir(objectAbs.parent_path());
    if (!dirs.ok) return Result<void>::failure(dirs.error.code, dirs.error.message);
    if (faults.checkpoint) faults.checkpoint("restore:before-publish");
    if (!detail::publishFile(quarantineAbs, objectAbs, false, ec)) return Result<void>::failure(ModelErrorCode::FileOperationFailed, "restore quarantine move failed: " + ec.message());
    syncDirectory(objectAbs.parent_path());
    syncDirectory(quarantineAbs.parent_path());
    if (faults.checkpoint) faults.checkpoint("restore:after-publish");
    return Result<void>::success();
}

Result<void> LocalModelFileStore::purgeQuarantine(const std::string &quarantineRelative) {
    const fs::path root = fs::u8path(modelsRoot_);
    const Result<std::string> qAbsRes = resolveRelativeSafe(root, quarantineRelative);
    if (!qAbsRes.ok) return Result<void>::failure(qAbsRes.error.code, qAbsRes.error.message);
    const fs::path qAbs = fs::u8path(qAbsRes.value);
    if (!isUnderPrefix(qAbs, root, "quarantine")) return Result<void>::failure(ModelErrorCode::InvalidMetadata, "quarantine path is not under quarantine/");
    uint64_t size = 0;
    if (!pathIsRegularNonSymlink(qAbs, &size)) return Result<void>::failure(ModelErrorCode::FileNotFound, "quarantined file not found or not regular: " + quarantineRelative);
    std::error_code ec;
    if (!fs::remove(qAbs, ec)) return Result<void>::failure(ModelErrorCode::FileOperationFailed, "purge quarantine failed: " + ec.message());
    syncDirectory(qAbs.parent_path());
    return Result<void>::success();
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
