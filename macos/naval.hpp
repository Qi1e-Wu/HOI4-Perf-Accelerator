#pragma once

#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace hoi4::naval {
using std::uint16_t;
constexpr uint16_t land = UINT16_MAX;

struct Zone {
    std::int16_t supply = -1, avoid = -1;
    bool operator==(const Zone&) const = default;
};
struct Port {
    uint16_t province, region;
    bool operator==(const Port&) const = default;
};
enum class Change { invalid, rebuilt, updated, unchanged };

// Immutable across countries on one map. No source buffers are retained.
class Layout {
    friend class Projection;
    std::vector<std::vector<uint16_t>> members_;
    std::vector<std::uint8_t> port_slot_;

  public:
    Layout(std::span<const uint16_t> layout, uint16_t regions);
};

// One owner per country. The layout is fixed for the lifetime of this object.
// Supply and avoidance have been calculated by the caller before this stage.
class Projection {
    std::shared_ptr<const Layout> layout_;
    std::vector<Zone> values_, last_;
    std::vector<Port> ports_;
    std::uint64_t session_ = 0;
    bool valid_ = false;

  public:
    explicit Projection(std::shared_ptr<const Layout> layout);
    Projection(std::span<const uint16_t> layout, uint16_t regions);
    [[nodiscard]] Change update(std::uint64_t session, std::span<const Zone> regions,
                                std::span<const Port> ports);
    // Read only after a successful update, until the next update or reset.
    std::span<const Zone> view() const { return valid_ ? values_ : std::span<const Zone>{}; }
    void reset() noexcept { valid_ = false; }
};
} // namespace hoi4::naval
