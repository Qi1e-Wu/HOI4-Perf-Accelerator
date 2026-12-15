/* Plain C host. Only this host decides whether to adopt a candidate. */
#include "air_adapter.h"

#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(x) do { if (!(x)) { \
    fprintf(stderr, "line %d: %s\n", __LINE__, #x); exit(1); \
} } while (0)

static const HpaAirAdapter *api;
static uint32_t sizes[] = {2, 1};
static HpaWing wings[] = {{0, 2, 1, 0}, {1, 4, 1, 1}, {1, 2, 1, 1}};
static int32_t targets[] = {0, 2, 1, 2, 3, 4, 0, 2};
static uint8_t flags[] = {0, 0, 0, 0, 0, 0, 9, 0};
static const uint8_t expected[] = {0, 0, 0, 1, 1, 0, 9, 0};
static HpaAir input = {4, 2, 3, 8, 8, sizes, wings, targets, flags};

typedef struct {
    HpaFrame current;
    uint8_t live[8];
    int calls;
} Host;

static int32_t adopt(void *context, HpaFrame stamp, const uint8_t *result,
                     uint32_t countries, uint32_t regions) {
    Host *host = context;
    CHECK(countries == 4 && regions == 2 && result != flags);
    CHECK(!memcmp(result, expected, sizeof expected));
    ++host->calls;
    /* Reentrant calls cannot invalidate the offered bytes or run it twice. */
    HpaAirStats s;
    CHECK(api->stats(stamp.session, &s) == HPA_OK && s.offered == (uint64_t)host->calls);
    CHECK(api->close(stamp.session) == HPA_BUSY);
    CHECK(api->work(stamp) == HPA_BUSY && api->cancel(stamp) == HPA_BUSY);
    CHECK(api->publish(stamp, adopt, context) == HPA_BUSY);
    if (host->current.session != stamp.session || host->current.revision != stamp.revision)
        return 0;
    memcpy(host->live, result, sizeof host->live);
    return 1;
}

static void phase(HpaFrame stamp) {
    CHECK(api->prepare(stamp, &input, 3) == HPA_OK);
    CHECK(api->work(stamp) == HPA_OK);
}

