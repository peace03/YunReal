#include "internal.hpp"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>

namespace yr::crash {
namespace {

constexpr std::size_t kSlots = 1024;
constexpr std::size_t kSlotBytes = 192;

// Plain text in static memory: readable in a minidump without any tool of ours.
std::array<char, kSlots * kSlotBytes> g_ring{};
std::atomic<unsigned long long> g_next{0};

} // namespace

void record(std::string_view line) noexcept {
    static const auto start = std::chrono::steady_clock::now();
    const auto seq = g_next.fetch_add(1, std::memory_order_relaxed);
    char* slot = g_ring.data() + (seq % kSlots) * kSlotBytes;
    std::memset(slot, ' ', kSlotBytes);
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
    const int head = std::snprintf(slot, 48, "#%llu +%lldms ", seq, static_cast<long long>(ms));
    if (head > 0) {
        const std::size_t room = kSlotBytes - static_cast<std::size_t>(head) - 1;
        const std::size_t n = line.size() < room ? line.size() : room;
        for (std::size_t i = 0; i < n; ++i) {
            const char c = line[i];
            slot[static_cast<std::size_t>(head) + i] = (c == '\n' || c == '\r' || c == '\0') ? ' ' : c;
        }
    }
    slot[kSlotBytes - 1] = '\n';
}

std::string flight_snapshot() {
    const auto end = g_next.load(std::memory_order_relaxed);
    std::string out;
    for (auto seq = end > kSlots ? end - kSlots : 0; seq < end; ++seq) {
        std::string_view slot(g_ring.data() + (seq % kSlots) * kSlotBytes, kSlotBytes - 1);
        slot = slot.substr(0, slot.find_last_not_of(' ') + 1);
        out.append(slot);
        out.push_back('\n');
    }
    return out;
}

namespace detail {
const char* flight_data() noexcept { return g_ring.data(); }
std::size_t flight_size() noexcept { return g_ring.size(); }
} // namespace detail

} // namespace yr::crash
