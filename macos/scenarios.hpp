#pragma once

#include "air.hpp"

#include <string_view>
#include <vector>

namespace hoi4::fixture {
using std::uint32_t;
using std::uint8_t;

constexpr uint32_t countries = 256;
constexpr uint32_t regions = 96;
constexpr uint32_t team = 10;
constexpr uint32_t participants = 2 * team;
constexpr std::size_t stride = 160; // synthetic record spacing, not a Mac ABI

enum class Case { A, B, C, D, E, peace, bilateral, sparse, dense, empty, almost_full, prefilled };
struct Scenario {
    Case id;
    std::string_view name;
};
constexpr Scenario scenarios[] = {{Case::A, "A"},
                                  {Case::B, "B"},
                                  {Case::C, "C"},
                                  {Case::D, "D"},
                                  {Case::E, "E"},
                                  {Case::peace, "peace"},
                                  {Case::bilateral, "bilateral"},
                                  {Case::sparse, "sparse"},
                                  {Case::dense, "dense"},
                                  {Case::empty, "empty"},
                                  {Case::almost_full, "almost_full"},
                                  {Case::prefilled, "prefilled"}};

// Team members have contiguous indices in this fixture only. Disperse
// their actual country IDs so that many worker ranges are mostly neutral.
constexpr uint32_t country(uint32_t member) { return member * countries / participants; }

struct Unit {
    uint32_t member, area;
    bool operator==(const Unit&) const = default;
};
struct Forces {
    std::vector<Unit> wings, divisions, ships;
};
Forces forces(Case id);

struct Storage {
    std::vector<std::vector<air::Target>> targets;
    std::vector<air::Wing> wings;
    std::vector<uint8_t> flags, initial, expected;

    void add(int owner, bool active, bool output, std::vector<air::Target> list);
    void reset();
    void reference();
};

struct World {
    std::vector<Storage> storage;
    std::vector<air::Region> views;

    // Views point into storage. Build them only once the inputs are stable.
    explicit World(uint32_t count) : storage(count) {}
    World(const World&) = delete;
    World(World&&) = default;
    void prepare();
    void reset();
    void verify() const;
};

World make_world(Case id);
} // namespace hoi4::fixture
