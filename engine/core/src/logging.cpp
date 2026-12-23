#include "yunreal/core/log.hpp"

#include <mutex>
#include <spdlog/sinks/stdout_color_sinks.h>
#include <spdlog/spdlog.h>

namespace yr {

namespace {

std::mutex g_log_mutex;
std::shared_ptr<spdlog::logger> g_logger;

spdlog::level::level_enum to_spdlog_level(LogLevel level) noexcept {
    switch (level) {
    case LogLevel::Trace:
        return spdlog::level::trace;
    case LogLevel::Debug:
        return spdlog::level::debug;
    case LogLevel::Info:
        return spdlog::level::info;
    case LogLevel::Warn:
        return spdlog::level::warn;
    case LogLevel::Error:
        return spdlog::level::err;
    case LogLevel::Critical:
        return spdlog::level::critical;
    }
    return spdlog::level::info;
}

} // namespace

static std::shared_ptr<spdlog::logger> get_or_create_stderr_logger_locked(std::string_view app_name) {
    const std::string name = app_name.empty() ? std::string("YunReal") : std::string(app_name);
    if (auto existing = spdlog::get(name)) {
        return existing;
    }
    auto created = spdlog::stderr_color_mt(name);
    created->set_pattern("[%Y-%m-%d %H:%M:%S.%e] [%n] [%^%l%$] %v");
    return created;
}

void init_logging(std::string_view app_name, LogLevel level) {
    std::scoped_lock lock(g_log_mutex);
    if (!g_logger) {
        g_logger = get_or_create_stderr_logger_locked(app_name);
        // spdlog's own default logger writes to stdout, which carries JSON-RPC in MCP mode.
        spdlog::set_default_logger(g_logger);
    }
    g_logger->set_level(to_spdlog_level(level));
}

std::shared_ptr<spdlog::logger> get_logger() {
    std::scoped_lock lock(g_log_mutex);
    if (!g_logger) {
        g_logger = get_or_create_stderr_logger_locked("YunReal");
    }
    return g_logger;
}

void log_info(std::string_view message) {
    get_logger()->info("{}", message);
}

void log_warn(std::string_view message) {
    get_logger()->warn("{}", message);
}

void log_error(std::string_view message) {
    get_logger()->error("{}", message);
}

} // namespace yr
