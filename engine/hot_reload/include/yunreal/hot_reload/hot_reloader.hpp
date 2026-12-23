#pragma once

// Phase G2-b: watches files, and rebuilds what depends on them.
//
//  - A *node* is one reloadable thing (a shader entry point, a texture, a script). It names what it
//    depends on: files, and/or other nodes. A changed file invalidates every node that reaches it
//    through these edges (reverse dependency DAG); nothing else is rebuilt.
//  - A file counts as changed once it has been quiet for `debounce_ms` AND its content hash differs
//    (or its group is failing: saving it again retries).
//  - Nodes belong to a *group*. The group builder runs on the worker thread with the affected node
//    ids and returns a commit, which pump() runs on the caller's thread (the frame boundary). A group
//    is all or nothing: if the build or the commit fails, the running version stays, a diagnostic
//    is kept, and the same nodes are retried with the next change.

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <filesystem>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace yr::hot_reload {

struct Options {
    u32 debounce_ms = 100; ///< clamped to [50, 150]
    u32 poll_ms = 25;      ///< file stat interval of the worker thread
};

/// Swaps the rebuilt resources in. Runs inside pump().
using Commit = std::function<Result<void>()>;
/// Worker thread. `ids`: affected nodes of the group, dependencies before dependents.
using Builder = std::function<Result<Commit>(std::span<const std::string> ids)>;

/// A node dependency: a file, or another node.
struct Dependency {
    std::filesystem::path file;
    std::string node;
};

struct Diagnostic {
    std::string group;
    std::string message;
};

struct Stats {
    u64 reloads = 0;          ///< successful commits
    u64 failures = 0;         ///< failed builds or commits
    u64 unchanged_writes = 0; ///< file writes ignored because the content hash did not change
    f64 last_latency_ms = 0.0; ///< first seen write -> commit (includes the debounce)
    f64 last_build_ms = 0.0;
    f64 last_commit_ms = 0.0;
    u32 last_nodes = 0;
};

class HotReloader {
public:
    explicit HotReloader(const Options& options = {});
    ~HotReloader(); ///< joins the worker; pending commits are dropped
    HotReloader(const HotReloader&) = delete;
    HotReloader& operator=(const HotReloader&) = delete;

    void set_group(const std::string& group, Builder builder);
    /// Adds a node or replaces its dependencies. A file new to the reloader takes its current content
    /// as the baseline.
    void set_node(const std::string& id, const std::string& group, std::vector<Dependency> deps);
    [[nodiscard]] bool has_node(const std::string& id) const;
    void remove_group(const std::string& group); ///< its builder and nodes (waits for a running build)

    /// Runs the ready commits. Call once per frame, between frames; returns how many succeeded.
    usize pump();

    [[nodiscard]] std::vector<Diagnostic> diagnostics() const; ///< groups that are currently broken
    [[nodiscard]] Stats stats() const;
    [[nodiscard]] u32 debounce_ms() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace yr::hot_reload
