#pragma once

#include "native/values.h"
#include <cstddef>
#include <cstdint>
#include <span>

namespace hoi4::air {
// Inputs are decoded values, independent of the game's object layout.
struct Target {
    std::int32_t id;
    std::uint32_t payload = 0;
};
struct Wing {
    std::int32_t owner;
    bool active;
    bool output;
    std::span<const Target> targets;
};
struct Region {
    std::span<const Wing> wings;
    std::span<std::uint8_t> flags; // begins at country 0's flag
    std::size_t stride = 1;
    std::uint8_t& flag(std::size_t id) const { return flags[id * stride]; }
};

// With mostly prefilled flags, the baseline can skip entire target scans.
// A sample only selects an equivalent algorithm, never skips an update.
// Both dimensions must be nonzero and all regions readable.
inline bool mostly_filled(std::span<const Region> regions, std::uint32_t countries) noexcept {
    unsigned filled = 0;
    constexpr unsigned samples = 16;
    for (unsigned i = 0; i < samples; ++i) {
        const auto& region = regions[i * regions.size() / samples];
        const auto id = (std::uint64_t{i} * 7 % samples) * countries / samples;
        if (region.flag(id)) ++filled;
        if (i + 1 - filled > 2) return false;
    }
    return true;
}

// phase consumes the full country range without reconstructing worker batches.
// Only suitable for exclusive ownership of a complete update, not a worker callback.
enum class Path { mask64, adaptive, snapshot, phase };

// Count both SDK matrices before allocating. Each row rounds up to a whole
// 64-bit word. Division keeps the test valid even for extreme input sizes.
inline constexpr std::size_t max_snapshot_bytes = 16u << 20;

[[nodiscard]] constexpr bool snapshot_fits(std::uint32_t countries, std::size_t regions,
                                           std::size_t budget = max_snapshot_bytes) {
    if (!countries || !regions) return true;
    const auto available = (budget < max_snapshot_bytes ? budget : max_snapshot_bytes)
                           / sizeof(std::uint64_t);
    const auto seen = (countries - 1) / 64 + 1;
    const auto per_country = (regions - 1) / 64 + 1;
    return seen <= available && per_country <= (available - seen) / countries;
}

// Already flattened by a cooperating caller. Region and wing counts partition
// the next array. All input spans and the output must remain disjoint and stable.
inline constexpr std::uint32_t max_flat_countries = 4096;
struct FlatRoster {
    std::span<const std::uint32_t> wing_counts;
    std::span<const HpaWing> wings;
    std::span<const std::int32_t> targets;
};
[[nodiscard]] bool update_flat(const FlatRoster& input, std::uint32_t countries,
                               std::span<const std::uint8_t> flags,
                               std::span<std::uint8_t> output) noexcept;
[[nodiscard]] bool prepare_flat(const FlatRoster& input, std::uint32_t countries,
                                std::span<std::uint64_t> words) noexcept;

// One complete, isolated update. Inputs must be stable for the entire call.
// Flags must be disjoint, with no observers until the update finishes.
// Returns false without writing flags on invalid dimensions or step.
[[nodiscard]] bool update(std::span<const Region> regions, std::uint32_t countries,
                          std::uint32_t step, Path path = Path::mask64,
                          std::size_t snapshot_budget = max_snapshot_bytes);
} // namespace hoi4::air
