#pragma once

#include <memory>
#include <string_view>

namespace spdlog {
class logger;
}

namespace yr {

enum class LogLevel {
    Trace,
    Debug,
    Info,
    Warn,
    Error,
    Critical,
};

/// Initializes the shared structured logger. Safe to call multiple times.
void init_logging(std::string_view app_name = "YunReal", LogLevel level = LogLevel::Info);

/// Returns the default YunReal logger instance.
[[nodiscard]] std::shared_ptr<spdlog::logger> get_logger();

void log_info(std::string_view message);
void log_warn(std::string_view message);
void log_error(std::string_view message);

} // namespace yr
