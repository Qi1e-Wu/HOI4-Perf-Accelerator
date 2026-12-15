#include "naval.hpp"
#include "scenarios.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace {
using namespace hoi4::naval;
using namespace hoi4::fixture;
using Clock = std::chrono::steady_clock;

struct Step {
    std::array<Zone, 12> zone{};
    std::vector<Port> ports;
};

std::vector<Step> events(std::vector<Unit> ships) {
    Step now;
    now.zone.fill({0, 0});
    for (auto s : ships) ++now.zone[s.area].supply;
    for (uint16_t p = 0; p < 120; ++p)
        now.ports.push_back({uint16_t(5000 + p), uint16_t(p % 12)});
    std::vector<Step> result;
    for (unsigned hour = 0; hour < 240; ++hour) {
        if (hour % 5 == 0) {
            auto& ship = ships[hour * 7919u % ships.size()];
            --now.zone[ship.area].supply;
            ship.area = (ship.area + 1u) % now.zone.size();
            ++now.zone[ship.area].supply;
        }
        if (hour % 17 == 0) now.ports.pop_back();
        if (hour % 31 == 0) now.zone[hour % 12].avoid ^= 1;
        result.push_back(now);
    }
    return result;
}

void run(Case id) {
    const auto ships = forces(id).ships;
    const auto ticks = events(ships);
    std::vector<uint16_t> layout(15000, land);
    for (uint16_t i = 0; i < 5000; ++i) layout[i] = i % 12;
    std::vector<Zone> ref(layout.size());
    for (unsigned round = 0; round < 9; ++round) {
        unsigned hits = 0;
        double full_us = 0, diff_us = 0;
        const auto before = Clock::now();
        Projection projection(layout, 12);
        diff_us += std::chrono::duration<double, std::micro>(Clock::now() - before).count();
        for (auto& step : ticks) {
            auto refresh = [&] {
                const auto start = Clock::now();
                std::fill(ref.begin(), ref.end(), Zone{-1, -1});
                for (unsigned i = 0; i < 5000; ++i) ref[i] = step.zone[layout[i]];
                for (auto p : step.ports) ref[p.province] = step.zone[p.region];
                full_us += std::chrono::duration<double, std::micro>(Clock::now() - start).count();
            };
            if (round % 2 == 0) refresh();
            const auto start = Clock::now();
            auto outcome = projection.update(1, step.zone, step.ports);
            diff_us += std::chrono::duration<double, std::micro>(Clock::now() - start).count();
            if (round % 2) refresh();
            if (outcome == Change::invalid || !std::ranges::equal(ref, projection.view()))
                std::abort();
            hits += outcome == Change::unchanged;
        }
        std::printf("%zu,%u,%zu,%u,%.3f,%.3f\n", ships.size(), round, ticks.size(),
                    hits, full_us, diff_us);
    }
}
} // namespace

int main() {
    std::puts("ships,round,ticks,unchanged,full_us,diff_us");
    for (auto id : {Case::B, Case::A, Case::C}) run(id);
}
