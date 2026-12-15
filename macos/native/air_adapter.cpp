#include "air_adapter.h"
#include "air_loader.hpp"

#include <algorithm>
#include <atomic>
#include <bit>
#include <mutex>
#include <vector>

namespace {
using hoi4::native::AirLibrary;

bool equal(HpaFrame a, HpaFrame b) {
    return a.session == b.session && a.revision == b.revision;
}

// The mutex guards phase changes, worker leases and counters. No lock is held
// during a worker's target pass or while executing a host callback.
struct Adapter {
    AirLibrary library;
    std::mutex lock;
    HpaFrame compute{}, stamp{};
    HpaAirStats counters{};
    bool pending = false, offering = false, verified = false, disabled = false;
    uint32_t running = 0, countries = 0, regions = 0, step = 0, changes = 0;
    std::atomic<uint32_t> next{};
    std::vector<uint64_t> words;
    std::vector<uint8_t> candidate;

    bool active(uint64_t session) const { return session && session == compute.session; }
    bool owns(HpaFrame f) const { return pending && equal(stamp, f); }

    int32_t ready(HpaFrame f) const {
        if (!owns(f)) return HPA_STALE;
        if (offering || running) return HPA_BUSY;
        if (next.load(std::memory_order_relaxed) != countries) return HPA_AIR_INCOMPLETE;
        return HPA_OK;
    }

    void discard() {
        if (pending) ++counters.discarded;
        pending = false;
    }

