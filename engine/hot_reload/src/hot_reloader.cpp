#include "yunreal/hot_reload/hot_reloader.hpp"

#include "yunreal/core/log.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <format>
#include <fstream>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <thread>

namespace yr::hot_reload {

namespace {

using Clock = std::chrono::steady_clock;

struct Stamp {
    std::filesystem::file_time_type mtime{};
    std::uintmax_t size = 0;
    bool exists = false;
    bool operator==(const Stamp&) const = default;
};

Stamp stamp_of(const std::filesystem::path& path) {
    std::error_code ec;
    Stamp s;
    s.mtime = std::filesystem::last_write_time(path, ec);
    if (ec) return {};
    s.size = std::filesystem::file_size(path, ec);
    if (ec) return {};
    s.exists = true;
    return s;
}

/// FNV-1a of the bytes; nullopt while the file cannot be read (locked, being replaced).
std::optional<u64> hash_file(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return std::nullopt;
    u64 h = 1469598103934665603ull;
    char buffer[65536];
    while (in.read(buffer, sizeof(buffer)) || in.gcount() > 0) {
        for (std::streamsize i = 0; i < in.gcount(); ++i) {
            h = (h ^ static_cast<unsigned char>(buffer[i])) * 1099511628211ull;
        }
    }
    if (in.bad()) return std::nullopt;
    return h;
}

struct File {
    Stamp stamp;
    u64 hash = 0;
    bool pending = false;
    Clock::time_point first_seen{};
    Clock::time_point last_change{};
};

struct Node {
    std::string group;
    std::vector<std::string> deps; ///< keys: "file:<path>" or "node:<id>"
};

struct Group {
    Builder builder;
    std::set<std::string> dirty; ///< affected but not yet successfully committed
    bool scheduled = false;      ///< a change asked for a build
    bool in_flight = false;      ///< build running or commit waiting for pump()
    std::string error;
    Clock::time_point since{};
};

struct Ready {
    std::string group;
    Commit commit;
    std::vector<std::string> ids;
    Clock::time_point since{};
    f64 build_ms = 0.0;
};

std::string file_key(const std::filesystem::path& path) {
    std::error_code ec;
    auto abs = std::filesystem::absolute(path, ec);
    const auto u8 = (ec ? path : abs).lexically_normal().generic_u8string();
    return "file:" + std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

std::filesystem::path key_path(std::string_view key) {
    const std::string_view p = key.substr(5);
    return std::filesystem::path(std::u8string_view(reinterpret_cast<const char8_t*>(p.data()), p.size()));
}

} // namespace

struct HotReloader::Impl {
    Options options;
    mutable std::mutex mutex;
    std::condition_variable_any wake;
    std::condition_variable idle; ///< signalled when a build finishes (remove_group waits)
    std::map<std::string, File> files; ///< by file key
    std::map<std::string, Node> nodes;
    std::map<std::string, Group> groups;
    std::deque<Ready> ready;
    std::atomic<bool> has_ready{false};
    std::string building; ///< group whose builder runs right now
    Stats stats;
    std::jthread worker; ///< last member: stops before the data goes away

    /// Nodes reaching one of `changed` (file keys), dependencies before dependents.
    std::vector<std::string> affected(const std::set<std::string>& changed) const {
        std::map<std::string, std::vector<std::string>> dependents;
        for (const auto& [id, node] : nodes) {
            for (const auto& d : node.deps) dependents[d].push_back(id);
        }
        std::vector<std::string> order; // reverse postorder of the dependent graph
        std::set<std::string> seen;
        const auto visit = [&](const auto& self, const std::string& key) -> void {
            const auto it = dependents.find(key);
            if (it == dependents.end()) return;
            for (const auto& id : it->second) {
                if (!seen.insert(id).second) continue; // also stops a cycle
                self(self, "node:" + id);
                order.push_back(id);
            }
        };
        for (const auto& key : changed) visit(visit, key);
        std::ranges::reverse(order);
        return order;
    }

    /// Whether a node of a currently failing group depends on the file (mutex held).
    bool broken(const std::string& key) const {
        return std::ranges::any_of(nodes, [&](const auto& n) {
            const auto g = groups.find(n.second.group);
            return g != groups.end() && !g->second.error.empty() && g->second.dirty.contains(n.first) &&
                   std::ranges::find(n.second.deps, key) != n.second.deps.end();
        });
    }

