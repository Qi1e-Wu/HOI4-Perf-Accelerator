#include "air_snapshot.hpp"

namespace hoi4::native {
namespace {
bool readable(const air::Region& row, uint32_t countries) noexcept {
    return row.stride && !row.flags.empty() &&
           (row.flags.size() - 1) / row.stride >= countries - 1;
}
} // namespace

int32_t AirSnapshot::capture(HpaFrame stamp, Rows rows, uint32_t countries) noexcept {
    stamp_ = {};
    if (!stamp.session || !stamp.revision || !countries || rows.empty()) return HPA_INVALID;
    if (countries > HPA_AIR_COUNTRIES || rows.size() > HPA_AIR_REGIONS) return HPA_LIMIT;
    uint32_t wings = 0, targets = 0;
    for (const auto& row : rows) {
        if (!readable(row, countries)) return HPA_INVALID;
        if (row.wings.size() > HPA_AIR_WINGS - wings) return HPA_LIMIT;
        wings += row.wings.size();
        for (const auto& w : row.wings) {
            if (w.targets.size() > HPA_AIR_TARGETS - targets) return HPA_LIMIT;
            targets += w.targets.size();
        }
    }
    try {
        sizes_.clear();
        wings_.clear();
        targets_.clear();
        flags_.clear();
        sizes_.reserve(rows.size());
        wings_.reserve(wings);
        targets_.reserve(targets);
        flags_.reserve(rows.size() * countries);
        for (const auto& row : rows) {
            sizes_.push_back(row.wings.size());
            for (const auto& w : row.wings) {
                wings_.push_back({w.owner, uint32_t(w.targets.size()), w.active, w.output});
                for (const auto t : w.targets) targets_.push_back(t.id);
            }
            for (uint32_t c = 0; c < countries; ++c) flags_.push_back(row.flag(c));
        }
    } catch (...) {
        return HPA_UNAVAILABLE;
    }
    countries_ = countries;
    stamp_ = stamp;
    return HPA_OK;
}

HpaAir AirSnapshot::input() const noexcept {
    if (!stamp_.session) return {};
    return {countries_, uint32_t(sizes_.size()), uint32_t(wings_.size()),
            uint32_t(targets_.size()), uint32_t(flags_.size()), sizes_.data(), wings_.data(),
            targets_.data(), flags_.data()};
}

bool AirSnapshot::unchanged(Rows rows) const noexcept {
    if (rows.size() != sizes_.size()) return false;
    uint32_t wing = 0, target = 0, flag = 0;
    for (uint32_t r = 0; r < rows.size(); ++r) {
        const auto& row = rows[r];
        if (row.wings.size() != sizes_[r] || !readable(row, countries_)) return false;
        for (const auto& w : row.wings) {
            const auto& old = wings_[wing++];
            if (w.owner != old.owner || w.active != old.active || w.output != old.output ||
                w.targets.size() != old.target_count) return false;
            for (const auto t : w.targets)
                if (t.id != targets_[target++]) return false;
        }
        for (uint32_t c = 0; c < countries_; ++c)
            if (row.flag(c) != flags_[flag++]) return false;
    }
    return true;
}

int32_t AirSnapshot::publish(const HpaAirAdapter& api, HpaFrame current, Rows rows) const {
    if (!stamp_.session) return HPA_STALE;
    struct Destination {
        const AirSnapshot& snapshot;
        HpaFrame current;
        Rows rows;
    } destination{*this, current, rows};
    return api.publish(stamp_, [](void* data, HpaFrame stamp, const uint8_t* result,
                                  uint32_t countries, uint32_t regions) -> int32_t {
        const auto& dst = *static_cast<const Destination*>(data);
        const auto& source = dst.snapshot;
        if (dst.current.session != stamp.session || dst.current.revision != stamp.revision ||
            countries != source.countries_ || regions != dst.rows.size() ||
            !source.unchanged(dst.rows)) return 0;
        // Only zero-to-one transitions are legal. Validate the whole offer
        // before publishing even its first changed flag.
        for (uint32_t i = 0; i < source.flags_.size(); ++i) {
            const auto initial = source.flags_[i];
            if (initial != result[i] && (initial || result[i] != 1)) return 0;
        }
        for (uint32_t i = 0; i < source.flags_.size(); ++i)
            if (source.flags_[i] != result[i]) dst.rows[i / countries].flag(i % countries) = 1;
        return 1;
    }, &destination);
}
} // namespace hoi4::native
