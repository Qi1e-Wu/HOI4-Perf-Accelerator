#include "routes.hpp"
#include <algorithm>
#include <limits>
#include <numeric>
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
        std::vector<Distance> result(requests.size());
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
} // namespace hoi4::routes
