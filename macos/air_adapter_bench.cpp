// One cooperating worker, with capture, validation and publication timed.
// The mask64 reference runs on the same decoded regions as the two host paths.
#include "air_snapshot.hpp"
#include "scenarios.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>

namespace {
using namespace hoi4;
using namespace fixture;
using Clock = std::chrono::steady_clock;
enum class Path { mask64, forced, selected };
constexpr std::array paths{Path::mask64, Path::forced, Path::selected};
constexpr int rounds = 7, repeats = 9;

void require(int32_t result) {
    if (result != HPA_OK) {
        std::fprintf(stderr, "Air adapter error %d\n", result);
        std::abort();
    }
}

void run(const HpaAirAdapter& api, const Scenario& scene) {
    auto world = make_world(scene.id);
    native::AirSnapshot snapshot;
    HpaFrame stamp{};
    require(api.open(&stamp.session));
    auto prepare = [&](uint32_t step) {
        require(snapshot.capture(stamp, world.views, countries));
        const auto input = snapshot.input();
        return api.prepare(stamp, &input, step);
    };
    std::vector<uint8_t> reference;
    for (const auto& row : world.storage)
        reference.insert(reference.end(), row.expected.begin(), row.expected.end());
    ++stamp.revision;
    require(prepare(4));
    require(api.work(stamp));
    require(api.compare(stamp, stamp, reference.data(), reference.size()));

    for (const uint32_t step : {4, 64}) {
        std::array<std::array<double, rounds>, paths.size()> samples{};
        unsigned adopted = 0;
        for (int round = 0; round < rounds; ++round) {
            for (int repeat = 0; repeat < repeats; ++repeat) {
                for (std::size_t p = 0; p < paths.size(); ++p) {
                    const auto i = (p + round + repeat) % paths.size();
                    const auto method = paths[i];
                    world.reset();
                    ++stamp.revision;
                    const auto start = Clock::now();
                    int32_t status = HPA_AIR_PREFER_ORIGINAL;
                    if (method == Path::forced) status = prepare(step);
                    if (method == Path::selected)
                        status = snapshot.try_prepare(api, stamp, world.views, countries, step);
                    if (status == HPA_AIR_PREFER_ORIGINAL) {
                        if (!air::update(world.views, countries, step, air::Path::mask64)) std::abort();
                    } else {
                        require(status);
                        require(api.work(stamp));
                        require(snapshot.publish(api, stamp, world.views));
                        adopted += method == Path::selected;
                    }
                    const auto elapsed = Clock::now() - start;
                    samples[i][round] += std::chrono::duration<double, std::micro>(elapsed).count();
                    world.verify();
                }
            }
        }
        std::printf("%s,%u,%u", scene.name.data(), step, adopted);
        for (auto& times : samples) {
            std::sort(times.begin(), times.end());
            std::printf(",%.3f", times[rounds / 2] / repeats);
        }
        std::putchar('\n');
    }
    require(api.close(stamp.session));
}
} // namespace

int main() {
    const auto* api = hpa_get_air_adapter(HPA_AIR_ADAPTER_V1, sizeof(HpaAirAdapter));
    if (!api) return 1;
    std::puts("scenario,step,selected_adoptions_of_63,mask64_us,forced_us,selected_us");
    for (const auto& scene : scenarios) run(*api, scene);
}
