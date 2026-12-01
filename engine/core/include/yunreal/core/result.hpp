#pragma once

#include <expected>
#include <string>
#include <utility>

namespace yr {

enum class ErrorCode {
    Unknown = 0,
    InvalidArgument,
    NotFound,
    AlreadyExists,
    IoError,
    ParseError,
    SchemaValidationError,
    CompilationError,
    RhiError,
    OutOfMemory,
    NotImplemented,
    UnsupportedFeature,
};

struct Error {
    ErrorCode code = ErrorCode::Unknown;
    std::string message;
    std::string detail;
};

template <typename T>
using Result = std::expected<T, Error>;

[[nodiscard]] inline std::unexpected<Error> make_error(ErrorCode code,
                                                       std::string message,
                                                       std::string detail = {}) {
    return std::unexpected<Error>(Error{
        .code = code,
        .message = std::move(message),
        .detail = std::move(detail),
    });
}

} // namespace yr
