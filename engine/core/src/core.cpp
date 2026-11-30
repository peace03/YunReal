#include "yunreal/core/jobs.hpp"
#include "yunreal/core/log.hpp"
#include "yunreal/core/rng.hpp"
#include "yunreal/core/vfs.hpp"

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

// Phase 1 stubs (to be implemented by w1-core-ecs)
Vfs::Vfs(std::filesystem::path project_root)
    : project_root_(std::move(project_root)) {
}

void Vfs::set_project_root(std::filesystem::path root) {
    project_root_ = std::move(root);
}

const std::filesystem::path& Vfs::project_root() const noexcept {
    return project_root_;
}

void Vfs::mount(std::string alias, std::filesystem::path target_dir) {
    mounts_[std::move(alias)] = std::move(target_dir);
}

Result<std::filesystem::path> Vfs::resolve(std::string_view /*virtual_path*/) const {
    return make_error(ErrorCode::NotImplemented, "Vfs::resolve is scheduled for Phase 1.");
}

bool Vfs::exists(std::string_view /*virtual_path*/) const {
    return false;
}

Result<std::string> Vfs::read_text(std::string_view /*virtual_path*/) const {
    return make_error(ErrorCode::NotImplemented, "Vfs::read_text is scheduled for Phase 1.");
}

Result<void> Vfs::write_text(std::string_view /*virtual_path*/, std::string_view /*content*/) const {
    return make_error(ErrorCode::NotImplemented, "Vfs::write_text is scheduled for Phase 1.");
}

Result<std::vector<u8>> Vfs::read_binary(std::string_view /*virtual_path*/) const {
    return make_error(ErrorCode::NotImplemented, "Vfs::read_binary is scheduled for Phase 1.");
}

Result<void> Vfs::write_binary(std::string_view /*virtual_path*/,
                               const std::vector<u8>& /*bytes*/) const {
    return make_error(ErrorCode::NotImplemented, "Vfs::write_binary is scheduled for Phase 1.");
}

Rng::Rng(u64 seed_value) noexcept {
    seed(seed_value);
}

void Rng::seed(u64 seed_value) noexcept {
    state_[0] = seed_value;
}

u64 Rng::next_u64() noexcept {
    state_[0] += 0x9e3779b97f4a7c15ull;
    return state_[0];
}

f32 Rng::next_f32() noexcept {
    return static_cast<f32>((next_u64() >> 40) & 0xFFFFFFu) / 16777216.0f;
}

f32 Rng::range_f32(f32 min_val, f32 max_val) noexcept {
    return min_val + (max_val - min_val) * next_f32();
}

} // namespace yr
