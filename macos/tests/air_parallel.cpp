#include "air_snapshot.hpp"
#include "check.hpp"
#include "scenarios.hpp"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <sys/resource.h>
#include <thread>
#include <vector>

namespace {
using namespace hoi4::fixture;
using hoi4::native::AirSnapshot;

// This executable deliberately links the optional adapter at build time.
// It passes no file paths, and does not directly link the compute library.
const HpaAirAdapter* api;

void workers(HpaFrame stamp, unsigned count) {
    std::atomic<unsigned> waiting{count};
    std::vector<std::thread> threads;
    for (unsigned i = 0; i < count; ++i) {
        threads.emplace_back([&] {
            --waiting;
            while (waiting.load()) std::this_thread::yield();
            CHECK(api->work(stamp) == HPA_OK);
        });
    }
    for (auto& worker : threads) worker.join();
}

void check_original(const World& world) {
    for (uint32_t r = 0; r < regions; ++r)
        for (uint32_t c = 0; c < countries; ++c)
            CHECK(world.views[r].flag(c) == world.storage[r].initial[c]);
}

struct Phase {
    HpaFrame stamp{};
    AirSnapshot snapshot;
    World world;
    std::vector<uint8_t> expected;
    uint32_t changes = 0;

    explicit Phase(Case id) : world(make_world(id)) {
        CHECK(api->open(&stamp.session) == HPA_OK);
        for (auto& row : world.storage) {
            expected.insert(expected.end(), row.expected.begin(), row.expected.end());
            for (uint32_t c = 0; c < countries; ++c) {
                changes += row.expected[c] != row.initial[c];
                row.flags[c * stride + 1] = 97;
            }
        }
    }

    ~Phase() { CHECK(api->close(stamp.session) == HPA_OK); }

    void prepare(uint32_t step) {
        ++stamp.revision;
        CHECK(snapshot.capture(stamp, world.views, countries) == HPA_OK);
        const auto input = snapshot.input();
        CHECK(api->prepare(stamp, &input, step) == HPA_OK);
    }

