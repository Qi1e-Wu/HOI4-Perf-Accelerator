/* A plain C host. No static link to the SDK or the implementation. */
#include "compute.h"
#include <dlfcn.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

_Static_assert(sizeof(HpaWing) == 12 && offsetof(HpaWing, active) == 8, "air input ABI");
_Static_assert(sizeof(HpaLink) == 12 && sizeof(HpaQuery) == 8, "rail input ABI");
_Static_assert(sizeof(HpaDistance) == 16 && offsetof(HpaDistance, hops) == 8, "rail output ABI");
_Static_assert(sizeof(HpaZone) == 4 && offsetof(HpaZone, avoid) == 2, "sea output ABI");
_Static_assert(sizeof(HpaPort) == 4, "port ABI");

#define CHECK(x) do { if (!(x)) { \
    fprintf(stderr, "line %d: %s\n", __LINE__, #x); exit(1); \
} } while (0)

static void check_air(const HpaApi *api, HpaFrame frame) {
    uint32_t sizes[] = {3, 0, 1};
    HpaWing wings[] = {{0, 2, 1, 0}, {1, 5, 1, 1}, {1, 1, 0, 1}, {2, 1, 1, 1}};
    int32_t targets[] = {0, 2, -1, 2, 3, 1, 4, 1, 0};
    uint8_t flags[12] = {9}, result[12] = {0};
    const uint8_t expected[12] = {9, 0, 0, 1, 0, 0, 0, 0, 1};
    HpaAir a = {4, 3, 4, 9, 12, sizes, wings, targets, flags};
    CHECK(api->air(frame, &a, result, 12) == HPA_OK);
    CHECK(!memcmp(result, expected, 12) && !flags[3]);
    /* A zero first match is final. Same input addresses, changed data. */
    wings[0].active = 0;
    CHECK(api->air(frame, &a, result, 12) == HPA_OK && result[2] == 1);

    uint8_t sentinel[12];
    memset(sentinel, 37, 12);
    memcpy(result, sentinel, 12);
    CHECK(api->air(frame, &a, result, 11) == HPA_INVALID);
    a.regions = UINT32_MAX;
    CHECK(api->air(frame, &a, result, 12) == HPA_LIMIT);
    a.regions = 3;
    sizes[2] = UINT32_MAX;
    CHECK(api->air(frame, &a, result, 12) == HPA_INVALID);
    sizes[2] = 0;
    CHECK(api->air(frame, &a, result, 12) == HPA_INVALID);
    sizes[2] = 1;
    wings[3].target_count = UINT32_MAX;
    CHECK(api->air(frame, &a, result, 12) == HPA_INVALID);
    wings[3].target_count = 0;
    CHECK(api->air(frame, &a, result, 12) == HPA_INVALID);
    wings[3].target_count = 1;
    wings[3].output = 2;
    CHECK(api->air(frame, &a, result, 12) == HPA_INVALID);
    CHECK(!memcmp(result, sentinel, 12));
    uint32_t empty = 0;
    const HpaAir no_wings = {4, 1, 0, 0, 4, &empty, NULL, NULL, flags};
    CHECK(api->air(frame, &no_wings, result, 4) == HPA_OK && !memcmp(result, flags, 4));
}

