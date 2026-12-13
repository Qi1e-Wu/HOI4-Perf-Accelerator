#include "scenarios.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <random>

namespace hoi4::fixture {
namespace {
// Split each side independently, including the remainder for 750 ships.
std::vector<Unit> distribute(uint32_t total, uint32_t areas, bool majors, bool focused) {
    std::vector<Unit> units;
    for (uint32_t side = 0; side < 2; ++side) {
        for (uint32_t i = 0; i < team; ++i) {
            const auto members = majors ? (i < 2 ? 2u : 8u) : team;
            const auto pool = majors ? (total / 10) * (i < 2 ? 4 : 1) : total / 2;
            const auto rank = majors && i >= 2 ? i - 2 : i;
            const auto count = pool / members + (rank < pool % members);
            for (uint32_t k = 0; k < count; ++k) {
                const auto index = static_cast<uint32_t>(units.size());
                const auto area = !focused
                                      ? index % areas
                                      : (k < count * 4 / 5 ? k % 2 : 2 + (index % (areas - 2)));
                units.push_back({side * team + i, area});
            }
        }
    }
    return units;
}
} // namespace

Forces forces(Case id) {
    const auto ships = id == Case::B ? 500u : id == Case::C ? 1000u : 750u;
    return {distribute(1000, regions, id == Case::D, id == Case::E),
            distribute(2500, 32, id == Case::D, id == Case::E),
            distribute(ships, 12, id == Case::D, false)};
}

void Storage::add(int owner, bool active, bool output, std::vector<air::Target> list) {
    targets.push_back(std::move(list));
    wings.push_back({owner, active, output, targets.back()});
}

void Storage::reset() {
    for (std::size_t i = 0; i < initial.size(); ++i) flags[i * stride] = initial[i];
}

// Slow independent oracle: inspect each country's wings in the original order.
void Storage::reference() {
    expected = initial;
    for (int id = 0; id < static_cast<int>(initial.size()); ++id) {
        if (initial[id]) continue;
        for (const auto& wing : wings) {
            if (!wing.active || wing.owner == id) continue;
            if (std::any_of(wing.targets.begin(), wing.targets.end(),
                            [id](air::Target t) { return t.id == id; })) {
                expected[id] = wing.output;
                break;
            }
        }
    }
}

void World::prepare() {
    views.clear();
    for (auto& row : storage) {
        row.flags.assign(row.initial.size() * stride, 0);
        row.reset();
        row.reference();
        views.push_back({row.wings, row.flags, stride});
    }
}

void World::reset() {
    for (auto& row : storage) row.reset();
}

void World::verify() const {
    for (std::size_t r = 0; r < storage.size(); ++r) {
        const auto& row = storage[r];
        for (std::size_t id = 0; id < row.expected.size(); ++id) {
            if (row.expected[id] != views[r].flag(id)) {
                std::fprintf(stderr, "region=%zu country=%zu expected=%d got=%d\n", r, id,
                             row.expected[id], views[r].flag(id));
                std::abort();
            }
        }
    }
}

World make_world(Case id) {
    World world(regions);
    std::mt19937 rng(1234);
    const auto permille = id == Case::prefilled ? 1000u : id == Case::almost_full ? 950u : 63u;
    for (auto& row : world.storage) {
        row.initial.resize(countries);
        for (auto& flag : row.initial) flag = rng() % 1000 < permille ? 9 : 0;
    }
    if (id == Case::sparse || id == Case::dense || id == Case::prefilled ||
        id == Case::almost_full) {
        for (auto& row : world.storage) {
            for (int i = 0; i < (id == Case::sparse ? 6 : 56); ++i) {
                std::vector<air::Target> list(id == Case::sparse ? 4 : 16);
                for (auto& t : list) t.id = static_cast<int>(rng() % countries);
                const int owner = static_cast<int>(rng() % countries);
                const bool active = (rng() % 4) != 0;
                row.add(owner, active, rng() % 2, std::move(list));
            }
        }
    } else if (id == Case::bilateral) {
        for (uint32_t i = 0; i < 100; ++i) {
            const int owner = i % 2 ? 15 : 210;
            world.storage[i % 5].add(owner, true, true, {{225 - owner}});
        }
    } else if (id != Case::empty) {
        for (const auto& unit : forces(id).wings) {
            std::vector<air::Target> list;
            const auto enemy = unit.member < team ? team : 0;
            for (uint32_t k = 0; k < 4; ++k) {
                const auto other = enemy + (unit.area + unit.member + k) % team;
                list.push_back({static_cast<int>(country(other))});
            }
            world.storage[unit.area].add(country(unit.member), id != Case::peace, rng() % 2,
                                         std::move(list));
        }
    }
    world.prepare();
    return world;
}
} // namespace hoi4::fixture
