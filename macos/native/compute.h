#ifndef HOI4_MACOS_COMPUTE_H
#define HOI4_MACOS_COMPUTE_H

#include "values.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Project ABI for a cooperating host. No pointers to engine objects.
 * Each non-empty buffer must be valid for its declared count until return.
 * Use disjoint input and output buffers. No buffer is retained. Output
 * buffers (including stats) are published on HPA_OK only. */
enum {
    HPA_ABI_V1 = 1,
    HPA_ABI_V2 = 2,
    HPA_OK = 0,
    HPA_INVALID,      /* bad dimensions, values, or missing buffer */
    HPA_LIMIT,        /* configured input limit exceeded */
    HPA_STALE,        /* session closed or frame superseded */
    HPA_BUSY,         /* another call or session owns the library */
    HPA_UNAVAILABLE   /* allocation or calculation failed */
};

typedef struct {
    uint64_t session, revision;
} HpaFrame;

/* One complete air phase, flattened in region, wing, target order.
 * Each active/output value must be 0 or 1. Flags are region-major with
 * exactly countries entries per region. Existing nonzero values survive. */
typedef struct {
    uint32_t countries, regions, wing_count, target_count, flag_count;
    const uint32_t *wings_per_region;
    const HpaWing *wings;
    const int32_t *targets;
    const uint8_t *flags;
} HpaAir;

/* The ordered lists for one air phase, independent of current flags. */
typedef struct {
    uint32_t countries, regions, wing_count, target_count;
    const uint32_t *wings_per_region;
    const HpaWing *wings;
    const int32_t *targets;
} HpaAirRoster;

enum {
    HPA_AIR_COUNTRIES = 4096, HPA_AIR_REGIONS = 4096,
    HPA_AIR_WINGS = 1u << 18, HPA_AIR_TARGETS = 1u << 20
};

/* Only effective directed edges that the caller can traverse. */
typedef struct {
    uint32_t nodes, link_count, query_count;
    const HpaLink *links;
    const HpaQuery *queries;
} HpaRail;

typedef struct {
    uint64_t row_bytes;
    uint32_t searches, reused_queries, evictions, invalidated, proven;
} HpaRailStats;

/* layout[province] is a region index or UINT16_MAX for land.
 * Only land provinces may be ports. Zone values are already calculated. */
typedef struct {
    uint32_t country, regions, provinces, port_count;
    const uint16_t *layout;
    const HpaZone *zones;
    const HpaPort *ports;
} HpaSea;

enum { HPA_REBUILT = 1, HPA_UPDATED, HPA_UNCHANGED };

/* A single session per loaded library. Calls never wait for other calls.
 * Start a new session on every load. Advance before changing the input
 * snapshot. The host must check the frame again under its write barrier
 * before using the results. On failure, use the original implementation. */
typedef struct {
    uint32_t version, bytes;
    int32_t (*begin)(HpaFrame *out);
    int32_t (*advance)(HpaFrame previous, HpaFrame *out);
    int32_t (*end)(HpaFrame frame);
    int32_t (*air)(HpaFrame, const HpaAir *, uint8_t *flags, uint32_t count);
    int32_t (*rail)(HpaFrame, const HpaRail *, HpaDistance *distances, uint32_t count,
                    HpaRailStats *stats);
    int32_t (*sea)(HpaFrame, const HpaSea *, HpaZone *provinces, uint32_t count,
                   uint32_t *change);
} HpaApi;

/* prepare_air writes countries * ceil(regions / 64) words. In row c, bit
 * r%64 of word r/64 means "set the flag to 1 only if it is currently zero".
 * A zero bit never clears a flag. Padding bits are always zero. */
typedef struct {
    HpaApi base;
    int32_t (*prepare_air)(HpaFrame, const HpaAirRoster *, uint64_t *words, uint32_t count);
} HpaApiV2;

typedef const HpaApi *(*HpaGetApi)(uint32_t version, uint32_t bytes);

/* Pass HPA_ABI_V1 and sizeof(HpaApi) or HPA_ABI_V2 and sizeof(HpaApiV2).
 * V2 returns a pointer to its first member, convertible to const HpaApiV2 *.
 * Any other pair returns NULL. */
__attribute__((visibility("default")))
const HpaApi *hpa_get_api(uint32_t version, uint32_t bytes);

#ifdef __cplusplus
}
#endif
#endif
