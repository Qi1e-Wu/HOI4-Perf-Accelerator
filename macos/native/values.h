#ifndef HOI4_MACOS_VALUES_H
#define HOI4_MACOS_VALUES_H

#include <stdint.h>

/* Share the exact record types with the C++ solvers. These are values, never
 * engine objects. No reinterpretation of buffers between distinct types. */
typedef struct {
    int32_t owner;
    uint32_t target_count;
    uint8_t active, output;
} HpaWing;

typedef struct HpaLink {
    uint32_t from, to, cost;
#if defined(__cplusplus) && __cplusplus >= 202002L
    bool operator==(const HpaLink&) const = default;
#endif
} HpaLink;

typedef struct HpaQuery {
    uint32_t from, to;
#if defined(__cplusplus) && __cplusplus >= 202002L
    bool operator==(const HpaQuery&) const = default;
#endif
} HpaQuery;

typedef struct HpaDistance {
    /* A missing path has cost -1 and zero hops. */
    int64_t cost;
    uint32_t hops;
#if defined(__cplusplus) && __cplusplus >= 202002L
    bool operator==(const HpaDistance&) const = default;
#endif
} HpaDistance;

typedef struct HpaZone {
    int16_t supply, avoid;
#if defined(__cplusplus) && __cplusplus >= 202002L
    bool operator==(const HpaZone&) const = default;
#endif
} HpaZone;

typedef struct HpaPort {
    uint16_t province, region;
#if defined(__cplusplus) && __cplusplus >= 202002L
    bool operator==(const HpaPort&) const = default;
#endif
} HpaPort;

#endif
