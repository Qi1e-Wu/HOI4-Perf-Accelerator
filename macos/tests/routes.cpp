#include "check.hpp"
#include "routes.hpp"

#include <algorithm>
#include <array>
#include <random>
#include <set>
#include <tuple>

namespace {
using namespace hoi4::routes;

// Independent all-pairs oracle. Includes parallel links, zero-cost cycles,
// equal costs with different hop counts, self paths and isolated components.
std::vector<Distance> reference(uint32_t n, std::span<const Link> links,
                                std::span<const Request> requests) {
    std::vector<Distance> table(n * n, Distance{-1, 0});
    for (uint32_t i = 0; i < n; ++i) table[i * n + i] = {0, 0};
    auto improve = [](Distance& old, Distance d) {
        if (old.cost < 0 || std::tie(d.cost, d.hops) < std::tie(old.cost, old.hops)) old = d;
    };
    for (auto l : links) improve(table[l.from * n + l.to], {l.cost, 1});
    for (uint32_t k = 0; k < n; ++k)
        for (uint32_t i = 0; i < n; ++i)
            for (uint32_t j = 0; j < n; ++j) {
                auto a = table[i * n + k], b = table[k * n + j];
                if (a.cost >= 0 && b.cost >= 0)
                    improve(table[i * n + j], {a.cost + b.cost, a.hops + b.hops});
            }
    std::vector<Distance> result;
    for (auto q : requests) result.push_back(table[q.from * n + q.to]);
    return result;
}

void transitions() {
    Solver solver;
    Stats stats;
    std::vector<Link> links{{0, 1, 2}, {1, 2, 3}, {0, 2, 5}, {2, 3, UINT32_MAX}};
    std::vector<Request> requests{{0, 2}, {0, 2}, {2, 0}, {0, 3}, {0, 0}};
    std::vector<Distance> out(requests.size());
    auto check = [&](uint32_t session, bool hit) {
        CHECK(solver.solve(session, 5, links, requests, out, Method::remember, stats));
        CHECK(stats.hit == hit);
        CHECK(out == reference(5, links, requests));
    };
    check(1, false);
    CHECK(stats.searches == 2 && out[0].hops == 1 && out[2].cost == -1);
    CHECK(out[3].cost == 4294967300LL && out[4].cost == 0);
    check(1, true);
    CHECK(stats.searches == 0);
    links[2].cost = 9; // in-place downgrade, same addresses
    check(1, false);
    CHECK(out[0].hops == 2);
    links[1].to = 4;
    check(1, false);
    CHECK(out[0].cost == 9);
    std::swap(requests[1], requests[2]);
    check(1, false);
    check(2, false);
    solver.reset();
    check(2, false);
    const auto saved = out;
    links[0].to = 5;
    CHECK(!solver.solve(2, 5, links, requests, out, Method::remember, stats));
    CHECK(out == saved);
    CHECK(!solver.solve(2, 65537, {}, requests, out, Method::by_origin, stats));
    CHECK(!solver.solve(2, 2, {}, requests, out, Method::per_request, stats));
    CHECK(!solver.solve(2, 5, {}, requests, {}, Method::remember, stats));
    CHECK(out == saved);
    CHECK(solver.solve(2, 1, {}, {}, {}, Method::remember, stats));
}

void changing_targets() {
    constexpr uint32_t n = 6;
    constexpr auto budget = 2 * n * sizeof(std::uint64_t);
    OriginCache cache(budget);
    RowStats s;
    std::vector<Link> links{{0, 1, 3}, {1, 3, 0}, {1, 0, 0}, {3, 5, 10}, {5, 4, 2}};
    std::vector<Request> q{{0, 2}, {1, 0}, {0, 1}};
    std::vector<Distance> out(q.size());
    auto check = [&](uint32_t id, uint32_t searches, uint32_t reused) {
        CHECK(cache.solve(id, n, links, q, out, s));
        CHECK(out == reference(n, links, q));
        CHECK(s.searches == searches && s.reused_requests == reused && s.row_bytes <= budget);
    };
    check(1, 2, 0);
    CHECK(!s.row_bytes); // newly changed graph stays on the grouped path
    check(1, 2, 0);
    CHECK(s.row_bytes == budget);
    q = {{1, 5}, {0, 4}, {0, 4}};
    check(1, 0, 3); // different order, new destinations and duplicate queries
    q = {{3, 5}, {0, 1}, {1, 4}};
    check(1, 1, 2); // read origin 0 before eviction
    CHECK(s.evictions == 1);
    q = {{3, 5}, {0, 1}, {4, 4}};
    check(1, 2, 1);
    CHECK(s.evictions == 2);
    q = {{0, 4}, {0, 1}, {0, 0}};
    check(1, 0, 3);
    links[0].cost = UINT32_MAX;
    check(1, 1, 0);
    links[1].to = 4;
    check(1, 1, 0);
    links.pop_back();
    check(1, 1, 0);
    check(2, 1, 0);
    check(2, 1, 0);
    check(2, 0, 3);
    cache.reset();
    check(2, 1, 0);
    check(2, 1, 0);
    const auto saved = out;
    q.back().to = n;
    CHECK(!cache.solve(2, n, links, q, out, s) && saved == out);
    q.back().to = 0;
    links[1].to = n;
    CHECK(!cache.solve(2, n, links, q, out, s) && saved == out);
    links[1].to = 4;
    check(2, 0, 3);
    CHECK(cache.solve(2, n + 1, links, q, out, s) && s.searches == 1);
    CHECK(cache.solve(2, n, {}, {}, {}, s));
    q = {{0, 1}, {1, 2}, {2, 3}};
    for (int i = 0; i < 3; ++i) {
        check(2, 3, 0);
        CHECK(!s.row_bytes && !s.evictions);
    }
    OriginCache disabled(n * sizeof(std::uint64_t) - 1);
    CHECK(disabled.solve(1, n, links, q, out, s));
    CHECK(!s.row_bytes && s.searches == 3 && out == reference(n, links, q));
}

void directed_changes() {
    // Three disconnected components. Compare every destination, not just the
    // paths the previous batch happened to request.
    std::vector<Link> links{{0, 1, 3}, {1, 2, 2}, {0, 2, 8}, {3, 4, 1}, {5, 6, 0}, {6, 5, 0}};
    std::vector<Request> work;
    for (uint32_t from : {0u, 3u, 5u})
        for (uint32_t to = 0; to < 7; ++to) work.push_back({from, to});
    std::vector<Distance> out(work.size());
    OriginCache cache;
    RowStats stats;
    auto run = [&](uint32_t invalid, uint32_t proven) {
        CHECK(cache.solve(7, 7, links, work, out, stats));
        CHECK(out == reference(7, links, work));
        CHECK(stats.invalidated == invalid && stats.proven == proven);
    };
    run(0, 0);
    run(0, 0);
    links[2].cost = 6; // improves a nonoptimal link, no path changes
    run(0, 3);
    CHECK(!stats.searches);
    links[2].cost = 5; // same cost, one fewer hop
    run(1, 2);
    CHECK(stats.searches == 1 && out[2].hops == 1);
    links[2].cost = 12; // remove a tight link
    run(1, 2);
    CHECK(out[2].hops == 2);
    links[2] = {2, 4, 1}; // a previously unreachable vertex becomes reachable
    run(1, 2);
    CHECK(out[4].cost == 6);
    links[2] = {4, 6, 0}; // deletion affects 0, insertion affects 3
    run(2, 1);
    CHECK(out[4].cost == -1 && out[7 + 6].cost == 1);
    links[0].cost = 0;
    links[3].cost = 3;
    links[4].cost = 1;
    run(3, 0);
    CHECK(!stats.row_bytes);
    links[4].cost = 0;
    run(0, 0);
    CHECK(!stats.row_bytes); // do not thrash after all paths changed
    run(0, 0);
    CHECK(stats.row_bytes && stats.searches == 3);
    links.resize(40, {4, 4, 0});
    run(3, 0);
    run(0, 0);
    for (auto& e : links) ++e.cost;
    run(3, 0);
    CHECK(!stats.row_bytes);
}

void differential_edits() {
    std::mt19937 rng(439511);
    for (uint32_t test = 0; test < 160; ++test) {
        OriginCache cache;
        RowStats stats;
        const uint32_t n = 2 + rng() % 15;
        const auto point = [&] { return static_cast<uint32_t>(rng() % n); };
        const auto weight = [&] { return rng() % 12 ? static_cast<uint32_t>(rng() % 9) : UINT32_MAX; };
        std::vector<Link> links;
        for (uint32_t e = 0; e < n * 3; ++e) links.push_back({point(), point(), weight()});
        std::vector<Request> work;
        for (uint32_t a = 0; a < n; ++a)
            for (uint32_t b = 0; b < n; ++b) work.push_back({a, b});
        std::vector<Distance> out(work.size());
        for (uint32_t step = 0; step < 24; ++step) {
            if (step >= 2 && step % 5) {
                const auto changes = 1 + rng() % 6;
                for (uint32_t j = 0; j < changes; ++j) {
                    auto& e = links[rng() % links.size()];
                    if (rng() % 2) e.cost = weight();
                    else e = {point(), point(), weight()};
                }
            }
            std::shuffle(work.begin(), work.end(), rng);
            CHECK(cache.solve(test, n, links, work, out, stats));
            CHECK(out == reference(n, links, work));
            CHECK(stats.reused_requests + n * stats.searches == n * n);
        }
    }
}

void hard_limit() {
    constexpr uint32_t n = 65536;
    constexpr auto limit = OriginCache::max_bytes;
    std::array<Request, limit / (sizeof(std::uint64_t) * n)> q{};
    for (uint32_t i = 0; i < q.size(); ++i) q[i] = {i, i};
    std::array<Distance, q.size()> out;
    OriginCache cache(2 * limit);
    RowStats stats;
    for (int i = 0; i < 2; ++i) CHECK(cache.solve(1, n, {}, q, out, stats));
    CHECK(stats.row_bytes == limit && !stats.evictions);
    for (auto d : out) CHECK(d.cost == 0 && d.hops == 0);
    q.back() = {n - 1, 0};
    CHECK(cache.solve(1, n, {}, q, out, stats));
    CHECK(stats.row_bytes == limit && stats.evictions == 1);
    CHECK(stats.reused_requests == q.size() - 1 && out.back().cost == -1);
}

void largest_path() {
    constexpr uint32_t n = 65536;
    std::vector<Link> links;
    for (uint32_t i = 1; i < n; ++i) links.push_back({i - 1, i, UINT32_MAX});
    std::array<Request, 2> q{{{0, n - 1}, {n - 1, 0}}};
    std::array<Distance, 2> out;
    OriginCache cache;
    RowStats s;
    for (int i = 0; i < 3; ++i) {
        CHECK(cache.solve(3, n, links, q, out, s));
        CHECK(out[0].cost == std::int64_t{n - 1} * UINT32_MAX && out[0].hops == n - 1);
        CHECK(out[1].cost == -1 && out[1].hops == 0);
        CHECK(s.searches == (i == 2 ? 0u : 2u));
    }
}

void random_graphs() {
    std::mt19937 rng(93215);
    Solver solver;
    Stats stats;
    for (int i = 0; i < 500; ++i) {
        uint32_t n = 1 + rng() % 19;
        auto id = [&]() { return static_cast<uint32_t>(rng() % n); };
        std::vector<Link> links(rng() % 90);
        for (auto& l : links) l = {id(), id(), static_cast<uint32_t>(rng() % 9)};
        std::vector<Request> requests(1 + rng() % 80);
        std::set<uint32_t> starts;
        for (auto& q : requests) {
            q = {id(), id()};
            starts.insert(q.from);
        }
        auto oracle = reference(n, links, requests);
        std::vector<Distance> out(requests.size());
        for (auto method : {Method::per_request, Method::by_origin, Method::remember}) {
            CHECK(solver.solve(i, n, links, requests, out, method, stats));
            CHECK(out == oracle);
            CHECK(stats.searches == (method == Method::per_request ? requests.size() : starts.size()));
        }
        std::fill(out.begin(), out.end(), Distance{});
        CHECK(solver.solve(i, n, links, requests, out, Method::remember, stats));
        CHECK(stats.hit && out == oracle);
        const auto limit = (rng() % (n + 1)) * n * sizeof(std::uint64_t);
        OriginCache cache(limit);
        RowStats rows;
        for (int round = 0; round < 5; ++round) {
            for (auto& q : requests) {
                q.to = id();
                if (round == 2) q.from = id();
            }
            if (round == 3 && !links.empty()) links.back().cost ^= 1;
            CHECK(cache.solve(i, n, links, requests, out, rows));
            CHECK(rows.row_bytes <= limit);
            CHECK(out == reference(n, links, requests));
        }
    }
}
} // namespace

int main() {
    transitions();
    changing_targets();
    largest_path();
    hard_limit();
    directed_changes();
    differential_edits();
    random_graphs();
}
