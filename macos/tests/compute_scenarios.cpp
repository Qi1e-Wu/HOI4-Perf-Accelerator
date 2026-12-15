#include "compute.h"
#include "check.hpp"
#include "scenarios.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <random>
#include <thread>
#include <vector>

namespace {
using namespace hoi4::fixture;

const auto* api = hpa_get_api(HPA_ABI_V1, sizeof(HpaApi));

const auto* v2 = reinterpret_cast<const HpaApiV2*>(hpa_get_api(HPA_ABI_V2, sizeof(HpaApiV2)));

void plan(HpaFrame frame, const HpaAir& a, const std::vector<uint8_t>& expected) {
    const uint32_t width = (a.regions + 63) / 64;
    const HpaAirRoster roster{a.countries, a.regions, a.wing_count, a.target_count,
                              a.wings_per_region, a.wings, a.targets};
    std::vector<uint64_t> words(a.countries * width, UINT64_MAX);
    CHECK(v2 && v2->prepare_air(frame, &roster, words.data(), words.size()) == HPA_OK);
    for (uint32_t c = 0; c < a.countries; ++c) {
        for (uint32_t r = 0; r < width * 64; ++r) {
            const auto bit = (words[c * width + r / 64] >> (r % 64)) & 1;
            if (r >= a.regions) {
                CHECK(!bit);
                continue;
            }
            const auto i = r * a.countries + c;
            CHECK((a.flags[i] ? a.flags[i] : bit) == expected[i]);
        }
    }
}

void air(Case id, HpaFrame frame) {
    auto world = make_world(id);
    std::vector<uint32_t> sizes;
    std::vector<HpaWing> wings;
    std::vector<int32_t> targets;
    std::vector<uint8_t> flags;
    for (const auto& row : world.storage) {
        sizes.push_back(row.wings.size());
        flags.insert(flags.end(), row.initial.begin(), row.initial.end());
        for (const auto& w : row.wings) {
            wings.push_back({w.owner, uint32_t(w.targets.size()), w.active, w.output});
            for (auto t : w.targets) targets.push_back(t.id);
        }
    }
    HpaAir input{countries, regions, uint32_t(wings.size()), uint32_t(targets.size()),
                 uint32_t(flags.size()), sizes.data(), wings.data(), targets.data(), flags.data()};
    std::vector<uint8_t> result(flags.size(), 42);
    CHECK(api->air(frame, &input, result.data(), result.size()) == HPA_OK);
    plan(frame, input, result);
    for (uint32_t r = 0; r < regions; ++r)
        CHECK(std::equal(world.storage[r].expected.begin(), world.storage[r].expected.end(),
                         result.begin() + r * countries));
}

void boundaries(HpaFrame f) {
    std::mt19937 rng(789);
    for (uint32_t n : {1, 2, 63, 64, 65, 511, 512, 513, 4095, 4096}) {
        // A full region must still consume its targets before the next one.
        const uint32_t sizes[]{33, 0, 41, 2};
        std::vector<uint8_t> flags(4 * n), result(flags.size(), 73);
        std::fill_n(flags.begin(), n, 9);
        std::vector<uint8_t> expected(flags);
        std::vector<int32_t> targets;
        std::vector<HpaWing> wings;
        for (uint32_t r = 0; r < 4; ++r) {
            std::vector<bool> touched(n);
            for (uint32_t w = 0; w < sizes[r]; ++w) {
                const HpaWing wing{int32_t(rng() % n), uint32_t(rng() % 257),
                                   uint8_t(rng() % 2), uint8_t(rng() % 2)};
                wings.push_back(wing);
                for (uint32_t t = 0; t < wing.target_count; ++t) {
                    const int32_t id = t == 0 ? int32_t(n - 1) : int32_t(rng() % (n + 2)) - 1;
                    targets.push_back(id);
                    if (!wing.active || id < 0 || uint32_t(id) >= n || id == wing.owner ||
                        touched[id]) continue;
                    if (!expected[r * n + id]) expected[r * n + id] = wing.output;
                    touched[id] = true;
                }
            }
        }
        HpaAir input{n, 4, uint32_t(wings.size()), uint32_t(targets.size()), uint32_t(flags.size()),
                     sizes, wings.data(), targets.data(), flags.data()};
        CHECK(api->air(f, &input, result.data(), result.size()) == HPA_OK);
        CHECK(result == expected);
        plan(f, input, expected);
        // A malformed last wing must be rejected even on the no-writes path.
        for (auto& w : wings) w.active = 0;
        wings.back().target_count = UINT32_MAX;
        CHECK(api->air(f, &input, result.data(), result.size()) == HPA_INVALID);
        CHECK(result == expected);
    }
}

void region_boundaries(HpaFrame f) {
    for (uint32_t count : {1, 63, 64, 65, 128, 513, 4096}) {
        constexpr uint32_t n = 67;
        std::vector<uint32_t> sizes(count, 1);
        std::vector<HpaWing> wings(count, {0, 1, 1, 1});
        std::vector<int32_t> targets;
        std::vector<uint8_t> flags(n * count), expected(n * count);
        for (uint32_t r = 0; r < count; ++r) {
            targets.push_back(1 + r % (n - 1));
            expected[r * n + targets.back()] = 1;
        }
        plan(f, {n, count, count, count, n * count, sizes.data(), wings.data(), targets.data(),
                 flags.data()}, expected);
    }
}

// One query per division on a bidirectional line. The oracle is independent
// of the SDK and can also check both sides of a severed link.
void rail(const Forces& units, HpaFrame& frame) {
    constexpr uint32_t nodes = 1024;
    std::vector<HpaLink> links;
    for (uint32_t i = 1; i < nodes; ++i) {
        links.push_back({i - 1, i, 1});
        links.push_back({i, i - 1, 1});
    }
    std::vector<HpaQuery> queries;
    for (const auto& u : units.divisions) queries.push_back({u.member * 48, u.area * 32});
    CHECK(queries.size() == 2500);
    std::vector<HpaDistance> result(queries.size());
    HpaRail input{nodes, uint32_t(links.size()), uint32_t(queries.size()), links.data(),
                  queries.data()};
    for (uint32_t tick = 0; tick < 4; ++tick) {
        CHECK(api->advance(frame, &frame) == HPA_OK);
        if (tick == 3) {
            links[1022].to = 511;
            links[1023].to = 512;
        }
        HpaRailStats stats{};
        CHECK(api->rail(frame, &input, result.data(), result.size(), &stats) == HPA_OK);
        CHECK(stats.searches <= participants && stats.row_bytes <= (64u << 20));
        if (tick == 2) CHECK(stats.reused_queries == result.size());
        if (tick == 3) CHECK(stats.invalidated == participants);
        for (uint32_t i = 0; i < result.size(); ++i) {
            const auto q = queries[i];
            const bool blocked = tick == 3 && q.from / 512 != q.to / 512;
            const auto distance = std::abs(int(q.from) - int(q.to));
            CHECK(result[i].cost == (blocked ? -1 : distance));
            CHECK(result[i].hops == uint32_t(blocked ? 0 : distance));
        }
    }
}

void sea(const Forces& units, HpaFrame& frame) {
    std::array<std::array<HpaZone, 12>, participants> zones{};
    for (const auto& ship : units.ships) ++zones[ship.member][ship.area].supply;
    std::vector<uint16_t> layout(15000, UINT16_MAX);
    for (uint32_t p = 0; p < 5000; ++p) layout[p] = p % 12;
    std::vector<HpaZone> result(layout.size());
    for (uint32_t tick = 0; tick < 4; ++tick) {
        CHECK(api->advance(frame, &frame) == HPA_OK);
        if (tick == 2) ++zones[7][0].avoid;
        if (tick == 3) layout[0] = 1; // Same address, different map.
        uint32_t hits = 0;
        for (uint32_t m = 0; m < participants; ++m) {
            HpaPort port{uint16_t(5000 + m), uint16_t(m % 12)};
            HpaSea input{country(m), 12, uint32_t(layout.size()), 1, layout.data(),
                         zones[m].data(), &port};
            uint32_t change = 0;
            CHECK(api->sea(frame, &input, result.data(), result.size(), &change) == HPA_OK);
            for (uint32_t p = 0; p < layout.size(); ++p) {
                const auto region = p == port.province ? port.region : layout[p];
                const auto expected = region == UINT16_MAX ? HpaZone{-1, -1} : zones[m][region];
                CHECK(result[p].supply == expected.supply && result[p].avoid == expected.avoid);
            }
            hits += change == HPA_UNCHANGED;
        }
        std::fprintf(stderr, "ships=%zu tick=%u unchanged=%u/%u\n",
                     units.ships.size(), tick, hits, participants);
        CHECK(hits == (tick == 1 ? participants : tick == 2 ? participants - 1 : 0));
    }
}

void contention(HpaFrame frame) {
    auto worker = [frame] {
        const uint32_t empty = 0;
        const uint8_t flag = 7;
        HpaAir a{1, 1, 0, 0, 1, &empty, nullptr, nullptr, &flag};
        for (unsigned i = 0; i < 5000; ++i) {
            uint8_t out = 12;
            const auto status = api->air(frame, &a, &out, 1);
            CHECK((status == HPA_OK && out == flag) || (status == HPA_BUSY && out == 12));
        }
    };
    std::array<std::thread, 4> threads;
    for (auto& t : threads) t = std::thread(worker);
    for (auto& t : threads) t.join();
}
} // namespace

int main() {
    HpaFrame frame{};
    CHECK(api && api->begin(&frame) == HPA_OK);
    for (auto s : scenarios) air(s.id, frame);
    boundaries(frame);
    region_boundaries(frame);
    contention(frame);
    CHECK(api->end(frame) == HPA_OK);
    for (auto id : {Case::A, Case::B, Case::C, Case::D, Case::E}) {
        CHECK(api->begin(&frame) == HPA_OK);
        const auto units = forces(id);
        rail(units, frame);
        sea(units, frame);
        CHECK(api->end(frame) == HPA_OK);
    }
}
