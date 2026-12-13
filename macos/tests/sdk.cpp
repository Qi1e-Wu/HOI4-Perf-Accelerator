#include <algorithm>
#include <array>
#include <atomic>
#include "check.hpp"
#include "scenarios.hpp"
#include <cstdio>
#include <cstdint>
#include <memory>
#include <random>
#include <thread>
#include <vector>
#include "supply_witness.h"
#include "radix_sort16.h"
#include "dual_end_lpt.h"
#define __forceinline __attribute__((always_inline))
#include "flag_container_index.h"
#include "batch_coalescer.h"
#include "loc_hash_index.h"
#undef __forceinline
#ifdef __x86_64__
#include "exact_fixed_math.h"
#include "parser_simd_avx2.h"
#include "var_simd_avx2.h"
#endif

void check_cache_and_sort() {
    using namespace eng::algo;
    FlatGenMemo<int> cache;
    int value = -1;
    for (int i = 0; i < 100; ++i) {
        CHECK(cache.Reset(12000));
        CHECK(!cache.TryGet(1234, value));
        CHECK(cache.Put(1234, i));
        CHECK(cache.TryGet(1234, value) && value == i);
        CHECK(cache.MarkOnce(9000));
        CHECK(!cache.MarkOnce(9000));
    }
    std::mt19937_64 rng(42);
    std::vector<KeyVal16> tmp;
    for (int n : {0, 1, 32, 33, 191, 192, 4000, 32000}) {
        std::vector<KeyVal16> rows;
        for (int i = 0; i < n; ++i) rows.push_back({int32_t(rng() % 63) - 31, 0, rng()});
        auto ref = rows;
        std::sort(ref.begin(), ref.end(),
                  [](auto a, auto b) { return a.key == b.key ? a.val < b.val : a.key < b.key; });
        RadixSortKeyVal16Sequential(rows.data(), rows.size(), tmp);
        for (int i = 0; i < n; ++i) CHECK(ref[i].key == rows[i].key && ref[i].val == rows[i].val);
    }
    puts("PASS  cache reset / deduplication / radix sort");
}

// Reusing an address after a load or an in-place event must not validate old data.
void check_load_and_event() {
    eng::algo::JZmcModifierShadow<128> shadow;
    int64_t entries[] = {37, -40};
    int64_t out = -1;
    const auto publish = [&](uint64_t epoch) {
        shadow.BeginPublish();
        shadow.SetEntry(63, entries[0]);
        shadow.SetEntry(64, entries[1]);
        shadow.CommitPublish(entries, 2, epoch);
    };
    publish(1);
    CHECK(shadow.TryQuery(entries, 2, 1, 63, out) && out == 37);
    CHECK(shadow.TryQuery(entries, 2, 1, 65, out) && out == 0);
    CHECK(!shadow.TryQuery(entries, 2, 1, 128, out));
    CHECK(!shadow.TryQuery(entries, 1, 1, 64, out));
    entries[1] = 45;
    CHECK(!shadow.TryQuery(entries, 2, 2, 64, out));
    publish(2);
    CHECK(shadow.TryQuery(entries, 2, 2, 64, out) && out == 45);
    shadow.Invalidate();
    CHECK(!shadow.TryQuery(entries, 2, 2, 64, out));
    entries[0] = 99;
    publish(1);
    CHECK(shadow.TryQuery(entries, 2, 1, 63, out) && out == 99);
}

void check_index_and_batch() {
    using namespace eng::algo;
    // Synthetic data layout with the ID at byte zero. No game offsets assumed.
    uint32_t ids[512];
    for (unsigned i = 0; i < 512; i++) ids[i] = 2 * i;
    const auto data = reinterpret_cast<const uint8_t*>(ids);
    FlagContainerSlot slot;
    RebuildFlagSlot<4, 0>(slot, 1, data, 512, 1);
    for (unsigned i = 0; i < 1024; i++) {
        auto ptr = ProbeFlagSlot<4, 0>(slot, data, 512, i);
        CHECK(ptr == (i % 2 ? nullptr : data + 4 * (i / 2)));
    }
    ckit::loc::LocHashSnapshot snap;
    ckit::loc::LocHashEntry dict[256];
    for (int i = 0; i < 256; i++) dict[i] = {3ULL * i + 1, i * 2, 0};
    CHECK(snap.Build(data, dict, 256, 1, 1));
    for (int i = 0; i < 256; i++) {
        int32_t off = -1;
        CHECK(snap.FindOffset(3ULL * i + 1, off) && off == i * 2);
        CHECK(!snap.FindOffset(3ULL * i + 2, off));
    }
    int counter = 0;
    ckit::batch::ScopedDeferredCoalescer group([](void* p) { ++*static_cast<int*>(p); }, &counter);
    group.Enter();
    group.Enter();
    for (int i = 0; i < 1000; ++i) CHECK(group.DeferOrRun([&] { ++counter; }));
    group.Leave();
    CHECK(counter == 0);
    group.Leave();
    CHECK(counter == 1 && group.FlushCount() == 1);
    puts("PASS  flag and localization indexes / 1000 requests, 1 callback");
}

