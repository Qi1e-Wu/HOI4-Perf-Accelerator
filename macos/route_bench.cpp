#include "routes.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>

namespace {
using namespace hoi4::routes;

struct Railway {
    uint32_t nodes = 0;
    std::vector<Link> links;
    std::vector<uint32_t> stations;

    void add(uint32_t a, uint32_t b) {
        if (a >= 65536 || b >= 65536 || links.size() >= (1u << 20))
            throw std::runtime_error("railway exceeds graph limits");
        nodes = std::max({nodes, a + 1, b + 1});
        // The file only supplies topology here. No assumptions about actual
        // throughput, access rights or effective cost in the running game.
        links.push_back({a, b, 1});
        links.push_back({b, a, 1});
        stations.push_back(a);
        stations.push_back(b);
    }
};

Railway read_map(std::istream& in) {
    Railway railway;
    std::string line;
    while (std::getline(in, line)) {
        if (line.starts_with("\xEF\xBB\xBF")) line.erase(0, 3);
        if (auto comment = line.find('#'); comment != std::string::npos) line.resize(comment);
        if (line.find_first_not_of(" \t\r") == std::string::npos) continue;
        std::istringstream fields(line);
        uint32_t level, count, previous;
        if (!(fields >> level >> count >> previous) || !level || count < 2 || count > 65536)
            throw std::runtime_error("invalid railway record");
        for (uint32_t i = 1; i < count; ++i) {
            uint32_t current;
            if (!(fields >> current)) throw std::runtime_error("missing railway station");
            railway.add(previous, current);
            previous = current;
        }
        std::string extra;
        if (fields >> extra) throw std::runtime_error("extra railway fields");
    }
    if (in.bad() || railway.links.empty()) throw std::runtime_error("unreadable or empty map");
    std::sort(railway.stations.begin(), railway.stations.end());
    auto last = std::unique(railway.stations.begin(), railway.stations.end());
    railway.stations.erase(last, railway.stations.end());
    return railway;
}

void bench(const Railway& map, uint32_t n, int repeats) {
    const auto count = map.stations.size();
    const auto sources = std::min<std::size_t>(20, count);
    std::vector<Request> queries;
    for (uint32_t i = 0; i < n; ++i) {
        const auto from = map.stations[i % sources * count / sources];
        const auto to = map.stations[(i * 7919u + 101u) % count];
        queries.push_back({from, to});
    }
    std::vector<Distance> expected(n), actual(n);
    Solver solver;
    Stats stats;
    if (!solver.solve(1, map.nodes, map.links, queries, expected, Method::by_origin, stats))
        throw std::runtime_error("reference failed");
    const auto reachable = std::count_if(expected.begin(), expected.end(),
                                         [](auto d) { return d.cost >= 0; });
    std::puts("vertices,directed_edges,queries,reachable,method,round,searches,elapsed_us");
    for (int round = 0; round < repeats; ++round) {
        for (int j = 0; j < 3; ++j) {
            const auto k = (round + j) % 3;
            constexpr Method methods[]{Method::per_request, Method::by_origin, Method::remember};
            constexpr const char* labels[]{"per_request", "by_origin", "remember"};
            solver.reset();
            const auto measure = [&](const char* name, bool hit) {
                const auto start = std::chrono::steady_clock::now();
                const bool ok = solver.solve(1, map.nodes, map.links, queries, actual, methods[k], stats);
                const auto elapsed = std::chrono::steady_clock::now() - start;
                if (!ok || actual != expected || stats.hit != hit ||
                    stats.searches != (hit ? 0 : (k == 0 ? n : sources)))
                    throw std::runtime_error("distance or search count mismatch");
                const auto us = std::chrono::duration<double, std::micro>(elapsed).count();
                std::printf("%zu,%zu,%u,%zu,%s,%d,%u,%.3f\n", count, map.links.size(), n,
                            static_cast<std::size_t>(reachable), name, round, stats.searches, us);
            };
            measure(labels[k], false);
            if (k == 2) measure("exact_repeat", true);
        }
    }
}

// Every round changes all destinations. A zero period means constant link
// costs. Otherwise alter one directed link at that interval, in place.
void changing(const Railway& original_map, uint32_t n, int rounds) {
    const auto count = original_map.stations.size();
    const auto origins = std::min<std::size_t>(20, count);
    std::vector<Request> work(n);
    std::vector<Distance> expected(n), actual(n);
    std::puts("stations,nodes,origins,queries,period,round,grouped_us,cached_us,searches,reused,row_bytes,invalidated,proven");
    for (int period : {0, 10, 1}) {
        Railway map = original_map;  // Keep edits in each scenario independent.
        Solver plain;
        OriginCache cache;
        Stats base;
        RowStats rows;
        for (int round = 0; round < rounds; ++round) {
            if (period && round && !(round % period))
                map.links[(round * 23u) % map.links.size()].cost += 1;
            for (uint32_t i = 0; i < n; ++i) {
                work[i] = {map.stations[i % origins * count / origins],
                           map.stations[(i * 7919u + 101u + round) % count]};
            }
            const auto timed = [](auto run) {
                const auto start = std::chrono::steady_clock::now();
                if (!run()) throw std::runtime_error("railway calculation failed");
                return std::chrono::duration<double, std::micro>(
                           std::chrono::steady_clock::now() - start).count();
            };
            const auto solve = [&] {
                return plain.solve(1, map.nodes, map.links, work, expected, Method::by_origin, base);
            };
            const auto lookup = [&] {
                return cache.solve(1, map.nodes, map.links, work, actual, rows);
            };
            double original, optimized;
            if (round % 2) {
                optimized = timed(lookup);
                original = timed(solve);
            } else {
                original = timed(solve);
                optimized = timed(lookup);
            }
            if (actual != expected || rows.searches > origins ||
                (round < 2 && rows.reused_requests) || (!rows.searches && rows.reused_requests != n) ||
                (period == 0 && round >= 2 && rows.searches) ||
                rows.row_bytes > origins * map.nodes * sizeof(std::uint64_t))
                throw std::runtime_error("changing railway result mismatch");
            std::printf("%zu,%u,%zu,%u,%d,%d,%.3f,%.3f,%u,%u,%zu,%u,%u\n", count, map.nodes, origins,
                        n, period, round, original, optimized, rows.searches, rows.reused_requests,
                        rows.row_bytes, rows.invalidated, rows.proven);
        }
    }
}
} // namespace

int main(int argc, char** argv) try {
    if (argc == 2 && std::string_view(argv[1]) == "--check") {
        std::istringstream sample("\xEF\xBB\xBF" "2 3 3 4 5\r\n1 2 4 6 # comment\n3 2 9 10\n");
        const auto small = read_map(sample);
        bench(small, 100, 2);
        changing(small, 100, 12);
        for (auto bad : {"", "1 4 2", "2 2 1 2 3", "1 2 1 65536", "2 -1 1 2"}) {
            std::istringstream file(bad);
            try {
                (void)read_map(file);
                return 1;
            } catch (const std::runtime_error&) {
            }
        }
        return 0;
    }
    if (argc == 3 && std::string_view(argv[1]) == "--changing") {
        std::ifstream file(argv[2]);
        changing(read_map(file), 2500, 60);
        return 0;
    }
    if (argc != 2) {
        std::fputs("usage: hoi4_rail_bench [--changing] PATH_TO_RAILWAYS_TXT | --check\n", stderr);
        return 2;
    }
    std::ifstream file(argv[1]);
    bench(read_map(file), 2500, 5);
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "%s\n", e.what());
    return 1;
}
