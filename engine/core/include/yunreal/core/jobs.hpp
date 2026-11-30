#pragma once

#include "yunreal/core/types.hpp"

#include <memory>
#include <string>

namespace tf {
class Executor;
class Taskflow;
} // namespace tf

namespace yr {

/// Engine job scheduler backed by Taskflow for frame-graph and asset DAG execution.
class JobSystem {
public:
    explicit JobSystem(u32 worker_threads = 0);
    ~JobSystem();

    JobSystem(const JobSystem&) = delete;
    JobSystem& operator=(const JobSystem&) = delete;
    JobSystem(JobSystem&&) noexcept;
    JobSystem& operator=(JobSystem&&) noexcept;

    [[nodiscard]] u32 worker_count() const noexcept;

    /// Executes a Taskflow DAG synchronously and waits for completion.
    void run_and_wait(tf::Taskflow& flow);

    /// Returns the underlying Taskflow executor for advanced async integration.
    [[nodiscard]] tf::Executor& executor() noexcept;

    /// Dumps a Graphviz DOT description of the given task graph for AI diagnostics.
    [[nodiscard]] static std::string dump_dot(const tf::Taskflow& flow);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace yr