    // Saturate at countries even for a late worker or an oversized step.
    uint32_t claim() {
        auto first = next.load(std::memory_order_relaxed);
        while (first < countries) {
            const auto end = first + std::min(step, countries - first);
            if (next.compare_exchange_weak(first, end, std::memory_order_relaxed)) break;
        }
        return first;
    }
};

Adapter& adapter() {
    static Adapter state;
    return state;
}

int32_t open_session(uint64_t* session) {
    if (!session) return HPA_INVALID;
    auto& a = adapter();
    std::lock_guard guard(a.lock);
    if (a.compute.session) return HPA_BUSY;
    switch (a.library.status()) {
        case AirLibrary::Status::missing: return HPA_AIR_MISSING;
        case AirLibrary::Status::incompatible: return HPA_AIR_INCOMPATIBLE;
        case AirLibrary::Status::failed: return HPA_UNAVAILABLE;
        case AirLibrary::Status::ready: break;
    }
    const auto rc = a.library.api()->base.begin(&a.compute);
    if (rc != HPA_OK) return rc;
    a.stamp = {a.compute.session, 0};
    a.counters = {};
    a.verified = a.disabled = false;
    *session = a.compute.session;
    return HPA_OK;
}

int32_t prepare(HpaFrame stamp, const HpaAir* input, uint32_t step) {
    auto& a = adapter();
    std::lock_guard guard(a.lock);
    if (!a.active(stamp.session) || stamp.revision <= a.stamp.revision) return HPA_STALE;
    if (a.pending) return HPA_BUSY;
    if (a.disabled) return HPA_AIR_MISMATCH;
    ++a.counters.requests;
    a.stamp = stamp; // Never recycle a token, even after a rejected input.
    if (!input || !input->countries || !input->regions || !step) return HPA_INVALID;
    const auto& in = *input;
    if (in.countries > HPA_AIR_COUNTRIES || in.regions > HPA_AIR_REGIONS ||
        in.wing_count > HPA_AIR_WINGS || in.target_count > HPA_AIR_TARGETS) return HPA_LIMIT;
    if (!in.flags || in.flag_count != in.regions * in.countries) return HPA_INVALID;
    const auto n = in.countries * ((in.regions + 63) / 64);
    try {
        // Grow only on demand. Keep the high water mark across hours, never
        // double beyond the maximum size. No allocations on worker threads.
        if (a.words.size() < n) std::vector<uint64_t>(n).swap(a.words);
        if (a.candidate.size() < in.flag_count)
            std::vector<uint8_t>(in.flag_count).swap(a.candidate);
    } catch (...) {
        return HPA_UNAVAILABLE;
    }
    const auto* api = a.library.api();
    const auto status = api->base.advance(a.compute, &a.compute);
    if (status != HPA_OK) return status;
    const HpaAirRoster roster{in.countries, in.regions, in.wing_count, in.target_count,
                              in.wings_per_region, in.wings, in.targets};
    const auto rc = api->prepare_air(a.compute, &roster, a.words.data(), n);
    if (rc != HPA_OK) return rc;
    std::copy_n(in.flags, in.flag_count, a.candidate.data());
    a.countries = in.countries;
    a.regions = in.regions;
    a.step = step;
    a.next.store(0, std::memory_order_relaxed);
    a.changes = 0;
    a.pending = true;
    ++a.counters.prepared;
    return HPA_OK;
}

int32_t work(HpaFrame stamp) {
    auto& a = adapter();
    {
        std::lock_guard guard(a.lock);
        if (!a.owns(stamp)) return HPA_STALE;
        if (a.offering) return HPA_BUSY;
        ++a.running;
    }
    // Each country is claimed once. Workers share immutable words and write
    // disjoint bytes in the private candidate, never live host flags.
    const auto width = (a.regions + 63) / 64;
    uint32_t batches = 0, changes = 0;
    for (auto first = a.claim(); first < a.countries; first = a.claim()) {
        ++batches;
        const auto end = first + std::min(a.step, a.countries - first);
        for (auto c = first; c < end; ++c) {
            for (uint32_t w = 0; w < width; ++w) {
                for (auto bits = a.words[c * width + w]; bits; bits &= bits - 1) {
                    const auto r = w * 64 + std::countr_zero(bits);
                    auto& flag = a.candidate[r * a.countries + c];
                    if (!flag) {
                        flag = 1;
                        ++changes;
                    }
                }
            }
        }
    }
    std::lock_guard guard(a.lock);
    --a.running;
    a.counters.batches += batches;
    a.changes += changes;
    return HPA_OK;
}

int32_t compare(HpaFrame stamp, HpaFrame current, const uint8_t* reference, uint32_t count) {
    auto& a = adapter();
    std::lock_guard guard(a.lock);
    if (const auto rc = a.ready(stamp); rc != HPA_OK) return rc;
    if (!equal(stamp, current)) {
        a.discard();
        return HPA_STALE;
    }
    if (!reference || count != a.countries * a.regions) return HPA_INVALID;
    ++a.counters.compared;
    if (!std::equal(reference, reference + count, a.candidate.begin())) {
        a.discard();
        ++a.counters.mismatches;
        a.disabled = true;
        return HPA_AIR_MISMATCH;
    }
    a.pending = false;
    a.verified = true;
    return HPA_OK;
}

int32_t publish(HpaFrame stamp, HpaAirAccept accept, void* context) {
    auto& a = adapter();
    std::unique_lock guard(a.lock);
    if (const auto rc = a.ready(stamp); rc != HPA_OK) return rc;
    if (!a.verified) return HPA_AIR_UNVERIFIED;
    if (!accept) return HPA_INVALID;
    a.offering = true;
    ++a.counters.offered;
    guard.unlock();
    bool adopted = false;
    try {
        adopted = accept(context, stamp, a.candidate.data(), a.countries, a.regions) == 1;
    } catch (...) {
        // No C++ exceptions across the host boundary.
    }
    guard.lock();
    a.offering = false;
    if (!adopted) {
        a.discard();
        return HPA_AIR_DECLINED;
    }
    ++a.counters.accepted;
    a.counters.changed_flags += a.changes;
    a.pending = false;
    return HPA_OK;
}

int32_t cancel(HpaFrame stamp) {
    auto& a = adapter();
    std::lock_guard guard(a.lock);
    if (!a.owns(stamp)) return HPA_STALE;
    if (a.running || a.offering) return HPA_BUSY;
    a.discard();
    return HPA_OK;
}

int32_t stats(uint64_t session, HpaAirStats* out) {
    auto& a = adapter();
    std::lock_guard guard(a.lock);
    if (!a.active(session)) return HPA_STALE;
    if (!out) return HPA_INVALID;
    *out = a.counters;
    return HPA_OK;
}

int32_t close_session(uint64_t session) {
    auto& a = adapter();
    std::lock_guard guard(a.lock);
    if (!a.active(session)) return HPA_STALE;
    if (a.offering || a.running) return HPA_BUSY;
    const auto rc = a.library.api()->base.end(a.compute);
    if (rc != HPA_OK) return rc;
    a.discard();
    a.compute = {};
    std::vector<uint64_t>().swap(a.words);
    std::vector<uint8_t>().swap(a.candidate);
    return HPA_OK;
}
} // namespace

const HpaAirAdapter* hpa_get_air_adapter(uint32_t version, uint32_t bytes) {
    static constexpr HpaAirAdapter api{HPA_AIR_ADAPTER_V1, sizeof(HpaAirAdapter), open_session,
                                       prepare, work, compare, publish, cancel, stats, close_session};
    return version == api.version && bytes == api.bytes ? &api : nullptr;
}
