#pragma once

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

// One complete, isolated update. Inputs must be stable for the entire call.
// Flags must be disjoint, with no observers until the update finishes.
// Returns false without writing flags on invalid dimensions or step.
[[nodiscard]] bool update(std::span<const Region> regions, std::uint32_t countries,
                          std::uint32_t step, Path path = Path::mask64,
                          std::size_t snapshot_budget = max_snapshot_bytes);
} // namespace hoi4::air