void check_dispatch(bool use_static, std::span<const unsigned> costs, unsigned rounds) {
    using namespace ckit::sched;
    auto d = std::make_unique<DualEndLptDispatcher<4096, 9, 8192>>();
    const auto n = static_cast<unsigned>(costs.size());
    constexpr unsigned workers = 14;
    // Simulated task costs and worker roles only. No CPU affinity changes.
    d->SetHeteroConfig(10, 4);
    d->SetDispatchMode(use_static ? DispatchMode::StaticShadowSteal : DispatchMode::DynamicDualEnd);
    std::vector<uintptr_t> keys(n);
    for (unsigned i = 0; i < n; i++) keys[i] = 1 + i;
    for (unsigned pass = 0; pass < rounds; pass++) {
        std::vector<std::atomic<unsigned>> hits(n);
        CHECK(d->BeginDispatch(n, pass + 1, keys.data()));
        CHECK(!d->BeginDispatch(n, pass + 1, keys.data()));
        std::vector<std::thread> threads;
        for (unsigned w = 0; w < workers; w++)
            threads.emplace_back([&, w] {
                const bool small = w >= 10;
                for (;;) {
                    int s = use_static ? d->PopForWorker(w, small) : d->PopSlot(small);
                    if (s < 0) break;
                    auto i = d->OriginalIndex(s);
                    CHECK(i < n);
                    ++hits[i];
                    d->RecordSlotCycles(s, costs[i], small ? 159 : 256);
                }
            });
        for (auto& t : threads) t.join();
        d->EndDispatch();
        for (auto& h : hits) CHECK(h.load() == 1);
    }
}

void check_scheduling() {
    using namespace hoi4::fixture;
    std::vector<unsigned> costs(1500);
    for (unsigned i = 0; i < costs.size(); ++i) costs[i] = i % 53 == 0 ? 77000 : 400 + i;
    for (bool fixed : {false, true}) check_dispatch(fixed, costs, 10);
    // Use unit counts as deterministic weights only. Exercise a 20-item
    // dispatch with skewed ownership without claiming to model engine costs.
    for (auto id : {Case::A, Case::B, Case::C, Case::D, Case::E}) {
        const auto f = forces(id);
        std::array<unsigned, participants> weights{};
        for (const auto* units : {&f.wings, &f.divisions, &f.ships})
            for (auto u : *units) ++weights.at(u.member);
        for (bool fixed : {false, true}) check_dispatch(fixed, weights, 3);
    }
    puts("PASS  both dispatch modes, 14 threads, 1500-task and 20-country workloads");
}

#ifdef __x86_64__
void check_x86() {
    for (int64_t x : {INT64_MIN, INT64_MAX, int64_t{-100001}, int64_t{0}, int64_t{100000}})
        CHECK(algo::FixedDiv100kExact(x) == x / 100000);
    std::mt19937_64 rng(2026);
    for (int i = 0; i < 100000; i++) {
        auto x = static_cast<int64_t>(rng());
        CHECK(algo::FixedDiv100kExact(x) == x / 100000);
    }
    std::array<int32_t, 257> sequence{};
    for (int i = 0; i < 257; i++) sequence[i] = i * 5;
    for (int n = 1; n <= 257; n++) {
        CHECK(algo::SimdFindInt32_SSE2(sequence.data(), n, sequence[n - 1]) == n - 1);
        CHECK(algo::SimdFindInt32_SSE2(sequence.data(), n, -1) == -1);
    }
    puts("PASS  SSE2 search, 257 different lengths");
    namespace txt = algo::text_simd;
    namespace bits = algo::bitset_simd;
    auto level = txt::DetectSimdLevel();
    printf("SDK   SIMD level: %s\n", level == txt::SimdLevel::Avx2    ? "AVX2"
                                     : level == txt::SimdLevel::Ssse3 ? "SSSE3"
                                                                      : "Scalar");
    bool avx = bits::HasVarSimdAvx2() && level == txt::SimdLevel::Avx2;
    std::array<uint8_t, 514> text{};
    std::array<uint16_t, 514> ids{};
    for (int n = 1; n <= 512; n++) {
        text.fill(' ');
        ids.fill(8);
        text[n / 2] = '\n';
        int expected = n == 1 ? 1 : n - 1;
        text[expected] = 'x';
        ids[n - 1] = 123;
        int lines = 0;
        CHECK(txt::SkipWhitespaceScalar(text.data(), 0, n, lines) == expected);
        CHECK(bits::ScanU16ArrayScalar(ids.data(), ids.data() + n, 123));
        if (avx) {
            int lines2 = 0;
            CHECK(txt::SkipWhitespaceAvx2(text.data(), 0, n, lines2) == expected &&
                  lines2 == lines);
            CHECK(bits::ScanU16ArrayAvx2(ids.data(), ids.data() + n, 123));
            CHECK(!bits::ScanU16ArrayAvx2(ids.data(), ids.data() + n, 124));
        }
    }
    printf("PASS  fixed point / scalar text and array scan. AVX2 %s\n",
           avx ? "tested" : "skipped by SDK");
}
#endif

int main() {
    check_cache_and_sort();
    check_load_and_event();
    check_index_and_batch();
    check_scheduling();
#ifdef __x86_64__
    check_x86();
#endif
}
