#include "yunreal/core/rng.hpp"

namespace yr {

namespace {

inline u64 splitmix64(u64& x) noexcept {
    u64 z = (x += 0x9e3779b97f4a7c15ULL);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
    return z ^ (z >> 31);
}

inline u64 rotl(const u64 x, int k) noexcept {
    return (x << k) | (x >> (64 - k));
}

} // namespace

Rng::Rng(u64 seed_value) noexcept {
    seed(seed_value);
}

void Rng::seed(u64 seed_value) noexcept {
    u64 sm_state = seed_value;
    state_[0] = splitmix64(sm_state);
    state_[1] = splitmix64(sm_state);
    state_[2] = splitmix64(sm_state);
    state_[3] = splitmix64(sm_state);
}

u64 Rng::next_u64() noexcept {
    const u64 result = rotl(state_[0] + state_[3], 23) + state_[0];

    const u64 t = state_[1] << 17;

    state_[2] ^= state_[0];
    state_[3] ^= state_[1];
    state_[1] ^= state_[2];
    state_[0] ^= state_[3];

    state_[2] ^= t;

    state_[3] = rotl(state_[3], 45);

    return result;
}

f32 Rng::next_f32() noexcept {
    return static_cast<f32>(next_u64() >> 40) * (1.0f / 16777216.0f);
}

f32 Rng::range_f32(f32 min_val, f32 max_val) noexcept {
    return min_val + (max_val - min_val) * next_f32();
}

} // namespace yr
