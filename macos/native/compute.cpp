#include "compute.h"
#include "air.hpp"
#include "naval.hpp"
#include "routes.hpp"

#include <algorithm>
#include <atomic>
#include <optional>
#include <stdexcept>
#include <type_traits>
#include <utility>
#include <vector>

namespace {
using namespace hoi4;

// Keep C and C++ layout stable on both supported 64-bit architectures.
static_assert(std::is_standard_layout_v<HpaApiV2> && offsetof(HpaApiV2, base) == 0);
static_assert(HPA_AIR_COUNTRIES == air::max_flat_countries);
static_assert(sizeof(HpaWing) == 12 && offsetof(HpaWing, active) == 8);
static_assert(sizeof(HpaLink) == 12 && sizeof(HpaQuery) == 8 && sizeof(HpaDistance) == 16);
static_assert(sizeof(HpaZone) == 4 && sizeof(HpaPort) == 4);
static_assert(std::is_trivially_copyable_v<HpaDistance> && std::is_trivially_copyable_v<HpaZone>);
static_assert(offsetof(HpaDistance, hops) == 8 && offsetof(HpaZone, avoid) == 2);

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

template<class T>
int32_t decode(const T* a, air::FlatRoster& roster) {
    if (!a || !a->regions || !a->countries) return HPA_INVALID;
    if (a->regions > HPA_AIR_REGIONS || a->countries > HPA_AIR_COUNTRIES ||
        a->wing_count > HPA_AIR_WINGS || a->target_count > HPA_AIR_TARGETS) return HPA_LIMIT;
    if (!a->wings_per_region || (a->wing_count && !a->wings) || (a->target_count && !a->targets))
        return HPA_INVALID;
    roster = {{a->wings_per_region, a->regions}, {a->wings, a->wing_count},
              {a->targets, a->target_count}};
    return HPA_OK;
}

int32_t air_phase(HpaFrame f, const HpaAir* a, uint8_t* out, uint32_t n) {
    return guarded([&](State& state) -> int32_t {
        if (!state.current(f)) return HPA_STALE;
        air::FlatRoster roster;
        if (const auto status = decode(a, roster); status != HPA_OK) return status;
        if (!out || !a->flags || n != a->regions * a->countries || a->flag_count != n)
            return HPA_INVALID;
        return air::update_flat(roster, a->countries, {a->flags, n}, {out, n})
               ? HPA_OK : HPA_INVALID;
    });
}

int32_t prepare_air(HpaFrame f, const HpaAirRoster* a, uint64_t* words, uint32_t n) {
    return guarded([&](State& state) -> int32_t {
        if (!state.current(f)) return HPA_STALE;
        air::FlatRoster roster;
        if (const auto status = decode(a, roster); status != HPA_OK) return status;
        if (!words || n != a->countries * ((a->regions + 63) / 64)) return HPA_INVALID;
        return air::prepare_flat(roster, a->countries, {words, n}) ? HPA_OK : HPA_INVALID;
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
        const std::span links{r->links, r->link_count};
        const std::span requests{r->queries, n};
        routes::RowStats result{};
        // The solver validates the graph and stages all fallible work before
        // publishing output. Only diagnose invalid endpoints on a failed call.
        if (!state.cache.solve(f.session, r->nodes, links, requests, {out, n}, result)) {
            const auto invalid = [&](auto x) { return x.from >= r->nodes || x.to >= r->nodes; };
            if (std::ranges::any_of(links, invalid) || std::ranges::any_of(requests, invalid))
                return HPA_INVALID;
            return HPA_UNAVAILABLE;
        }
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
        const std::span zones{s->zones, s->regions};
        const std::span ports{s->ports, s->port_count};
        if (!state.map || !state.map->matches(*s)) state.map.emplace(*s);
        auto& projection = state.map->for_country(s->country);
        const auto result = projection.update(f.session, zones, ports);
        if (result == naval::Change::invalid) return HPA_INVALID;
        std::ranges::copy(projection.view(), out);
        *change = result == naval::Change::rebuilt ? HPA_REBUILT :
                  result == naval::Change::updated ? HPA_UPDATED : HPA_UNCHANGED;
        return HPA_OK;
    });
}
} // namespace

const HpaApi* hpa_get_api(uint32_t version, uint32_t bytes) {
    static constexpr HpaApi api{HPA_ABI_V1, sizeof(HpaApi), begin_session, advance, end_session,
                                air_phase, railway, sea_map};
    static constexpr HpaApiV2 v2{{HPA_ABI_V2, sizeof(HpaApiV2), begin_session, advance,
                                  end_session, air_phase, railway, sea_map}, prepare_air};
    if (version == v2.base.version && bytes == v2.base.bytes) return &v2.base;
    return version == api.version && bytes == api.bytes ? &api : nullptr;
}
