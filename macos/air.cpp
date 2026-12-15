#include "air.hpp"
#include "bit_matrix.h"

#include <algorithm>
#include <array>
#include <bit>
#include <limits>
#include <new>
#include <stdexcept>

namespace hoi4::air {
namespace {
using Regions = std::span<const Region>;
using std::uint32_t;
using std::uint64_t;

// Same 64-country grouping and loop order as DetourStrategicAirHourlyUpdate.
void mask64(Regions regions, uint32_t first, uint32_t end) {
    while (first < end) {
        const auto count = std::min(64u, end - first);
        for (const auto& region : regions) {
            if (region.wings.empty()) continue;
            uint64_t pending = 0;
            for (uint32_t i = 0; i < count; ++i)
                if (!region.flag(first + i)) pending |= uint64_t{1} << i;
            if (!pending) continue;
            for (const auto& wing : region.wings) {
                if (!wing.active) continue;
                for (const auto& t : wing.targets) {
                    const auto rel = static_cast<uint32_t>(t.id) - first;
                    if (rel >= count || t.id == wing.owner) continue;
                    const auto bit = uint64_t{1} << rel;
                    if (!(pending & bit)) continue;
                    region.flag(first + rel) = wing.output;
                    pending &= ~bit;
                    if (!pending) break;
                }
                if (!pending) break;
            }
        }
        first += count;
    }
}

// Called only with a zeroed mask covering [first, first + count).
inline bool first_match(uint64_t* seen, uint32_t first, uint32_t count,
                        std::int32_t owner, std::int32_t id) noexcept {
    const auto rel = static_cast<uint32_t>(id) - first;
    if (rel >= count || id == owner) return false;
    auto& word = seen[rel / 64];
    const auto bit = uint64_t{1} << (rel % 64);
    if (word & bit) return false;
    word |= bit; // The first match wins even if its output is zero.
    return true;
}

// Avoid reading every strided flag when relatively few countries are targeted.
template<bool CheckFull = false>
void by_target(Regions regions, uint32_t first, uint32_t end) {
    while (first < end) {
        const auto count = std::min(512u, end - first);
        for (const auto& region : regions) {
            if (region.wings.empty()) continue;
            if constexpr (CheckFull) {
                // Sampling selects the check, never the result. Skipping a
                // region requires verifying every flag in this actual range.
                uint32_t i = 0;
                while (i < count && region.flag(first + i)) ++i;
                if (i == count) continue;
            }
            std::array<uint64_t, 8> seen{};
            for (const auto& wing : region.wings) {
                if (!wing.active) continue;
                for (const auto& t : wing.targets) {
                    if (first_match(seen.data(), first, count, wing.owner, t.id) &&
                        wing.output && !region.flag(t.id)) region.flag(t.id) = 1;
                }
            }
        }
        first += count;
    }
}

// With mostly prefilled flags, the baseline can skip entire target scans.
// A sample only selects an equivalent algorithm, never skips an update.
bool mostly_filled(Regions regions, uint32_t countries) {
    unsigned filled = 0;
    constexpr unsigned samples = 16;
    for (unsigned i = 0; i < samples; ++i) {
        const auto& region = regions[i * regions.size() / samples];
        const auto id = (uint64_t{i} * 7 % samples) * countries / samples;
        if (region.flag(id)) ++filled;
        if (i + 1 - filled > 2) return false;
    }
    return true;
}

// Transpose once per update. Each worker range can then read just its rows.
// Scratch storage dies with the phase, including on same-address save reloads.
void snapshot(Regions regions, uint32_t countries, uint32_t step) {
    eng::algo::BitMatrix writes(countries, regions.size());
    eng::algo::BitMatrix seen(1, countries);
    for (std::size_t r = 0; r < regions.size(); ++r) {
        seen.ClearAll();
        for (const auto& wing : regions[r].wings) {
            if (!wing.active) continue;
            for (const auto& t : wing.targets) {
                const auto id = static_cast<uint32_t>(t.id);
                if (id >= countries || t.id == wing.owner || seen.TestUnchecked(0, id)) continue;
                seen.Set(0, id);
                if (wing.output) writes.Set(id, r);
            }
        }
    }
    for (uint32_t first = 0; first < countries;) {
        const auto end = first + std::min(step, countries - first);
        for (auto id = first; id < end; ++id) {
            const auto* row = writes.RowWords(id);
            for (std::size_t w = 0; w < writes.WordsPerRow(); ++w) {
                for (auto bits = row[w]; bits; bits &= bits - 1) {
                    auto& flag = regions[w * 64 + std::countr_zero(bits)].flag(id);
                    if (!flag) flag = 1;
                }
            }
        }
        first = end;
    }
}

bool valid(const FlatRoster& input, uint32_t countries, bool& has_writes) noexcept {
    if (!countries || countries > max_flat_countries || input.wing_counts.empty()) return false;
    // Validate every partition, including inactive wings, before the first
    // store. There are no allocations or other fallible operations after this.
    auto pending = input.wings.size();
    for (auto count : input.wing_counts) {
        if (count > pending) return false;
        pending -= count;
    }
    if (pending) return false;
    pending = input.targets.size();
    has_writes = false;
    for (const auto& w : input.wings) {
        if (w.target_count > pending || w.active > 1 || w.output > 1) return false;
        pending -= w.target_count;
        has_writes |= w.active && w.output && w.target_count;
    }
    return !pending;
}

// The ordered target pass is shared by the V1 flag update and the V2 plan.
// With no initial flags the plan must consider every non-empty region.
template<class Record>
void matches(const FlatRoster& input, uint32_t countries, std::span<const std::uint8_t> flags,
             Record record) noexcept {
    std::array<uint64_t, (max_flat_countries + 63) / 64> seen;
    std::size_t wing = 0, offset = 0;
    for (std::size_t r = 0; r < input.wing_counts.size(); ++r) {
        const auto count = input.wing_counts[r];
        if (!count) continue;
        bool full = false;
        if (!flags.empty() && count >= 32) {
            const auto row = flags.subspan(r * countries, countries);
            full = std::ranges::find(row, 0) == row.end();
        }
        std::fill_n(seen.begin(), (countries + 63) / 64, uint64_t{0});
        for (uint32_t i = 0; i < count; ++i) {
            const auto& w = input.wings[wing++];
            if (w.active && !full) {
                for (auto id : input.targets.subspan(offset, w.target_count))
                    if (first_match(seen.data(), 0, countries, w.owner, id) && w.output)
                        record(r, static_cast<uint32_t>(id));
            }
            offset += w.target_count;
        }
    }
}
} // namespace

bool update_flat(const FlatRoster& input, uint32_t countries,
                 std::span<const std::uint8_t> flags, std::span<std::uint8_t> output) noexcept {
    bool has_writes;
    if (!valid(input, countries, has_writes) || flags.size() != output.size() ||
        output.size() % countries || input.wing_counts.size() != output.size() / countries)
        return false;
    std::copy(flags.begin(), flags.end(), output.begin());
    if (has_writes) matches(input, countries, flags, [&](std::size_t r, uint32_t c) {
        auto& flag = output[r * countries + c];
        if (!flag) flag = 1;
    });
    return true;
}

bool prepare_flat(const FlatRoster& input, uint32_t countries,
                  std::span<std::uint64_t> words) noexcept {
    bool has_writes;
    if (!valid(input, countries, has_writes)) return false;
    const auto stride = (input.wing_counts.size() - 1) / 64 + 1;
    if (words.size() % countries || words.size() / countries != stride) return false;
    std::ranges::fill(words, uint64_t{0});
    if (has_writes) matches(input, countries, {}, [&](std::size_t r, uint32_t c) {
        words[c * stride + r / 64] |= uint64_t{1} << (r % 64);
    });
    return true;
}

bool update(Regions regions, uint32_t countries, uint32_t step, Path path,
            std::size_t snapshot_budget) {
    if (!step || countries > std::numeric_limits<std::int32_t>::max()) return false;
    if (!countries || regions.empty()) return true;
    std::size_t max_wings = 0;
    for (const auto& r : regions) {
        if (!r.stride || r.flags.empty() || (r.flags.size() - 1) / r.stride < countries - 1)
            return false;
        max_wings = std::max(max_wings, r.wings.size());
    }
    if (!max_wings) return true;
    if (path == Path::phase) {
        // All country indices belong to this call. Coalesce small claims and
        // consume each wing list once per 512 countries, with no output matrix.
        if (max_wings >= 32 && mostly_filled(regions, countries))
            by_target<true>(regions, 0, countries);
        else
            by_target(regions, 0, countries);
        return true;
    }
    if (path == Path::snapshot && !snapshot_fits(countries, regions.size(), snapshot_budget))
        path = Path::mask64;
    if ((path == Path::snapshot || (path == Path::adaptive && step > 8)) &&
        mostly_filled(regions, countries))
        path = Path::mask64;
    if (path == Path::snapshot) {
        // Both matrices are allocated before any output is touched.
        try {
            snapshot(regions, countries, step);
            return true;
        } catch (const std::bad_alloc&) {
            path = Path::mask64;
        } catch (const std::length_error&) {
            path = Path::mask64;
        }
    }

    // Decide before entering the region loop. Small and dense ranges share
    // the exact same baseline function, including a short final range.
    for (uint32_t first = 0; first < countries;) {
        const auto count = std::min(step, countries - first);
        if (path == Path::adaptive && count > 8 && (count > 64 || max_wings < (count + 1) / 2))
            by_target(regions, first, first + count);
        else
            mask64(regions, first, first + count);
        first += count;
    }
    return true;
}
} // namespace hoi4::air
