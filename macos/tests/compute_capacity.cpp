// Worst supported input sizes held by the caller in a single loaded session.
// This is a memory stress test, not a representative timing workload.
#include "compute.h"
#include "check.hpp"

#include <sys/resource.h>
#include <vector>

namespace {
const auto* api = hpa_get_api(HPA_ABI_V1, sizeof(HpaApi));

void peak(const char* name) {
    rusage usage{};
    CHECK(getrusage(RUSAGE_SELF, &usage) == 0);
    std::printf("%s peak resident memory %.2f MiB\n", name,
                double(usage.ru_maxrss) / (1024 * 1024)); // Darwin reports bytes.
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

struct Air {
    static constexpr uint32_t count = 4096, wing_count = 1u << 18, target_count = 1u << 20;
    std::vector<uint8_t> flags, output;
    std::vector<uint32_t> sizes;
    std::vector<HpaWing> wings;
    std::vector<int32_t> targets;

    Air() : flags(count * count, 0), output(flags.size(), 8), sizes(count, wing_count / count),
            wings(wing_count, HpaWing{1, 4, 1, 1}), targets(target_count, count - 1) {}

    void run(HpaFrame frame) {
        HpaAir in{count, count, wing_count, target_count, count * count, sizes.data(),
                  wings.data(), targets.data(), flags.data()};
        const auto* v2 = reinterpret_cast<const HpaApiV2*>(hpa_get_api(HPA_ABI_V2, sizeof(HpaApiV2)));
        const HpaAirRoster roster{count, count, wing_count, target_count, sizes.data(),
                                  wings.data(), targets.data()};
        std::vector<uint64_t> plan(count * (count / 64), UINT64_MAX);
        CHECK(v2 && v2->prepare_air(frame, &roster, plan.data(), plan.size()) == HPA_OK);
        for (uint32_t i = 0; i < plan.size(); ++i)
            CHECK(plan[i] == (i / (count / 64) == count - 1 ? UINT64_MAX : 0));
        CHECK(api->air(frame, &in, output.data(), output.size()) == HPA_OK);
        for (uint32_t i = 0; i < output.size(); ++i) {
            CHECK(output[i] == (i % count == count - 1));
            CHECK(!flags[i]);
        }
    }
};

struct Rail {
    static constexpr uint32_t nodes = 65536, edges = 1u << 20, requests = 1u << 18;
    std::vector<HpaLink> links;
    std::vector<HpaQuery> queries;
    std::vector<HpaDistance> output;

    Rail() : links(edges), queries(requests), output(requests, HpaDistance{-4, 0}) {
        for (uint32_t i = 0; i < edges; ++i) links[i] = {i % nodes, i % nodes, 1};
    }

    void run(HpaFrame& frame) {
        HpaRail input{nodes, edges, requests, links.data(), queries.data()};
        for (uint32_t round = 0; round < 5; ++round) {
            CHECK(api->advance(frame, &frame) == HPA_OK);
            // Fill the cache, verify hits, evict all rows, then exceed its
            // capacity in one request and require the grouped fallback.
            const uint32_t origins = round == 4 ? 129 : 128;
            const uint32_t base = round == 4 ? 256 : round == 3 ? 128 : 0;
            for (uint32_t i = 0; i < requests; ++i) {
                const auto from = base + i % origins;
                queries[i] = {from, from + i % 2};
            }
            HpaRailStats stats{};
            CHECK(api->rail(frame, &input, output.data(), requests, &stats) == HPA_OK);
            CHECK(stats.searches == (round == 2 ? 0 : origins));
            CHECK(stats.reused_queries == (round == 2 ? requests : 0));
            CHECK(stats.evictions == (round == 3 ? 128 : 0));
            CHECK(stats.row_bytes == (round ? 64u << 20 : 0));
            for (uint32_t i = 0; i < requests; ++i)
                CHECK(output[i].cost == (i % 2 ? -1 : 0) && !output[i].hops);
        }
    }
};
} // namespace

int main() {
    HpaFrame frame{};
    CHECK(api && api->begin(&frame) == HPA_OK);
    Air air;
    Rail rail;
    peak("caller");
    eviction(frame);
    peak("sea");
    rail.run(frame);
    peak("sea+rail");
    air.run(frame);
    peak("sea+rail+air");
    CHECK(api->end(frame) == HPA_OK);
}
