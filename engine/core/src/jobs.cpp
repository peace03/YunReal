#include "yunreal/core/jobs.hpp"

#include <algorithm>
#include <chrono>
#include <taskflow/taskflow.hpp>
#include <thread>

namespace yr {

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
