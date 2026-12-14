#pragma once
#include <cstdint>
#include <span>
#include <vector>

namespace hoi4::routes {
using std::uint32_t;

// Fully decoded directed graph. Each edge already incorporates access and
// effective cost for this query context. Omit edges that are not traversable.
struct Link {
    uint32_t from, to, cost;
    bool operator==(const Link&) const = default;
};
struct Request {
    uint32_t from, to;
    bool operator==(const Request&) const = default;
};
struct Distance {
    std::int64_t cost = -1; // unreachable
    uint32_t hops = 0;
    bool operator==(const Distance&) const = default;
};

enum class Method { per_request, by_origin, remember };
struct Stats {
    uint32_t searches = 0;
    bool hit = false;
};

// Single owner, stable inputs for each call. No game pointers retained. Never
// share an instance between workers without external synchronization.
class Solver {
    std::uint64_t session_ = 0;
    uint32_t nodes_ = 0;
    std::vector<Link> links_;
    std::vector<Request> requests_;
    std::vector<Distance> previous_;

  public:
    // No partial output on a rejected input or allocation failure.
    [[nodiscard]] bool solve(std::uint64_t session, uint32_t nodes, std::span<const Link> links,
                             std::span<const Request> requests, std::span<Distance> output,
                             Method method, Stats& stats);
    void reset() noexcept;
};

} // namespace hoi4::routes
