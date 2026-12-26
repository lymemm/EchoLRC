// EchoLRC v0.6.6 Phase 2 — ModelRegistry 统一错误类型。
// 领域/Repository 层不抛业务异常；用 Result<T> + ModelErrorCode 描述可区分的失败。
#pragma once

#include <string>
#include <utility>

namespace echolrc {

enum class ModelErrorCode {
    None = 0,
    NotFound,
    AlreadyExists,
    InvalidMetadata,
    FileNotFound,
    SizeMismatch,
    HashMismatch,
    UnsupportedFormat,
    IncompatibleRuntime,
    FileOperationFailed,
    ModelInUse,
    DatabaseError,
    PermissionDenied,
    Cancelled,
    InvalidState,
};

inline const char *modelErrorCodeName(ModelErrorCode code) {
    switch (code) {
        case ModelErrorCode::None: return "NONE";
        case ModelErrorCode::NotFound: return "NOT_FOUND";
        case ModelErrorCode::AlreadyExists: return "ALREADY_EXISTS";
        case ModelErrorCode::InvalidMetadata: return "INVALID_METADATA";
        case ModelErrorCode::FileNotFound: return "FILE_NOT_FOUND";
        case ModelErrorCode::SizeMismatch: return "SIZE_MISMATCH";
        case ModelErrorCode::HashMismatch: return "HASH_MISMATCH";
        case ModelErrorCode::UnsupportedFormat: return "UNSUPPORTED_FORMAT";
        case ModelErrorCode::IncompatibleRuntime: return "INCOMPATIBLE_RUNTIME";
        case ModelErrorCode::FileOperationFailed: return "FILE_OPERATION_FAILED";
        case ModelErrorCode::ModelInUse: return "MODEL_IN_USE";
        case ModelErrorCode::DatabaseError: return "DATABASE_ERROR";
        case ModelErrorCode::PermissionDenied: return "PERMISSION_DENIED";
        case ModelErrorCode::Cancelled: return "CANCELLED";
        case ModelErrorCode::InvalidState: return "INVALID_STATE";
    }
    return "UNKNOWN";
}

struct ModelError {
    ModelErrorCode code = ModelErrorCode::None;
    std::string message;

    bool ok() const { return code == ModelErrorCode::None; }
};

template <class T>
struct Result {
    bool ok = false;
    T value{};
    ModelError error{};

    static Result success(T v) {
        Result r;
        r.ok = true;
        r.value = std::move(v);
        r.error = {};
        return r;
    }
    static Result failure(ModelErrorCode code, std::string message) {
        Result r;
        r.ok = false;
        r.error = ModelError{code, std::move(message)};
        return r;
    }
};

template <>
struct Result<void> {
    bool ok = false;
    ModelError error{};

    static Result success() {
        Result r;
        r.ok = true;
        return r;
    }
    static Result failure(ModelErrorCode code, std::string message) {
        Result r;
        r.ok = false;
        r.error = ModelError{code, std::move(message)};
        return r;
    }
};

}  // namespace echolrc
