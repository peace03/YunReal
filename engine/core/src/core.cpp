#include "yunreal/core/jobs.hpp"
#include "yunreal/core/log.hpp"

#include <mutex>
#include <spdlog/sinks/stdout_color_sinks.h>
#include <spdlog/spdlog.h>
#include <taskflow/taskflow.hpp>
#include <thread>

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

void init_logging(std::string_view app_name, LogLevel level) {
    std::scoped_lock lock(g_log_mutex);
    if (!g_logger) {
        g_logger = spdlog::stdout_color_mt(std::string(app_name));
        g_logger->set_pattern("[%Y-%m-%d %H:%M:%S.%e] [%n] [%^%l%$] %v");
    }
    g_logger->set_level(to_spdlog_level(level));
}

std::shared_ptr<spdlog::logger> get_logger() {
    std::scoped_lock lock(g_log_mutex);
    if (!g_logger) {
        g_logger = spdlog::stdout_color_mt("YunReal");
        g_logger->set_pattern("[%Y-%m-%d %H:%M:%S.%e] [%n] [%^%l%$] %v");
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

struct JobSystem::Impl {
    explicit Impl(u32 worker_threads)
        : executor(worker_threads == 0 ? (std::max)(1u, std::thread::hardware_concurrency())
                                       : worker_threads) {
    }

    tf::Executor executor;
};

JobSystem::JobSystem(u32 worker_threads)
    : impl_(std::make_unique<Impl>(worker_threads)) {
}

JobSystem::~JobSystem() = default;
JobSystem::JobSystem(JobSystem&&) noexcept = default;
JobSystem& JobSystem::operator=(JobSystem&&) noexcept = default;

u32 JobSystem::worker_count() const noexcept {
    return static_cast<u32>(impl_->executor.num_workers());
}

void JobSystem::run_and_wait(tf::Taskflow& flow) {
    impl_->executor.run(flow).wait();
}

tf::Executor& JobSystem::executor() noexcept {
    return impl_->executor;
}

std::string JobSystem::dump_dot(const tf::Taskflow& flow) {
    return flow.dump();
}

} // namespace yr
