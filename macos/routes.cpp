#include "routes.hpp"
#include <algorithm>
#include <array>
#include <limits>
#include <numeric>
#include <utility>
#include <new>

#define __forceinline inline __attribute__((always_inline))
#include "csr_dijkstra.h"
#undef __forceinline

namespace hoi4::routes {
namespace {
using namespace algo_core;
constexpr auto none = std::numeric_limits<uint32_t>::max();

// Bound both temporary storage and path arithmetic. With at most 65,536
// vertices a simple path of uint32_t weights fits in int64_t.
constexpr uint32_t max_nodes = 65536;
constexpr uint32_t max_edges = 1u << 20;
constexpr uint32_t max_requests = 1u << 18;

CsrGraphData build(uint32_t nodes, std::span<const Link> links) {
    CsrGraphData graph;
    graph.offsets.resize(nodes + 1);
    for (auto link : links) ++graph.offsets[link.from + 1];
    std::partial_sum(graph.offsets.begin(), graph.offsets.end(), graph.offsets.begin());
    graph.edges.resize(links.size());
    auto cursor = graph.offsets;
    for (auto link : links) graph.edges[cursor[link.from]++] = {link.cost, link.to, 0};
    return graph;
}

// Construct all groups before dispatch. A repeated target counts once toward
// early stopping. Only settled vertices from the current epoch have results.
bool calculate(const CsrGraph& graph, std::span<const Request> requests, bool single,
               std::span<Distance> result, Stats& stats) {
    CsrDijkstraScratch scratch;
    // RunCsrDijkstraFrom is noexcept. Allocate before entering the SDK.
    scratch.EnsureCapacity(graph.num_nodes);
    std::vector<uint32_t> head(graph.num_nodes, none), next(requests.size(), none);
    std::vector<uint8_t> target(graph.num_nodes);
    const auto search = [&](uint32_t first) {
        int count = 0;
        for (auto i = first; i != none; i = next[i]) {
            auto& bit = target[requests[i].to];
            if (!bit) ++count;
            bit = 1;
        }
        uint32_t epoch = 0;
        if (!RunCsrDijkstraFrom(graph, requests[first].from, target.data(), count, scratch,
                                false, &epoch))
            return false;
        ++stats.searches;
        for (auto i = first; i != none; i = next[i]) {
            const auto to = requests[i].to;
            target[to] = 0;
            if (scratch.seen_epoch[to] == epoch && scratch.settled[to])
                result[i] = {scratch.dist[to], scratch.hops[to]};
        }
        return true;
    };
    if (single) {
        for (uint32_t i = 0; i < requests.size(); ++i)
            if (!search(i)) return false;
        return true;
    }
    for (uint32_t i = 0; i < requests.size(); ++i) {
        auto& group = head[requests[i].from];
        next[i] = group;
        group = i;
    }
    for (auto group : head)
        if (group != none && !search(group)) return false;
    return true;
}
} // namespace

void Solver::reset() noexcept {
    *this = Solver{};
}

bool Solver::solve(std::uint64_t session, uint32_t nodes, std::span<const Link> links,
                   std::span<const Request> requests, std::span<Distance> output,
                   Method method, Stats& stats) {
    stats = {};
    if (!nodes || nodes > max_nodes || links.size() > max_edges ||
        requests.size() > max_requests || output.size() != requests.size())
        return false;
    const bool remember = method == Method::remember;
    if (remember && session == session_ && nodes == nodes_ &&
        std::ranges::equal(links, links_) && std::ranges::equal(requests, requests_)) {
        std::copy(previous_.begin(), previous_.end(), output.begin());
        stats.hit = true;
        return true;
    }
    const auto invalid = [nodes](auto entry) { return entry.from >= nodes || entry.to >= nodes; };
    if (std::any_of(links.begin(), links.end(), invalid) ||
        std::any_of(requests.begin(), requests.end(), invalid))
        return false;
    try {
        std::vector<Distance> result(requests.size(), no_path);
        if (!result.empty()) {
            const auto graph = build(nodes, links);
            if (!calculate(graph.View(), requests, method == Method::per_request, result, stats))
                return false;
        }
        if (remember) {
            // Prepare the complete key before publishing any part of it. A
            // failed allocation leaves the last valid entry and output intact.
            std::vector<Link> key_links(links.begin(), links.end());
            std::vector<Request> key_requests(requests.begin(), requests.end());
            links_.swap(key_links);
            requests_.swap(key_requests);
            previous_.swap(result);
            nodes_ = nodes;
            session_ = session;
            std::copy(previous_.begin(), previous_.end(), output.begin());
        } else {
            std::copy(result.begin(), result.end(), output.begin());
        }
        return true;
    } catch (const std::bad_alloc&) {
        return false;
    }
}

namespace {
// A minimum-hop shortest path is simple, including for zero-cost cycles. At
// most 65,535 edges of weight UINT32_MAX fit strictly below the 48-bit maximum.
static_assert(max_nodes - 1 <= UINT16_MAX);
static_assert(std::uint64_t{max_nodes - 1} * UINT32_MAX < (UINT64_MAX >> 16));
constexpr auto unreachable = UINT64_MAX;

Distance unpack(std::uint64_t encoded) noexcept {
    if (encoded == unreachable) return no_path;
    return {static_cast<std::int64_t>(encoded >> 16), static_cast<uint32_t>(encoded & UINT16_MAX)};
}

// A full row labels every reachable vertex with its (cost, hops). If changing
// an edge cannot remove a tight edge of this row and adds no improvement to
// any label, all old optimal paths survive and no new path can beat them.
// Check all edits against the SAME old labels, including previously unreachable
// vertices. Equal-cost routes with fewer hops count as improvements.
bool affects(const std::uint64_t* row, Link before, Link after) noexcept {
    const auto old_from = unpack(row[before.from]);
    if (old_from.cost >= 0 &&
        Distance{old_from.cost + before.cost, old_from.hops + 1} == unpack(row[before.to]))
        return true;
    const auto from = unpack(row[after.from]);
    if (from.cost < 0) return false;
    const auto to = unpack(row[after.to]);
    const auto candidate = from.cost + after.cost;
    return to.cost < 0 || candidate < to.cost ||
           (candidate == to.cost && from.hops + 1 < to.hops);
}
} // namespace

void OriginCache::reset() noexcept {
    *this = OriginCache{budget_};
}

bool OriginCache::solve(std::uint64_t session, uint32_t nodes, std::span<const Link> links,
                        std::span<const Request> requests, std::span<Distance> output,
                        RowStats& stats) {
    stats = {};
    if (!nodes || nodes > max_nodes || links.size() > max_edges ||
        requests.size() > max_requests || output.size() != requests.size())
        return false;
    const auto invalid = [nodes](auto x) { return x.from >= nodes || x.to >= nodes; };
    if (std::any_of(requests.begin(), requests.end(), invalid)) return false;

    const auto bytes = nodes * sizeof(std::uint64_t);
    const auto capacity = std::min<std::size_t>(nodes, budget_ / bytes);
    const auto grouped = [&] {
        Solver solver;
        Stats plain;
        const bool ok = solver.solve(session, nodes, links, requests, output, Method::by_origin, plain);
        stats.searches = plain.searches;
        return ok;
    };
    if (!capacity) {
        reset();
        return grouped();
    }
    try {
        const bool same_world = session == session_ && nodes == rows_.size();
        if (same_world && std::ranges::equal(links, links_)) {
            wait_for_stability_ = false;
        } else {
            if (std::any_of(links.begin(), links.end(), invalid)) return false;
            // Bound the per-row proof. Array reshaping, bulk edits and a change
            // of session deliberately use the cold path, never a hash shortcut.
            std::array<std::size_t, 32> changed{};
            std::size_t count = 0;
            bool cold = !same_world || links.size() != links_.size() || wait_for_stability_;
            if (!cold) {
                for (std::size_t i = 0; i < links.size(); ++i) {
                    if (links[i] == links_[i]) continue;
                    if (count == changed.size()) {
                        cold = true;
                        break;
                    }
                    changed[count++] = i;
                }
            }
            if (cold) {
                stats.invalidated = static_cast<uint32_t>(owners_.size());
                owners_.clear();
                rows_.clear();
                next_ = 0;
                links_.assign(links.begin(), links.end());
                owners_.reserve(capacity);
                rows_.resize(nodes);
                session_ = session;
                wait_for_stability_ = same_world;
                return grouped();
            }

            if (next_) {
                std::rotate(owners_.begin(), owners_.begin() + next_, owners_.end());
                next_ = 0;
            }
            const auto edits = std::span{changed}.first(count);
            const auto removed = std::erase_if(owners_, [&](uint32_t from) {
                for (auto i : edits) {
                    if (affects(rows_[from].get(), links_[i], links[i])) {
                        rows_[from].reset();
                        return true;
                    }
                }
                return false;
            });
            stats.invalidated = static_cast<uint32_t>(removed);
            stats.proven = static_cast<uint32_t>(owners_.size());
            for (auto i : edits) links_[i] = links[i];
            if (removed && owners_.empty()) {
                // A single bridge change can invalidate every row. Do not keep
                // rebuilding entire tables on a sequence of such changes.
                wait_for_stability_ = true;
                return grouped();
            }
        }
        if (std::all_of(requests.begin(), requests.end(),
                        [&](auto q) { return rows_[q.from] != nullptr; })) {
            for (std::size_t i = 0; i < requests.size(); ++i)
                output[i] = unpack(rows_[requests[i].from][requests[i].to]);
            stats.reused_requests = static_cast<uint32_t>(requests.size());
            stats.row_bytes = owners_.size() * bytes;
            return true;
        }

        std::vector<Distance> result(requests.size(), no_path);
        std::vector<uint32_t> head(nodes, none), next(requests.size(), none);
        std::size_t new_origins = 0;
        // Consume all hits before any FIFO eviction. No output is published on failure.
        for (uint32_t i = 0; i < requests.size(); ++i) {
            const auto q = requests[i];
            if (rows_[q.from]) {
                result[i] = unpack(rows_[q.from][q.to]);
                ++stats.reused_requests;
            } else {
                // A cold sweep larger than the cache would cycle through every
                // slot with no reuse. Leave existing rows alone in that case.
                if (head[q.from] == none && ++new_origins > capacity) {
                    stats.reused_requests = 0;
                    stats.row_bytes = owners_.size() * bytes;
                    return grouped();
                }
                next[i] = head[q.from];
                head[q.from] = i;
            }
        }
        const auto graph = build(nodes, links);
        CsrDijkstraScratch scratch;
        scratch.EnsureCapacity(nodes);
        for (uint32_t from = 0; from < nodes; ++from) {
            if (head[from] == none) continue;
            uint32_t epoch = 0;
            if (!RunCsrDijkstraFrom(graph.View(), from, nullptr, 0, scratch, false, &epoch))
                return false;
            ++stats.searches;
            auto& row = rows_[from];
            if (owners_.size() < capacity) {
                row = std::make_unique_for_overwrite<std::uint64_t[]>(nodes);
                owners_.push_back(from);
            } else {
                row = std::move(rows_[owners_[next_]]);
                owners_[next_] = from;
                if (++next_ == capacity) next_ = 0;
                ++stats.evictions;
            }
            for (uint32_t to = 0; to < nodes; ++to) {
                row[to] = scratch.seen_epoch[to] == epoch && scratch.settled[to]
                              ? (static_cast<std::uint64_t>(scratch.dist[to]) << 16) | scratch.hops[to]
                              : unreachable;
            }
            for (auto i = head[from]; i != none; i = next[i])
                result[i] = unpack(row[requests[i].to]);
        }
        stats.row_bytes = owners_.size() * bytes;
        std::copy(result.begin(), result.end(), output.begin());
        return true;
    } catch (const std::bad_alloc&) {
        reset();
        return false;
    }
}
} // namespace hoi4::routes