    void shadow() {
        prepare(4);
        CHECK(api->work(stamp) == HPA_OK);
        CHECK(api->compare(stamp, stamp, expected.data(), expected.size()) == HPA_OK);
        check_original(world);
    }
};

void run(const Scenario& scene) {
    Phase phase(scene.id);
    phase.shadow();
    uint32_t batches = countries / 4;
    struct Config { uint32_t threads, step; };
    for (const auto config : {Config{1, 4}, Config{4, 64}, Config{14, 17}, Config{4, 511}}) {
        phase.world.reset();
        phase.prepare(config.step);
        workers(phase.stamp, config.threads);
        check_original(phase.world);
        CHECK(phase.snapshot.publish(*api, phase.stamp, phase.world.views) == HPA_OK);
        phase.world.verify();
        for (const auto& row : phase.world.storage)
            for (uint32_t c = 0; c < countries; ++c) CHECK(row.flags[c * stride + 1] == 97);
        batches += (countries + config.step - 1) / config.step;
    }
    HpaAirStats s{};
    CHECK(api->stats(phase.stamp.session, &s) == HPA_OK);
    CHECK(s.requests == 5 && s.prepared == 5 && s.batches == batches && s.compared == 1);
    CHECK(s.accepted == 4 && s.changed_flags == 4 * phase.changes && !s.mismatches && !s.discarded);
    std::printf("%.*s wings=%u batches=%u accepted=4 changes/phase=%u\n",
                int(scene.name.size()), scene.name.data(), phase.snapshot.input().wing_count,
                batches, phase.changes);
}

void route(const Scenario& scene, uint32_t step, bool prefer) {
    Phase p(scene.id);
    p.shadow();
    ++p.stamp.revision;
    const auto status = p.snapshot.try_prepare(*api, p.stamp, p.world.views, countries, step);
    if (prefer) {
        CHECK(status == HPA_OK);
        workers(p.stamp, 4);
        CHECK(p.snapshot.publish(*api, p.stamp, p.world.views) == HPA_OK);
    } else {
        CHECK(status == HPA_AIR_PREFER_ORIGINAL);
        CHECK(!p.snapshot.input().flags && api->work(p.stamp) == HPA_STALE);
        check_original(p.world);
        CHECK(hoi4::air::update(p.world.views, countries, step, hoi4::air::Path::mask64));
    }
    p.world.verify();
    HpaAirStats s{};
    CHECK(api->stats(p.stamp.session, &s) == HPA_OK && s.accepted == uint64_t(prefer));
    CHECK(s.requests == 1 + uint64_t(prefer));
}

void widths() {
    HpaFrame stamp{0, 0};
    CHECK(api->open(&stamp.session) == HPA_OK);
    AirSnapshot snap;
    for (const uint32_t n : {1, 2, 7, 8, 9, 15, 17, 63, 64, 65, 511, 513, 4095}) {
        std::vector<hoi4::air::Target> targets;
        std::vector<uint8_t> flags(n * 3, 0), expected(n * 3, 1);
        std::vector<hoi4::air::Region> rows;
        for (uint32_t c = 0; c < n; ++c) {
            targets.push_back({int32_t(c)});
            if (c % 3 == 1) flags[c + n] = expected[c + n] = 255;
        }
        const hoi4::air::Wing w{-1, true, true, targets};
        for (uint32_t r = 0; r < 3; ++r)
            rows.push_back({{&w, 1}, std::span(flags).subspan(r * n, n)});
        for (unsigned round = 0; round < 2; ++round) {
            ++stamp.revision;
            CHECK(snap.capture(stamp, rows, n) == HPA_OK);
            const auto input = snap.input();
            CHECK(api->prepare(stamp, &input, 4) == HPA_OK && api->work(stamp) == HPA_OK);
            if (!round)
                CHECK(api->compare(stamp, stamp, expected.data(), expected.size()) == HPA_OK);
            else
                CHECK(snap.publish(*api, stamp, rows) == HPA_OK);
        }
        CHECK(flags == expected);
    }
    CHECK(api->close(stamp.session) == HPA_OK);
}

void malformed_offer() {
    // A broken producer must never get an early store past validation.
    static uint8_t result[9] = {1, 1, 1, 1, 1, 1, 1, 1, 2};
    HpaAirAdapter bad{};
    bad.publish = [](HpaFrame stamp, HpaAirAccept accept, void* ctx) -> int32_t {
        CHECK(!accept(ctx, stamp, result, 9, 1));
        return HPA_AIR_DECLINED;
    };
    uint8_t flags[9]{};
    const hoi4::air::Region row{{}, flags};
    AirSnapshot snapshot;
    for (uint8_t last : {0, 9, 255}) {
        flags[8] = last;
        result[8] = last == 0 ? 2 : 1;
        CHECK(snapshot.capture({1, 1}, {&row, 1}, 9) == HPA_OK);
        CHECK(snapshot.publish(bad, {1, 1}, {&row, 1}) == HPA_AIR_DECLINED);
        CHECK(flags[8] == last && std::all_of(flags, flags + 8, [](auto f) { return !f; }));
    }
}

void changed_input() {
    Phase p(Case::A);
    p.shadow();
    CHECK(p.changes);
    auto& last = p.world.storage.back();
    auto& row = p.world.views.back();
    CHECK(!last.wings.empty() && !last.targets.back().empty());
    auto reject = [&](auto mutate, auto restore) {
        p.prepare(4);
        workers(p.stamp, 4);
        mutate();
        CHECK(p.snapshot.publish(*api, p.stamp, p.world.views) == HPA_AIR_DECLINED);
        restore();
        check_original(p.world);
    };
    const auto original = row.flag(countries - 1);
    reject([&] { row.flag(countries - 1) = 37; }, [&] { row.flag(countries - 1) = original; });
    auto& wing = last.wings.back();
    reject([&] { wing.active = !wing.active; }, [&] { wing.active = !wing.active; });
    reject([&] { ++last.targets.back().back().id; }, [&] { --last.targets.back().back().id; });
    reject([&] { row.stride = SIZE_MAX; }, [&] { row.stride = stride; });
    const auto flags = row.flags;
    reject([&] { row.flags = flags.first(2); }, [&] { row.flags = flags; });
    p.prepare(4);
    CHECK(api->work(p.stamp) == HPA_OK);
    CHECK(p.snapshot.publish(*api, {p.stamp.session, p.stamp.revision + 1}, p.world.views)
          == HPA_AIR_DECLINED);
    check_original(p.world);
    HpaAirStats stats{};
    CHECK(api->stats(p.stamp.session, &stats) == HPA_OK);
    CHECK(stats.discarded == 6 && stats.accepted == 0 && stats.changed_flags == 0);
    row.stride = 0;
    CHECK(p.snapshot.capture(p.stamp, p.world.views, countries) == HPA_INVALID);
    CHECK(!p.snapshot.input().flags);
    row.stride = stride;
    CHECK(p.snapshot.capture(p.stamp, p.world.views, UINT32_MAX) == HPA_LIMIT);
    CHECK(p.snapshot.capture({}, p.world.views, countries) == HPA_INVALID);
}

void capacity() {
    // A contiguous flag table keeps this stress test within the host budget.
    // The view repeats one ordered wing list. The bridge must still copy and
    // process all advertised entries and ignore every previously set flag.
    constexpr uint32_t n = HPA_AIR_COUNTRIES, m = HPA_AIR_REGIONS;
    constexpr uint32_t per_row = HPA_AIR_WINGS / m;
    constexpr uint32_t per_wing = HPA_AIR_TARGETS / HPA_AIR_WINGS;
    std::vector<hoi4::air::Target> targets(per_wing, {n - 1});
    std::vector<hoi4::air::Wing> wings(per_row, {0, true, true, targets});
    std::vector<uint8_t> flags(n * m), oracle(n * m);
    std::vector<hoi4::air::Region> rows;
    for (uint32_t r = 0; r < m; ++r) {
        rows.push_back({wings, std::span(flags).subspan(r * n, n)});
        if (r % 2) flags[r * n + n - 1] = 9;
        oracle[r * n + n - 1] = r % 2 ? 9 : 1;
    }

    AirSnapshot snapshot;
    HpaFrame f{0, 1};
    CHECK(api->open(&f.session) == HPA_OK);
    for (; f.revision <= 2; ++f.revision) {
        CHECK(snapshot.capture(f, rows, n) == HPA_OK);
        const auto input = snapshot.input();
        CHECK(input.wing_count == HPA_AIR_WINGS && input.target_count == HPA_AIR_TARGETS);
        CHECK(api->prepare(f, &input, 63) == HPA_OK);
        workers(f, 4);
        if (f.revision == 1)
            CHECK(api->compare(f, f, oracle.data(), oracle.size()) == HPA_OK);
        else
            CHECK(snapshot.publish(*api, f, rows) == HPA_OK);
    }
    CHECK(flags == oracle);
    HpaAirStats s{};
    CHECK(api->stats(f.session, &s) == HPA_OK && s.accepted == 1 && s.changed_flags == m / 2);
    CHECK(api->close(f.session) == HPA_OK);
    rusage usage{};
    CHECK(getrusage(RUSAGE_SELF, &usage) == 0);
    std::printf("Independent air host peak RSS %.2f MiB with oracle and full inputs\n",
                double(usage.ru_maxrss) / (1024 * 1024));
}

void concurrent_offer() {
    Phase p(Case::B);
    p.shadow();
    p.prepare(64);
    workers(p.stamp, 4);
    std::atomic<int> barrier{0};
    std::thread publisher([&] {
        const auto hold = [](void* context, HpaFrame, const uint8_t*, uint32_t, uint32_t) -> int32_t {
            auto& barrier = *static_cast<std::atomic<int>*>(context);
            barrier.store(1);
            while (barrier.load() == 1) std::this_thread::yield();
            return 0;
        };
        CHECK(api->publish(p.stamp, hold, &barrier) == HPA_AIR_DECLINED);
    });
    while (!barrier.load()) std::this_thread::yield();
    CHECK(api->work(p.stamp) == HPA_BUSY);
    CHECK(api->cancel(p.stamp) == HPA_BUSY);
    CHECK(api->close(p.stamp.session) == HPA_BUSY);
    CHECK(p.snapshot.publish(*api, p.stamp, p.world.views) == HPA_BUSY);
    CHECK(api->prepare({p.stamp.session, p.stamp.revision + 1}, nullptr, 4) == HPA_BUSY);
    barrier.store(2);
    publisher.join();
    check_original(p.world);
}
} // namespace

int main() {
    api = hpa_get_air_adapter(HPA_AIR_ADAPTER_V1, sizeof(HpaAirAdapter));
    CHECK(api);
    for (const auto& scene : scenarios) run(scene);
    for (const auto& scene : scenarios) {
        const auto id = scene.id;
        const bool large = id <= Case::E;
        route(scene, 4, large || id == Case::sparse || id == Case::dense);
        route(scene, 64, id == Case::dense);
    }
    widths();
    malformed_offer();
    changed_input();
    concurrent_offer();
    capacity();
}
