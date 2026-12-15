#include "compute.h"
#include "air.hpp"
#include "naval.hpp"
#include "routes.hpp"

#include <algorithm>
#include <atomic>
#include <optional>
#include <stdexcept>
#include <utility>
#include <vector>

namespace {
using namespace hoi4;

struct SeaMap {
    struct Country {
        uint32_t id;
        naval::Projection projection;
    };

    uint32_t regions;
    std::vector<uint16_t> layout;
    std::shared_ptr<const naval::Layout> index;
    std::vector<Country> countries;
    std::size_t capacity, next = 0;

    explicit SeaMap(const HpaSea& s)
        : regions(s.regions), layout(s.layout, s.layout + s.provinces),
          index(std::make_shared<const naval::Layout>(layout, static_cast<uint16_t>(regions))) {
        // Reserve for the maximum possible port list in each entry. The
        // common layout and single-call scratch are accounted separately.
        const auto bytes = sizeof(Country) + regions * sizeof(naval::Zone) +
                           layout.size() * (sizeof(naval::Zone) + sizeof(naval::Port));
        capacity = std::min<std::size_t>(512, (32u << 20) / bytes);
        countries.reserve(capacity);
    }

    bool matches(const HpaSea& s) const {
        return regions == s.regions && layout.size() == s.provinces &&
               std::equal(layout.begin(), layout.end(), s.layout);
    }

    naval::Projection& for_country(uint32_t id) {
        for (auto& c : countries)
            if (c.id == id) return c.projection;
        Country entry{id, naval::Projection(index)};
        if (countries.size() < capacity)
            return countries.emplace_back(std::move(entry)).projection;
        auto& victim = countries[next];
        victim = std::move(entry);
        next = (next + 1) % capacity;
        return victim.projection;
    }
};

struct State {
    uint64_t serial = 0;
    HpaFrame frame{};
    routes::OriginCache cache;
    std::optional<SeaMap> map;

