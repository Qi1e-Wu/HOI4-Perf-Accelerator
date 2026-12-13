#include "check.hpp"
#include "scenarios.hpp"

#include <array>
#include <limits>
#include <random>

namespace {
using namespace hoi4;
using namespace fixture;

void compare(World& world, uint32_t n, uint32_t step) {
    world.prepare();
    for (auto path : {air::Path::mask64, air::Path::adaptive, air::Path::snapshot}) {
        world.reset();
        CHECK(air::update(world.views, n, step, path));
        world.verify();
    }
}

void boundaries() {
    World world(1);
    auto& r = world.storage.front();
    r.initial.resize(513);
    r.initial[64] = 9;
    r.add(1, false, true, {{2}});
    r.add(0, true, false, {{0}, {1}, {1}, {2}, {64}, {512}, {-1}, {INT32_MIN}});
    r.add(3, true, true, {{0}, {1}, {2}, {3}, {63}, {64}, {512}, {513}, {INT32_MAX}});
    for (auto step : {1u, 4u, 8u, 9u, 63u, 64u, 65u, 512u, 513u, UINT32_MAX}) {
        compare(world, 513, step);
        CHECK(r.expected[0] == 1 && !r.expected[1] && !r.expected[2] && !r.expected[3]);
        CHECK(r.expected[63] == 1 && r.expected[64] == 9 && !r.expected[512]);
    }
    // Same pointers, different phase: a previously consumed zero now becomes one.
    r.wings[1].active = false;
    r.reset();
    CHECK(air::update(world.views, 513, 4, air::Path::snapshot));
    CHECK(world.views[0].flag(1) == 1 && world.views[0].flag(512) == 1);
    r.reset();
    CHECK(!air::update(world.views, 513, 0));
    CHECK(!air::update(world.views, 514, 4));
    CHECK(air::update({}, 0, 1));
    auto bad = world.views;
    bad.push_back({{}, r.flags, 0});
    CHECK(!air::update(bad, 513, 4));
    CHECK(!world.views[0].flag(0)); // validate every region before writing
}

void random_inputs() {
    constexpr std::array sizes{1u,  2u,   7u,   8u,   9u,   31u,  32u,  63u,  64u,  65u,
                               73u, 127u, 128u, 129u, 255u, 256u, 511u, 512u, 513u, 1027u};
    std::mt19937 rng(781);
    for (int it = 0; it < 1200; ++it) {
        const auto n = sizes[it % sizes.size()];
        const auto step = sizes[(it / sizes.size()) % sizes.size()];
        World world(2);
        for (auto& row : world.storage) {
            row.initial.resize(n);
            const auto filled = rng() % 1001;
            for (auto& flag : row.initial) flag = rng() % 1000 < filled ? 1 + rng() % 255 : 0;
            for (auto count = rng() % 12; count; --count) {
                std::vector<air::Target> list(rng() % 17);
                for (auto& t : list) t.id = static_cast<int>(rng() % (n + 2)) - 1;
                const int owner = rng() % n;
                const bool active = rng() % 4 != 0;
                row.add(owner, active, rng() % 2, std::move(list));
            }
        }
        compare(world, n, step);
    }
}

std::array<int, participants> owners(const std::vector<Unit>& units) {
    std::array<int, participants> counts{};
    for (auto u : units) ++counts.at(u.member);
    for (int c : counts) CHECK(c > 0);
    return counts;
}

std::array<int, regions> areas(const std::vector<Unit>& units) {
    std::array<int, regions> counts{};
    for (auto u : units) ++counts.at(u.area);
    return counts;
}

void distributions() {
    const auto base = forces(Case::A);
    for (auto id : {Case::A, Case::B, Case::C, Case::D, Case::E}) {
        const auto f = forces(id);
        CHECK(f.wings.size() == 1000 && f.divisions.size() == 2500);
        CHECK(f.ships.size() == (id == Case::B ? 500 : id == Case::C ? 1000 : 750));
        for (auto units : {&f.wings, &f.divisions, &f.ships}) {
            const auto counts = owners(*units);
            const auto majors = counts[0] + counts[1] + counts[team] + counts[team + 1];
            if (id == Case::D)
                CHECK(majors * 5u == units->size() * 4);
            else
                for (auto n : counts)
                    CHECK(n == int(units->size() / participants) ||
                          n == int(units->size() / participants) + 1);
        }
        if (id == Case::B || id == Case::C)
            CHECK(f.wings == base.wings && f.divisions == base.divisions);
        if (id == Case::D) {
            CHECK(areas(f.wings) == areas(base.wings));
            CHECK(areas(f.divisions) == areas(base.divisions));
            CHECK(areas(f.ships) == areas(base.ships));
        }
        if (id == Case::E) {
            CHECK(owners(f.wings) == owners(base.wings));
            CHECK(owners(f.divisions) == owners(base.divisions));
            CHECK(f.ships == base.ships);
            CHECK(areas(f.wings)[0] + areas(f.wings)[1] == 800);
            CHECK(areas(f.divisions)[0] + areas(f.divisions)[1] == 2000);
        }
    }
}
} // namespace

int main() {
    boundaries();
    random_inputs();
    distributions();
}
