#include "check.hpp"
#include "naval.hpp"
#include "scenarios.hpp"

#include <algorithm>
#include <array>
#include <random>
#include <stdexcept>

namespace {
using namespace hoi4::naval;
using namespace hoi4::fixture;

std::vector<Zone> full(std::span<const uint16_t> layout, std::span<const Zone> zones,
                       std::span<const Port> ports) {
    std::vector<Zone> result(layout.size(), Zone{-1, -1});
    for (std::size_t i = 0; i < layout.size(); ++i)
        if (layout[i] != land) result[i] = zones[layout[i]];
    for (auto port : ports) result[port.province] = zones[port.region];
    return result;
}

void transitions() {
    std::array<uint16_t, 5> layout{land, 0, 1, land, land};
    std::array<Zone, 2> cells{{{9, 7}, {1, 5}}};
    std::vector<Port> ports{{0, 0}, {3, 1}};
    Projection p(layout, 2);
    CHECK(p.view().empty());
    CHECK(p.update(0, cells, ports) == Change::rebuilt);
    CHECK(p.update(0, cells, ports) == Change::unchanged);
    ports.pop_back();
    CHECK(p.update(0, cells, ports) == Change::updated);
    CHECK(p.view()[3].supply == -1 && p.view()[3].avoid == -1);
    cells[0].avoid = 11;
    CHECK(p.update(0, cells, ports) == Change::updated);
    CHECK(p.view()[0].avoid == 11 && p.view()[1].avoid == 11);
    ports[0].region = 1;
    CHECK(p.update(0, cells, ports) == Change::updated);
    CHECK(p.view()[0].avoid == 5);
    CHECK(p.update(1, cells, ports) == Change::rebuilt);
    p.reset();
    CHECK(p.view().empty());
    CHECK(p.update(1, cells, ports) == Change::rebuilt);
    for (auto bad : {Port{0, 1}, Port{1, 0}, Port{3, 2}, Port{5, 1}}) {
        ports.push_back(bad);
        CHECK(p.update(1, cells, ports) == Change::invalid && p.view().empty());
        ports.pop_back();
        CHECK(p.update(1, cells, ports) == Change::rebuilt);
        CHECK(std::ranges::equal(p.view(), full(layout, cells, ports)));
    }
    CHECK(p.update(1, {}, {}) == Change::invalid && p.view().empty());
    try {
        Projection invalid(layout, 1);
        CHECK(false);
    } catch (const std::invalid_argument&) {
    }
}

void traffic(Case id) {
    auto ships = forces(id).ships;
    std::mt19937 rng(21);
    std::vector<uint16_t> layout(15000, land);
    for (int i = 0; i < 5000; ++i) layout[i] = rng() % 12;
    std::vector<Port> ports;
    std::array<Zone, 12> zones{};
    for (auto& z : zones) z = {0, 0};
    for (auto ship : ships) ++zones[ship.area].supply;
    Projection projection(layout, zones.size());
    for (unsigned tick = 0; tick < 240; ++tick) {
        if (tick % 5 == 0) {
            auto& ship = ships[rng() % ships.size()];
            auto other = rng() % zones.size();
            ++zones[other].supply;
            --zones[ship.area].supply;
            ship.area = static_cast<uint32_t>(other);
            zones[other].avoid ^= 1;
        }
        if (tick % 17 == 0)
            ports.push_back({static_cast<uint16_t>(5000 + tick), static_cast<uint16_t>(tick % 12)});
        if (tick % 29 == 1 && !ports.empty()) ports.erase(ports.begin());
        CHECK(projection.update(tick / 120, zones, ports) != Change::invalid);
        CHECK(std::ranges::equal(projection.view(), full(layout, zones, ports)));
        CHECK(projection.update(tick / 120, zones, ports) == Change::unchanged);
    }
}
} // namespace

int main() {
    transitions();
    for (auto id : {Case::B, Case::A, Case::C, Case::D, Case::E}) traffic(id);
}