    bool current(HpaFrame f) const {
        return f.session && frame.session == f.session && frame.revision == f.revision;
    }
};

// One shared cache bound across all callers. No worker waits behind a search.
// The library never calls into its host while the guard is held.
std::atomic_flag busy = ATOMIC_FLAG_INIT;
struct Release {
    ~Release() { busy.clear(std::memory_order_release); }
};

State& session() {
    static State state;
    return state;
}

int32_t guarded(auto fn) noexcept {
    if (busy.test_and_set(std::memory_order_acquire)) return HPA_BUSY;
    Release release;
    try {
        return fn(session());
    } catch (const std::invalid_argument&) {
        return HPA_INVALID;
    } catch (...) {
        return HPA_UNAVAILABLE;
    }
}

int32_t begin_session(HpaFrame* out) {
    return guarded([&](State& state) {
        if (!out) return HPA_INVALID;
        if (state.frame.session) return HPA_BUSY;
        if (state.serial == UINT64_MAX) return HPA_LIMIT;
        *out = state.frame = {++state.serial, 1};
        return HPA_OK;
    });
}

int32_t advance(HpaFrame f, HpaFrame* out) {
    return guarded([&](State& state) {
        if (!state.current(f)) return HPA_STALE;
        if (!out) return HPA_INVALID;
        if (f.revision == UINT64_MAX) return HPA_LIMIT;
        ++state.frame.revision;
        *out = state.frame;
        return HPA_OK;
    });
}

int32_t end_session(HpaFrame f) {
    return guarded([&](State& state) {
        if (!state.current(f)) return HPA_STALE;
        state.frame = {};
        state.cache.reset();
        state.map.reset();
        return HPA_OK;
    });
}

int32_t air_phase(HpaFrame f, const HpaAir* a, uint8_t* out, uint32_t n) {
    return guarded([&](State& state) {
        if (!state.current(f)) return HPA_STALE;
        if (!a || !out || !a->regions || !a->countries) return HPA_INVALID;
        if (a->regions > 4096 || a->countries > 4096 || a->wing_count > (1u << 18) ||
            a->target_count > (1u << 20)) return HPA_LIMIT;
        if (n != a->regions * a->countries || a->flag_count != n ||
            !a->wings_per_region || !a->flags || (a->wing_count && !a->wings) ||
            (a->target_count && !a->targets)) return HPA_INVALID;

        std::vector<air::Target> targets(a->target_count);
        for (uint32_t i = 0; i < a->target_count; ++i) targets[i].id = a->targets[i];

        std::vector<air::Wing> wings(a->wing_count);
        uint32_t cursor = 0;
        for (uint32_t i = 0; i < a->wing_count; ++i) {
            const auto w = a->wings[i];
            if (w.active > 1 || w.output > 1 || w.target_count > a->target_count - cursor)
                return HPA_INVALID;
            wings[i] = {w.owner, w.active != 0, w.output != 0,
                        std::span{targets}.subspan(cursor, w.target_count)};
            cursor += w.target_count;
        }
        if (cursor != a->target_count) return HPA_INVALID;

        std::vector<uint8_t> flags(a->flags, a->flags + n);
        std::vector<air::Region> regions(a->regions);
        cursor = 0;
        for (uint32_t i = 0; i < a->regions; ++i) {
            const auto count = a->wings_per_region[i];
            if (count > a->wing_count - cursor) return HPA_INVALID;
            regions[i] = {std::span{wings}.subspan(cursor, count),
                          std::span{flags}.subspan(i * a->countries, a->countries)};
            cursor += count;
        }
        if (cursor != a->wing_count) return HPA_INVALID;
        if (!air::update(regions, a->countries, a->countries, air::Path::phase))
            return HPA_UNAVAILABLE;
        std::copy(flags.begin(), flags.end(), out);
        return HPA_OK;
    });
}

int32_t railway(HpaFrame f, const HpaRail* r, HpaDistance* out, uint32_t n, HpaRailStats* stats) {
    return guarded([&](State& state) {
        if (!state.current(f)) return HPA_STALE;
        if (!r || !stats || !r->nodes) return HPA_INVALID;
        if (r->nodes > 65536 || r->link_count > (1u << 20) || r->query_count > (1u << 18))
            return HPA_LIMIT;
        if (r->query_count != n || (n && (!r->queries || !out)) || (r->link_count && !r->links))
            return HPA_INVALID;
        std::vector<routes::Link> links(r->link_count);
        for (uint32_t i = 0; i < r->link_count; ++i) {
            const auto edge = r->links[i];
            if (edge.from >= r->nodes || edge.to >= r->nodes) return HPA_INVALID;
            links[i] = {edge.from, edge.to, edge.cost};
        }
        std::vector<routes::Request> requests(n);
        for (uint32_t i = 0; i < n; ++i) {
            const auto q = r->queries[i];
            if (q.from >= r->nodes || q.to >= r->nodes) return HPA_INVALID;
            requests[i] = {q.from, q.to};
        }
        routes::RowStats result{};
        std::vector<routes::Distance> distances(n);
        if (!state.cache.solve(f.session, r->nodes, links, requests, distances, result))
            return HPA_UNAVAILABLE;
        for (uint32_t i = 0; i < n; ++i) out[i] = {distances[i].cost, distances[i].hops};
        *stats = {result.row_bytes, result.searches, result.reused_requests, result.evictions,
                  result.invalidated, result.proven};
        return HPA_OK;
    });
}

int32_t sea_map(HpaFrame f, const HpaSea* s, HpaZone* out, uint32_t n, uint32_t* change) {
    return guarded([&](State& state) {
        if (!state.current(f)) return HPA_STALE;
        if (!s || !out || !change || !s->regions || !s->provinces) return HPA_INVALID;
        if (s->regions > 8192 || s->provinces > 65536) return HPA_LIMIT;
        if (s->provinces != n || s->port_count > n || !s->layout || !s->zones ||
            (s->port_count && !s->ports)) return HPA_INVALID;
        std::vector<naval::Zone> zones(s->regions);
        for (uint32_t i = 0; i < s->regions; ++i)
            zones[i] = {s->zones[i].supply, s->zones[i].avoid};
        std::vector<naval::Port> ports(s->port_count);
        for (uint32_t i = 0; i < s->port_count; ++i)
            ports[i] = {s->ports[i].province, s->ports[i].region};
        if (!state.map || !state.map->matches(*s)) state.map.emplace(*s);
        auto& projection = state.map->for_country(s->country);
        const auto result = projection.update(f.session, zones, ports);
        if (result == naval::Change::invalid) return HPA_INVALID;
        const auto values = projection.view();
        for (uint32_t i = 0; i < n; ++i) out[i] = {values[i].supply, values[i].avoid};
        *change = result == naval::Change::rebuilt ? HPA_REBUILT :
                  result == naval::Change::updated ? HPA_UPDATED : HPA_UNCHANGED;
        return HPA_OK;
    });
}
} // namespace

const HpaApi* hpa_get_api(uint32_t version, uint32_t bytes) {
    static constexpr HpaApi api{HPA_ABI_V1, sizeof(HpaApi), begin_session, advance, end_session,
                                air_phase, railway, sea_map};
    return version == api.version && bytes == api.bytes ? &api : nullptr;
}
