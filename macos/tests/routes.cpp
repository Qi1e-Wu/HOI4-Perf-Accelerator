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
    std::vector<Distance> table(n * n);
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
    }
}
} // namespace

int main() {
    transitions();
    random_graphs();
}
