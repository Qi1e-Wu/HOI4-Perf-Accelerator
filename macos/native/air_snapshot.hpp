#pragma once

#include "air_adapter.h"
#include "../air.hpp"

#include <vector>

namespace hoi4::native {
// Optional C++ bridge for a host providing the project's decoded Region views.
// Reuse one snapshot on the host control thread. Keep it unchanged until the
// phase finishes. Inputs and destinations must be stable, disjoint host data.
class AirSnapshot {
public:
    using Rows = std::span<const air::Region>;

    [[nodiscard]] int32_t capture(HpaFrame stamp, Rows rows, uint32_t countries) noexcept;
    [[nodiscard]] HpaAir input() const noexcept;
    // The caller holds its write barrier for this entire call. No region
    // pointers are retained. Changed sources cause a refusal before any store.
    [[nodiscard]] int32_t publish(const HpaAirAdapter& api, HpaFrame current, Rows rows) const;

private:
    [[nodiscard]] bool unchanged(Rows rows) const noexcept;

    HpaFrame stamp_{};
    uint32_t countries_ = 0;
    std::vector<uint32_t> sizes_;
    std::vector<HpaWing> wings_;
    std::vector<int32_t> targets_;
    std::vector<uint8_t> flags_;
};
} // namespace hoi4::native
