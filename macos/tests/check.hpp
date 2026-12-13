#pragma once

#include <cstdio>
#include <cstdlib>

// Keep checks and the calls they verify in Release builds.
#define CHECK(expr)                                                                                \
    do {                                                                                           \
        if (!(expr)) {                                                                             \
            std::fprintf(stderr, "%s:%d: %s failed\n", __FILE__, __LINE__, #expr);                 \
            std::abort();                                                                          \
        }                                                                                          \
    } while (false)