static void check_plan(const HpaApiV2 *api, HpaFrame frame, HpaFrame stale) {
    uint32_t sizes[] = {3, 0, 1};
    HpaWing wings[] = {{0, 2, 1, 0}, {1, 5, 1, 1}, {1, 1, 0, 1}, {2, 1, 1, 1}};
    int32_t targets[] = {0, 2, -1, 2, 3, 1, 4, 1, 0};
    HpaAirRoster a = {4, 3, 4, 9, sizes, wings, targets};
    uint64_t out[4] = {17, 17, 17, 17};
    const uint64_t expected[] = {4, 0, 0, 1};
    CHECK(api->prepare_air(frame, &a, out, 4) == HPA_OK);
    CHECK(!memcmp(out, expected, sizeof out));
    CHECK(api->prepare_air(stale, &a, out, 4) == HPA_STALE);
    CHECK(api->prepare_air(frame, NULL, out, 4) == HPA_INVALID);
    CHECK(api->prepare_air(frame, &a, NULL, 4) == HPA_INVALID);
    CHECK(api->prepare_air(frame, &a, out, 3) == HPA_INVALID);
    CHECK(api->prepare_air(frame, &a, out, UINT32_MAX) == HPA_INVALID);
    a.regions = UINT32_MAX;
    CHECK(api->prepare_air(frame, &a, out, 4) == HPA_LIMIT);
    a.regions = 3;
    a.targets = NULL;
    CHECK(api->prepare_air(frame, &a, out, 4) == HPA_INVALID);
    a.targets = targets;
    wings[3].active = 2;
    CHECK(api->prepare_air(frame, &a, out, 4) == HPA_INVALID);
    wings[3].active = 0;
    wings[3].target_count = UINT32_MAX;
    CHECK(api->prepare_air(frame, &a, out, 4) == HPA_INVALID);
    CHECK(!memcmp(out, expected, sizeof out));
    wings[3].target_count = 1;
    wings[0].active = 0;
    CHECK(api->prepare_air(frame, &a, out, 4) == HPA_OK);
    CHECK(out[0] == 0 && out[1] == 0 && out[2] == 1 && out[3] == 1);
    wings[1].active = 0;
    CHECK(api->prepare_air(frame, &a, out, 4) == HPA_OK);
    CHECK(!(out[0] | out[1] | out[2] | out[3]));
}

static void check_rail(const HpaApi *api, HpaFrame frame) {
    HpaLink links[] = {{0, 1, 4}, {1, 2, 0}, {0, 2, 6}};
    HpaQuery requests[] = {{0, 2}, {0, 1}, {0, 3}};
    HpaRail r = {4, 3, 3, links, requests};
    HpaRailStats s;
    HpaDistance distances[3];
    for (int i = 0; i < 3; ++i) {
        CHECK(api->rail(frame, &r, distances, 3, &s) == HPA_OK);
        CHECK(distances[0].cost == 4 && distances[0].hops == 2);
        CHECK(distances[1].cost == 4 && distances[1].hops == 1);
        CHECK(distances[2].cost == -1 && distances[2].hops == 0);
        CHECK(s.searches == (i < 2 ? 1 : 0) && s.reused_queries == (i < 2 ? 0 : 3));
    }
    links[2].cost = 7;
    CHECK(api->rail(frame, &r, distances, 3, &s) == HPA_OK);
    CHECK(s.proven == 1 && s.reused_queries == 3 && s.row_bytes == 32);
    links[2].cost = 4;
    CHECK(api->rail(frame, &r, distances, 3, &s) == HPA_OK);
    CHECK(s.invalidated == 1 && distances[0].cost == 4 && distances[0].hops == 1);

    s.searches = 127;
    distances[1].cost = -33;
    requests[1].to = 4;
    CHECK(api->rail(frame, &r, distances, 3, &s) == HPA_INVALID);
    requests[1].to = 1;
    links[1].to = 4;
    CHECK(api->rail(frame, &r, distances, 3, &s) == HPA_INVALID);
    links[1].to = 2;
    r.nodes = UINT32_MAX;
    CHECK(api->rail(frame, &r, distances, 3, &s) == HPA_LIMIT);
    CHECK(s.searches == 127 && distances[1].cost == -33);
    r.nodes = 4;
    links[2].cost = 6;
    /* Leave a warm entry for the next load, which must still start cold. */
    for (int i = 0; i < 3; ++i) CHECK(api->rail(frame, &r, distances, 3, &s) == HPA_OK);
    CHECK(s.reused_queries == 3);
}

