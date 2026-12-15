#include "naval.hpp"
#include <algorithm>
#include <stdexcept>
#include <utility>

namespace hoi4::naval {
Layout::Layout(std::span<const uint16_t> layout, uint16_t regions) {
    if (!regions || regions > 8192 || layout.empty() || layout.size() > 65536)
        throw std::invalid_argument("invalid naval layout size");
    members_.resize(regions);
    port_slot_.resize(layout.size());
    for (std::size_t i = 0; i < layout.size(); ++i) {
        const auto r = layout[i];
        if (r == land)
            port_slot_[i] = 1;
        else if (r < regions)
            members_[r].push_back(static_cast<uint16_t>(i));
        else
            throw std::invalid_argument("invalid sea region");
    }
}

Projection::Projection(std::span<const uint16_t> layout, uint16_t regions)
    : Projection(std::make_shared<const Layout>(layout, regions)) {}

Projection::Projection(std::shared_ptr<const Layout> layout) : layout_(std::move(layout)) {
    if (!layout_) throw std::invalid_argument("missing naval layout");
    last_.resize(layout_->members_.size());
    values_.resize(layout_->port_slot_.size(), no_zone);
}

Change Projection::update(std::uint64_t session, std::span<const Zone> regions,
                          std::span<const Port> ports) {
    const bool rebuild = !valid_ || session_ != session;
    if (!rebuild && std::ranges::equal(regions, last_) && std::ranges::equal(ports, ports_))
        return Change::unchanged;

    // Invalid inputs must not expose a stale map. The next valid call rebuilds.
    valid_ = false;
    if (regions.size() != last_.size() || ports.size() > values_.size())
        return Change::invalid;
    const bool new_ports = rebuild || !std::ranges::equal(ports, ports_);
    if (new_ports) {
        // Reject duplicates and mappings to sea provinces before any writes.
        auto available = layout_->port_slot_;
        for (auto port : ports) {
            if (port.province >= values_.size() || port.region >= regions.size() ||
                !available[port.province])
                return Change::invalid;
            available[port.province] = 0;
        }
        std::vector<Port> replacement(ports.begin(), ports.end());
        for (auto port : ports_) values_[port.province] = no_zone;
        ports_.swap(replacement);
    }
    for (std::size_t r = 0; r < regions.size(); ++r) {
        if (!rebuild && regions[r] == last_[r]) continue;
        for (auto province : layout_->members_[r]) values_[province] = regions[r];
        last_[r] = regions[r];
    }
    // A lost port has already been cleared even if no sea regions changed.
    for (auto port : ports_) values_[port.province] = regions[port.region];
    session_ = session;
    valid_ = true;
    return rebuild ? Change::rebuilt : Change::updated;
}
} // namespace hoi4::naval
