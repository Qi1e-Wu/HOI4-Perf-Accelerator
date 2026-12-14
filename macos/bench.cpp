#include "scenarios.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string_view>

namespace {
using namespace hoi4;
using Clock = std::chrono::steady_clock;
struct Method {
    const char* name;
    air::Path path;
};
constexpr std::array methods{Method{"mask64", air::Path::mask64},
                             Method{"adaptive", air::Path::adaptive},
                             Method{"snapshot", air::Path::snapshot},
                             Method{"phase", air::Path::phase}};

double run(fixture::World& world, std::uint32_t step, Method method, int reps) {
    double us = 0;
    for (int i = 0; i < reps; ++i) {
        world.reset();
        const auto start = Clock::now();
        const bool ok = air::update(world.views, fixture::countries, step, method.path);
        const auto elapsed = Clock::now() - start;
        if (!ok) std::abort();
        us += std::chrono::duration<double, std::micro>(elapsed).count();
    }
    world.verify();
    return us / reps;
}
} // namespace

int main(int argc, char** argv) {
    const bool check = argc == 2 && std::string_view(argv[1]) == "--check";
    if (argc != 1 && !check) {
        std::fputs("usage: hoi4_air_bench [--check]\n", stderr);
        return 2;
    }
    if (!check) std::puts("scenario,step,method,round,us");
    for (auto [id, name] : fixture::scenarios) {
        auto world = fixture::make_world(id);
        for (auto step : {4u, 16u, 64u, 256u}) {
            for (auto m : methods) run(world, step, m, 1); // warm-up and validation
            if (check) continue;
            const int reps = id == fixture::Case::dense && step < 64 ? 2 : 12;
            for (int round = 0; round < 18; ++round) {
                for (std::size_t j = 0; j < methods.size(); ++j) {
                    const auto m = methods[(round + j) % methods.size()];
                    const double us = run(world, step, m, reps);
                    std::printf("%s,%u,%s,%d,%.6f\n", name.data(), step, m.name, round, us);
                }
            }
        }
    }
}