    /// Stats every file; returns the keys that settled with new content.
    std::set<std::string> scan() {
        std::vector<std::pair<std::string, Stamp>> snapshot;
        {
            std::scoped_lock lock(mutex);
            snapshot.reserve(files.size());
            for (const auto& [key, file] : files) snapshot.emplace_back(key, file.stamp);
        }
        std::vector<std::pair<std::string, Stamp>> moved;
        for (const auto& [key, old] : snapshot) {
            const Stamp now = stamp_of(key_path(key));
            if (now != old) moved.emplace_back(key, now);
        }
        const auto now = Clock::now();
        std::vector<std::string> quiet;
        {
            std::scoped_lock lock(mutex);
            for (const auto& [key, stamp] : moved) {
                File& f = files[key];
                if (!f.pending) f.first_seen = now;
                f.stamp = stamp;
                f.pending = true;
                f.last_change = now;
            }
            const auto wait = std::chrono::milliseconds(options.debounce_ms);
            for (const auto& [key, f] : files) {
                if (f.pending && f.stamp.exists && now - f.last_change >= wait) quiet.push_back(key);
            }
        }
        std::set<std::string> changed;
        for (const auto& key : quiet) {
            const auto hash = hash_file(key_path(key));
            if (!hash) continue; // locked: next poll
            std::scoped_lock lock(mutex);
            File& f = files[key];
            f.pending = false;
            // Saving a broken file again, unchanged, retries it (e.g. its missing include exists now).
            if (*hash == f.hash && !broken(key)) {
                ++stats.unchanged_writes;
                continue;
            }
            f.hash = *hash;
            changed.insert(key);
        }
        return changed;
    }

    void schedule(const std::set<std::string>& changed) {
        std::scoped_lock lock(mutex);
        for (const auto& id : affected(changed)) {
            const auto g = groups.find(nodes.at(id).group);
            if (g == groups.end()) continue;
            if (!g->second.scheduled) {
                g->second.since = Clock::time_point::max();
                for (const auto& key : changed) g->second.since = std::min(g->second.since, files[key].first_seen);
            }
            g->second.dirty.insert(id);
            g->second.scheduled = true;
        }
    }

    void build_scheduled() {
        for (;;) {
            Builder builder;
            Ready job;
            {
                std::scoped_lock lock(mutex);
                const auto it = std::ranges::find_if(
                    groups, [](const auto& g) { return g.second.scheduled && !g.second.in_flight; });
                if (it == groups.end()) return;
                Group& g = it->second;
                g.scheduled = false;
                g.in_flight = true;
                // Dependency order over everything still dirty (earlier failures included).
                std::set<std::string> keys;
                for (const auto& id : g.dirty) {
                    if (const auto n = nodes.find(id); n != nodes.end()) keys.insert(n->second.deps.begin(), n->second.deps.end());
                }
                for (const auto& id : affected(keys)) {
                    if (g.dirty.contains(id)) job.ids.push_back(id);
                }
                job.group = it->first;
                job.since = g.since;
                builder = g.builder;
                building = it->first;
            }
            const auto t0 = Clock::now();
            Result<Commit> built = make_error(ErrorCode::Unknown, "builder threw");
            try {
                built = builder(job.ids);
            } catch (const std::exception& e) {
                built = make_error(ErrorCode::Unknown, e.what());
            }
            job.build_ms = std::chrono::duration<f64, std::milli>(Clock::now() - t0).count();
            {
                std::scoped_lock lock(mutex);
                building.clear();
                if (const auto it = groups.find(job.group); it != groups.end()) {
                    if (built) {
                        job.commit = std::move(*built);
                        ready.push_back(std::move(job));
                        has_ready.store(true, std::memory_order_release);
                    } else {
                        fail(it->first, it->second, describe(built.error()));
                    }
                }
            }
            idle.notify_all();
        }
    }

    void fail(const std::string& name, Group& g, std::string message) { // mutex held
        g.in_flight = false;
        g.error = std::move(message);
        ++stats.failures;
        log_warn("Hot reload [" + name + "] failed, keeping the last good version: " + g.error);
    }

