// Ahead-of-time precomputation for the game's normal decision/trigger syntax.
// Only fixed membership is evaluated here. Ownership stays in the game.
#include "bit_matrix.h"

#include <algorithm>
#include <bit>
#include <cstdint>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <vector>

namespace {
void require(bool ok) {
    if (!ok) throw std::invalid_argument("invalid finite state selector");
}

int read_number(int low, int high) {
    int x = 0;
    require(bool(std::cin >> x) && x >= low && x <= high);
    return x;
}

// Rows are topologically sorted. Positive terms are literal state IDs and
// -k includes the k-th earlier alias (one-based). Dynamic predicates have
// no encoding. Limits bound matrix storage to less than 13 MiB.
void compile() {
    const int count = read_number(1, 99999);
    const int rows = read_number(1, 1024);
    std::vector<int> states(count);
    int last = 0;
    for (auto& id : states) {
        id = read_number(last + 1, 99999);
        last = id;
    }

    eng::algo::BitMatrix membership(rows, count);
    std::vector<char> types(rows);
    int remaining = 1 << 18;
    int outputs = 0;
    std::ostringstream text;
    for (int r = 0; r < rows; ++r) {
        auto& type = types[r];
        require(bool(std::cin >> type) && (type == 'A' || type == 'D' || type == 'T'));
        const int terms = read_number(1, remaining);
        remaining -= terms;
        if (type == 'D') require(terms == 1);
        auto* dest = membership.RowWords(r);
        for (int t = 0; t < terms; ++t) {
            const int value = read_number(-r, 99999);
            require(value != 0);
            if (value < 0) {
                const int source = -value - 1;
                require(type != 'D' && types[source] == 'A');
                const auto* bits = membership.RowWords(source);
                for (std::size_t w = 0; w < membership.WordsPerRow(); ++w) dest[w] |= bits[w];
            } else {
                const auto pos = std::lower_bound(states.begin(), states.end(), value);
                require(pos != states.end() && *pos == value);
                membership.Set(r, pos - states.begin());
            }
        }

        int size = 0;
        if (type != 'A') {
            require(++outputs <= 192);
            text << (type == 'D' ? "targets = { " : "AND = { ");
        }
        for (std::size_t w = 0; w < membership.WordsPerRow(); ++w) {
            for (auto bits = dest[w]; bits; bits &= bits - 1) {
                require(++size <= 512);
                if (type == 'A') continue;
                const int id = states[w * 64 + std::countr_zero(bits)];
                text << id;
                if (type == 'T') text << " = { is_fully_controlled_by = ROOT }";
                text << ' ';
            }
        }
        require(size > 0);
        if (type != 'A') text << (type == 'D' ? "} \n" : "}\n");
    }
    std::cin >> std::ws;
    require(outputs && std::cin.eof() && !std::cin.bad());
    // Publish only a complete, valid compilation. The consumer checks every
    // replacement against the independent reference before creating any files.
    std::cout << text.str() << std::flush;
    require(bool(std::cout));
}
} // namespace

int main() try {
    compile();
    return 0;
} catch (const std::exception& e) {
    std::cerr << "State compilation failed: " << e.what() << '\n';
    return 1;
}
