#include "air_snapshot.hpp"

#include <algorithm>
#include <cstring>

namespace hoi4::native {
namespace {
bool readable(const air::Region& row, uint32_t countries) noexcept {
    return row.stride && !row.flags.empty() &&
           (row.flags.size() - 1) / row.stride >= countries - 1;
}
} // namespace

int32_t AirSnapshot::try_prepare(const HpaAirAdapter& api, HpaFrame stamp, Rows rows,
                                 uint32_t countries, uint32_t step) {
    if (!step) {
        stamp_ = {};
        return HPA_INVALID;
    }
    const auto status = copy(stamp, rows, countries, step);
    if (status != HPA_OK) return status;
    const auto in = input();
    const auto rc = api.prepare(stamp, &in, step);
    if (rc != HPA_OK) stamp_ = {};
    return rc;
}

int32_t AirSnapshot::capture(HpaFrame stamp, Rows rows, uint32_t countries) noexcept {
    return copy(stamp, rows, countries, 0);
}

int32_t AirSnapshot::copy(HpaFrame stamp, Rows rows, uint32_t countries, uint32_t step) noexcept {
    stamp_ = {};
    if (!stamp.session || !stamp.revision || !countries || rows.empty()) return HPA_INVALID;
    if (countries > HPA_AIR_COUNTRIES || rows.size() > HPA_AIR_REGIONS) return HPA_LIMIT;
    uint32_t wings = 0, targets = 0, active_targets = 0;
    bool possible = false;
    for (const auto& row : rows) {
        if (!readable(row, countries)) return HPA_INVALID;
        if (row.wings.size() > HPA_AIR_WINGS - wings) return HPA_LIMIT;
        wings += row.wings.size();
    }
    const auto group = std::min(step, 64u);
    if (step && (!wings || countries < 4 * group || air::mostly_filled(rows, countries)))
        return HPA_AIR_PREFER_ORIGINAL;
    for (const auto& row : rows) {
        for (const auto& w : row.wings) {
            if (w.targets.size() > HPA_AIR_TARGETS - targets) return HPA_LIMIT;
            targets += w.targets.size();
            if (w.active) {
                active_targets += w.targets.size();
                possible |= w.output && !w.targets.empty();
            }
        }
    }
    if (step) {
        // Empirical crossover for the decoded fixtures. A mask64 worker
        // scans each wing list again for every group of up to 64 countries.
        // Demand multiple groups and at least four visits per flag before
        // paying to gather and recheck the entire strided table.
        if (!possible || active_targets < 4 * group * rows.size())
            return HPA_AIR_PREFER_ORIGINAL;
    }
    try {
        // Size the output once. Keep the allocation across phases.
        sizes_.reserve(rows.size());
        wings_.reserve(wings);
        targets_.reserve(targets);
        flags_.reserve(rows.size() * countries);
        sizes_.resize(rows.size());
        wings_.resize(wings);
        targets_.resize(targets);
        flags_.resize(rows.size() * countries);
        uint32_t r = 0, wing = 0, target = 0;
        for (const auto& row : rows) {
            sizes_[r] = row.wings.size();
            for (const auto& w : row.wings) {
                wings_[wing++] = {w.owner, uint32_t(w.targets.size()), w.active, w.output};
                for (const auto t : w.targets) targets_[target++] = t.id;
            }
            auto* dst = flags_.data() + r++ * countries;
            if (row.stride == 1)
                std::copy_n(row.flags.data(), countries, dst);
            else
                for (uint32_t c = 0; c < countries; ++c) dst[c] = row.flag(c);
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
        const auto* flags = source.flags_.data();
        uint8_t invalid = 0;
        for (uint32_t i = 0; i < source.flags_.size(); ++i)
            invalid |= flags[i] ? result[i] != flags[i] : result[i] > 1;
        if (invalid) return 0;
        // In sparse wars most groups of eight flags are untouched.
        for (const auto& row : dst.rows) {
            uint32_t c = 0;
            for (; c + 8 <= countries; c += 8) {
                if (!std::memcmp(flags + c, result + c, 8)) continue;
                for (uint32_t j = c; j < c + 8; ++j)
                    if (flags[j] != result[j]) row.flag(j) = 1;
            }
            for (; c < countries; ++c)
                if (flags[c] != result[c]) row.flag(c) = 1;
            flags += countries;
            result += countries;
        }
        return 1;
    }, &destination);
}
} // namespace hoi4::native