static void check_session(void) {
    HpaFrame f = {0, 1};
    uint64_t other = 17;
    CHECK(api->open(NULL) == HPA_INVALID && api->open(&f.session) == HPA_OK && f.session);
    CHECK(api->open(&other) == HPA_BUSY && other == 17);
    Host host = {f, {0}, 0};
    memcpy(host.live, flags, sizeof flags);
    CHECK(api->prepare(f, &input, 3) == HPA_OK);
    HpaFrame future = {f.session, 2};
    CHECK(api->prepare(future, &input, 3) == HPA_BUSY);
    CHECK(api->publish(f, adopt, &host) == HPA_AIR_INCOMPLETE && !host.calls);
    CHECK(api->work(f) == HPA_OK);
    CHECK(api->publish(f, adopt, &host) == HPA_AIR_UNVERIFIED && !host.calls);
    CHECK(api->compare(f, f, expected, 7) == HPA_INVALID);
    CHECK(api->compare(f, f, expected, 8) == HPA_OK);
    CHECK(api->publish(f, adopt, &host) == HPA_STALE && !host.calls);
    CHECK(api->prepare(f, &input, 3) == HPA_STALE);

    f.revision++;
    phase(f);
    CHECK(api->publish(f, adopt, &host) == HPA_AIR_DECLINED && host.calls == 1);
    CHECK(!memcmp(host.live, flags, sizeof flags));
    CHECK(api->publish(f, adopt, &host) == HPA_STALE && host.calls == 1);

    f.revision++;
    host.current = f;
    CHECK(api->prepare(f, &input, UINT32_MAX) == HPA_OK);
    /* No host inputs are retained. Mutating the source cannot alter this result. */
    targets[4] = 2;
    flags[0] = 7;
    CHECK(api->work(f) == HPA_OK && api->work(f) == HPA_OK);
    targets[4] = 3;
    flags[0] = 0;
    CHECK(api->publish(f, NULL, NULL) == HPA_INVALID);
    CHECK(api->publish(f, adopt, &host) == HPA_OK && host.calls == 2);
    CHECK(!memcmp(host.live, expected, sizeof expected));
    CHECK(api->publish(f, adopt, &host) == HPA_STALE && host.calls == 2);
    HpaAirStats s;
    CHECK(api->stats(f.session, &s) == HPA_OK);
    CHECK(s.requests == 3 && s.prepared == 3 && s.batches == 5 && s.compared == 1);
    CHECK(s.offered == 2 && s.accepted == 1 && s.changed_flags == 2 && s.discarded == 1);

    f.revision++;
    phase(f);
    CHECK(api->compare(f, host.current, expected, 8) == HPA_STALE);
    CHECK(api->work(f) == HPA_STALE);
    f.revision++;
    phase(f);
    CHECK(api->cancel(f) == HPA_OK && api->cancel(f) == HPA_STALE);
    f.revision++;
    phase(f);
    CHECK(api->compare(f, f, flags, 8) == HPA_AIR_MISMATCH);
    f.revision++;
    CHECK(api->prepare(f, &input, 3) == HPA_AIR_MISMATCH);
    CHECK(api->stats(f.session, &s) == HPA_OK && s.mismatches == 1 && s.discarded == 4);
    CHECK(api->close(f.session) == HPA_OK && api->stats(f.session, &s) == HPA_STALE);

    CHECK(api->open(&other) == HPA_OK && other != f.session);
    CHECK(api->prepare(f, &input, 3) == HPA_STALE);
    HpaFrame next = {other, 1};
    CHECK(api->prepare(next, &input, 0) == HPA_INVALID);
    CHECK(api->prepare(next, &input, 1) == HPA_STALE);
    next.revision++;
    input.regions = UINT32_MAX;
    CHECK(api->prepare(next, &input, 1) == HPA_LIMIT);
    input.regions = 2;
    next.revision++;
    sizes[1] = 2;
    CHECK(api->prepare(next, &input, 1) == HPA_INVALID);
    sizes[1] = 1;
    next.revision++;
    phase(next);
    CHECK(api->work(f) == HPA_STALE && api->cancel(f) == HPA_STALE);
    CHECK(api->close(f.session) == HPA_STALE);
    CHECK(api->publish(next, adopt, &host) == HPA_AIR_UNVERIFIED);
    CHECK(api->close(other) == HPA_OK && api->close(other) == HPA_STALE);
}

int main(int argc, char **argv) {
    CHECK(argc == 2 || argc == 3);
    void *lib = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL | RTLD_FIRST);
    if (!lib) fprintf(stderr, "%s\n", dlerror());
    CHECK(lib);
    HpaGetAirAdapter get = (HpaGetAirAdapter)dlsym(lib, "hpa_get_air_adapter");
    CHECK(get && !get(0, sizeof(*api)) && !get(HPA_AIR_ADAPTER_V1, sizeof(*api) - 1));
    api = get(HPA_AIR_ADAPTER_V1, sizeof(*api));
    CHECK(api && api->version == HPA_AIR_ADAPTER_V1 && api->bytes == sizeof(*api));
    if (argc == 3) {
        uint64_t id = 0;
        int expected = -1;
        if (!strcmp(argv[2], "missing")) expected = HPA_AIR_MISSING;
        if (!strcmp(argv[2], "failed")) expected = HPA_UNAVAILABLE;
        if (!strcmp(argv[2], "incompatible")) expected = HPA_AIR_INCOMPATIBLE;
        CHECK(expected >= 0 && api->open(&id) == expected && !id);
    } else {
        check_session();
        puts("Independent C host passed air shadow, adoption, refusal and reload checks");
    }
    CHECK(dlclose(lib) == 0);
}
