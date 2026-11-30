#pragma once

#include "yunreal/core/types.hpp"

#include <array>

namespace yr {

/// Deterministic SplitMix64 + Xoshiro256++ PRNG for reproducible simulations and tests.
class Rng {
public:
    explicit Rng(u64 seed_value = 42) noexcept;

    void seed(u64 seed_value) noexcept;
    [[nodiscard]] u64 next_u64() noexcept;
    [[nodiscard]] f32 next_f32() noexcept;
    [[nodiscard]] f32 range_f32(f32 min_val, f32 max_val) noexcept;

private:
    std::array<u64, 4> state_{};
};

} // namespace yr
