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

// One complete, isolated update. Inputs must be stable for the entire call.
// Flags must be disjoint, with no observers until the update finishes.
// Returns false without writing flags on invalid dimensions or step.
[[nodiscard]] bool update(std::span<const Region> regions, std::uint32_t countries,
                          std::uint32_t step, Path path = Path::mask64);
} // namespace hoi4::air
