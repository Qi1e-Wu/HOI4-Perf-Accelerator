#ifndef HOI4_MACOS_AIR_ADAPTER_H
#define HOI4_MACOS_AIR_ADAPTER_H

#include "compute.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Opt-in host interface. No game pointers or C++ containers cross this ABI. */
enum {
    HPA_AIR_ADAPTER_V1 = 1,
    HPA_AIR_MISSING = 100, HPA_AIR_INCOMPATIBLE, HPA_AIR_INCOMPLETE,
    HPA_AIR_UNVERIFIED, HPA_AIR_MISMATCH, HPA_AIR_DECLINED,
    HPA_AIR_PREFER_ORIGINAL
};

typedef struct {
    uint64_t requests, prepared, batches, compared, mismatches;
    uint64_t offered, accepted, changed_flags, discarded;
} HpaAirStats;

/* Under the host's exclusive barrier, recheck the session and revision, then
 * atomically adopt the entire region-major result. Return 1 only after success,
 * 0 without changes otherwise. No exceptions or retained pointers. */
typedef int32_t (*HpaAirAccept)(void *context, HpaFrame stamp, const uint8_t *flags,
                                uint32_t countries, uint32_t regions);

typedef struct {
    uint32_t version, bytes;
    /* Open once per new game or reload. Revisions are nonzero, strictly
     * increasing input snapshots chosen by the host within that session. */
    int32_t (*open)(uint64_t *session);
    /* Supply stable input for this call only. One outstanding phase. */
    int32_t (*prepare)(HpaFrame stamp, const HpaAir *input, uint32_t step);
    /* Call on one or more host workers. Each drains disjoint batches. Join
     * them all before compare, publish, cancel, close or unloading the adapter. */
    int32_t (*work)(HpaFrame stamp);
    /* Complete a shadow phase under the host barrier. Mismatch disables the
     * session. A successful comparison is required before live publication. */
    int32_t (*compare)(HpaFrame stamp, HpaFrame current, const uint8_t *reference,
                       uint32_t count);
    /* Offer one later phase to the host. Declined results cannot be retried. */
    int32_t (*publish)(HpaFrame stamp, HpaAirAccept accept, void *context);
    int32_t (*cancel)(HpaFrame stamp);
    int32_t (*stats)(uint64_t session, HpaAirStats *out);
    int32_t (*close)(uint64_t session);
} HpaAirAdapter;

typedef const HpaAirAdapter *(*HpaGetAirAdapter)(uint32_t version, uint32_t bytes);
__attribute__((visibility("default")))
const HpaAirAdapter *hpa_get_air_adapter(uint32_t version, uint32_t bytes);

#ifdef __cplusplus
}
#endif
#endif
