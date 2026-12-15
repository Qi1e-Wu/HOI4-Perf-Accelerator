/* Emulate a library with an incomplete ABI. Calling any method is an error. */
#include "compute.h"
#include <stdlib.h>

static int32_t unexpected_begin(HpaFrame *frame) {
    (void)frame;
    abort();
}

static int32_t unexpected_advance(HpaFrame frame, HpaFrame *out) {
    (void)frame;
    (void)out;
    abort();
}

static int32_t unexpected_end(HpaFrame frame) {
    (void)frame;
    abort();
}

const HpaApi *hpa_get_api(uint32_t version, uint32_t bytes) {
    static const HpaApiV2 bad = {{HPA_ABI_V2, sizeof(HpaApiV2), unexpected_begin,
                                  unexpected_advance, unexpected_end, NULL, NULL, NULL}, NULL};
    return version == bad.base.version && bytes == bad.base.bytes ? &bad.base : NULL;
}