static void check_sea(const HpaApi *api, HpaFrame frame) {
    uint16_t layout[] = {0, 1, UINT16_MAX, UINT16_MAX};
    HpaPort ports[] = {{2, 0}, {3, 1}};
    HpaZone zones[] = {{7, -3}, {8, 4}}, result[4];
    HpaSea sea = {2, 2, 4, 2, layout, zones, ports};
    uint32_t change = 0;
    CHECK(api->sea(frame, &sea, result, 4, &change) == HPA_OK && change == HPA_REBUILT);
    CHECK(result[2].supply == 7 && result[3].avoid == 4);
    result[2].supply = 0;
    CHECK(api->sea(frame, &sea, result, 4, &change) == HPA_OK && change == HPA_UNCHANGED);
    CHECK(result[2].supply == 7);
    sea.port_count = 1;
    zones[1].supply = 10;
    CHECK(api->sea(frame, &sea, result, 4, &change) == HPA_OK && change == HPA_UPDATED);
    CHECK(result[1].supply == 10 && result[3].supply == -1);
    layout[0] = 1;
    CHECK(api->sea(frame, &sea, result, 4, &change) == HPA_OK && change == HPA_REBUILT);
    CHECK(result[0].supply == 10);
    sea.country = 3;
    CHECK(api->sea(frame, &sea, result, 4, &change) == HPA_OK && change == HPA_REBUILT);

    change = 51;
    result[3].supply = 99;
    ports[0].province = 0;
    CHECK(api->sea(frame, &sea, result, 4, &change) == HPA_INVALID);
    layout[0] = 2;
    CHECK(api->sea(frame, &sea, result, 4, &change) == HPA_INVALID);
    sea.provinces = UINT32_MAX;
    CHECK(api->sea(frame, &sea, result, 4, &change) == HPA_LIMIT);
    CHECK(change == 51 && result[3].supply == 99);
}

int main(int argc, char **argv) {
    CHECK(argc == 2);
    void *library = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (!library) fprintf(stderr, "%s\n", dlerror());
    CHECK(library);
    HpaGetApi get = (HpaGetApi)dlsym(library, "hpa_get_api");
    CHECK(get && !get(0, sizeof(HpaApi)) && !get(HPA_ABI_V1, sizeof(HpaApi) - 1));
    const HpaApi *api = get(HPA_ABI_V1, sizeof(HpaApi));
    CHECK(api && api->version == HPA_ABI_V1 && api->bytes == sizeof(HpaApi));
    CHECK(!get(HPA_ABI_V2, sizeof(HpaApi)) && !get(HPA_ABI_V1, sizeof(HpaApiV2)));
    const HpaApiV2 *v2 = (const HpaApiV2 *)get(HPA_ABI_V2, sizeof(HpaApiV2));
    CHECK(v2 && v2->base.version == HPA_ABI_V2 && v2->base.bytes == sizeof(*v2));
    HpaFrame last = {0, 0};
    CHECK(api->begin(NULL) == HPA_INVALID);
    HpaRail empty = {1, 0, 0, NULL, NULL};
    HpaRailStats stats;
    CHECK(api->begin(&last) == HPA_OK);
    CHECK(api->rail(last, &empty, NULL, 0, &stats) == HPA_OK && stats.searches == 0);
    CHECK(api->end(last) == HPA_OK);
    for (int i = 0; i < 2; ++i) {
        HpaFrame frame = {0, 0};
        CHECK(api->begin(&frame) == HPA_OK && frame.session != last.session);
        CHECK(api->begin(&last) == HPA_BUSY);
        CHECK(api->end(last) == HPA_STALE);
        last = frame;
        CHECK(api->advance(last, &frame) == HPA_OK && frame.revision > last.revision);
        CHECK(api->advance(last, &frame) == HPA_STALE);
        CHECK(api->air(last, NULL, NULL, 0) == HPA_STALE);
        CHECK(api->rail(last, NULL, NULL, 0, NULL) == HPA_STALE);
        CHECK(api->sea(last, NULL, NULL, 0, NULL) == HPA_STALE);
        check_air(api, frame);
        check_plan(v2, frame, last);
        check_rail(api, frame);
        check_sea(api, frame);
        CHECK(api->end(frame) == HPA_OK && api->end(frame) == HPA_STALE);
    }
    CHECK(dlclose(library) == 0);
    puts("C host: air, rail, sea, reload and failure paths passed");
    return 0;
}