    void run(std::stop_token stop) {
        while (!stop.stop_requested()) {
            const auto changed = scan();
            if (!changed.empty()) schedule(changed);
            build_scheduled();
            std::unique_lock lock(mutex);
            wake.wait_for(lock, stop, std::chrono::milliseconds(options.poll_ms), [] { return false; });
        }
    }
};

HotReloader::HotReloader(const Options& options) : impl_(std::make_unique<Impl>()) {
    impl_->options = options;
    impl_->options.debounce_ms = std::clamp(options.debounce_ms, 50u, 150u);
    impl_->options.poll_ms = std::clamp(options.poll_ms, 1u, 1000u);
    impl_->worker = std::jthread([this](std::stop_token stop) { impl_->run(std::move(stop)); });
}

HotReloader::~HotReloader() {
    impl_->worker.request_stop();
    impl_->worker.join();
}

void HotReloader::set_group(const std::string& group, Builder builder) {
    std::scoped_lock lock(impl_->mutex);
    impl_->groups[group].builder = std::move(builder);
}

void HotReloader::set_node(const std::string& id, const std::string& group, std::vector<Dependency> deps) {
    Node node{.group = group, .deps = {}};
    std::vector<std::pair<std::string, File>> fresh;
    for (const auto& d : deps) {
        if (!d.node.empty()) {
            node.deps.push_back("node:" + d.node);
            continue;
        }
        std::string key = file_key(d.file);
        {
            std::scoped_lock lock(impl_->mutex);
            if (impl_->files.contains(key)) {
                node.deps.push_back(std::move(key));
                continue;
            }
        }
        File file;
        file.stamp = stamp_of(key_path(key));
        file.hash = hash_file(key_path(key)).value_or(0);
        fresh.emplace_back(key, file);
        node.deps.push_back(std::move(key));
    }
    std::scoped_lock lock(impl_->mutex);
    for (auto& [key, file] : fresh) impl_->files.emplace(key, file);
    impl_->nodes[id] = std::move(node);
}

bool HotReloader::has_node(const std::string& id) const {
    std::scoped_lock lock(impl_->mutex);
    return impl_->nodes.contains(id);
}

void HotReloader::remove_group(const std::string& group) {
    std::unique_lock lock(impl_->mutex);
    impl_->idle.wait(lock, [&] { return impl_->building != group; });
    std::erase_if(impl_->nodes, [&](const auto& n) { return n.second.group == group; });
    std::erase_if(impl_->ready, [&](const Ready& r) { return r.group == group; });
    impl_->groups.erase(group);
}

usize HotReloader::pump() {
    if (!impl_->has_ready.load(std::memory_order_acquire)) return 0;
    std::deque<Ready> jobs;
    {
        std::scoped_lock lock(impl_->mutex);
        jobs.swap(impl_->ready);
        impl_->has_ready.store(false, std::memory_order_release);
    }
    usize done = 0;
    for (Ready& job : jobs) {
        const auto t0 = Clock::now();
        Result<void> result = make_error(ErrorCode::Unknown, "commit threw");
        try {
            result = job.commit ? job.commit() : Result<void>{};
        } catch (const std::exception& e) {
            result = make_error(ErrorCode::Unknown, e.what());
        }
        const auto t1 = Clock::now();
        std::scoped_lock lock(impl_->mutex);
        const auto it = impl_->groups.find(job.group);
        if (it == impl_->groups.end()) continue;
        if (!result) {
            impl_->fail(it->first, it->second, describe(result.error()));
            continue;
        }
        Group& g = it->second;
        g.in_flight = false;
        g.error.clear();
        for (const auto& id : job.ids) g.dirty.erase(id);
        Stats& s = impl_->stats;
        ++s.reloads;
        s.last_nodes = static_cast<u32>(job.ids.size());
        s.last_build_ms = job.build_ms;
        s.last_commit_ms = std::chrono::duration<f64, std::milli>(t1 - t0).count();
        s.last_latency_ms = std::chrono::duration<f64, std::milli>(t1 - job.since).count();
        log_info(std::format("Hot reload [{}]: {} node(s), build {:.1f} ms, swap {:.1f} ms, {:.0f} ms after the write",
                             job.group, job.ids.size(), s.last_build_ms, s.last_commit_ms, s.last_latency_ms));
        ++done;
    }
    return done;
}

std::vector<Diagnostic> HotReloader::diagnostics() const {
    std::scoped_lock lock(impl_->mutex);
    std::vector<Diagnostic> out;
    for (const auto& [name, g] : impl_->groups) {
        if (!g.error.empty()) out.push_back({name, g.error});
    }
    return out;
}

Stats HotReloader::stats() const {
    std::scoped_lock lock(impl_->mutex);
    return impl_->stats;
}

u32 HotReloader::debounce_ms() const noexcept { return impl_->options.debounce_ms; }

} // namespace yr::hot_reload
