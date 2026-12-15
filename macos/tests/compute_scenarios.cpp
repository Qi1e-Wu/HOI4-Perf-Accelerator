#include "compute.h"
#include "scenarios.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <thread>
#include <vector>

namespace {
using namespace hoi4::fixture;

#define CHECK(x) do { if (!(x)) { \
    std::fprintf(stderr, "line %d: %s\n", __LINE__, #x); std::exit(1); \
} } while (0)

const auto* api = hpa_get_api(HPA_ABI_V1, sizeof(HpaApi));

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
    for (uint32_t r = 0; r < regions; ++r)
        CHECK(std::equal(world.storage[r].expected.begin(), world.storage[r].expected.end(),
                         result.begin() + r * countries));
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

// Exercise the maximum layout. Keeping every country would exceed the
// per-map budget. The newest country should be warm, the oldest evicted.
void eviction(HpaFrame frame) {
    constexpr uint32_t provinces = 65536, areas = 8192;
    std::vector<uint16_t> layout(provinces, UINT16_MAX);
    std::vector<HpaPort> ports(provinces);
    for (uint32_t i = 0; i < provinces; ++i) ports[i] = {uint16_t(i), uint16_t(i % areas)};
    std::vector<HpaZone> zones(areas), out(provinces);
    auto visit = [&](uint32_t country, uint32_t expected) {
        zones.front().supply = int16_t(country);
        zones.back().avoid = int16_t(country + 3);
        HpaSea s{country, areas, provinces, provinces, layout.data(), zones.data(), ports.data()};
        uint32_t change = 0;
        CHECK(api->sea(frame, &s, out.data(), out.size(), &change) == HPA_OK);
        CHECK(change == expected && out.front().supply == int16_t(country));
        CHECK(out.back().avoid == int16_t(country + 3));
    };
    for (uint32_t i = 0; i < 80; ++i) visit(i, HPA_REBUILT);
    visit(79, HPA_UNCHANGED);
    visit(0, HPA_REBUILT);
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
    contention(frame);
    eviction(frame);
    CHECK(api->end(frame) == HPA_OK);
    for (auto id : {Case::A, Case::B, Case::C, Case::D, Case::E}) {
        CHECK(api->begin(&frame) == HPA_OK);
        const auto units = forces(id);
        rail(units, frame);
        sea(units, frame);
        CHECK(api->end(frame) == HPA_OK);
    }
}
