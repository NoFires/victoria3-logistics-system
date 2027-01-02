/* SPDX-License-Identifier: MIT
 * Optional performance services. The verified runtime publishes boot before
 * early initialization. Providers publish immutable tables via register_service.
 * Query again after service removal. No ownership crosses the DLL boundary.
 */
#ifndef V3MF_PERFORMANCE_H
#define V3MF_PERFORMANCE_H
#ifndef V3MF_H
#include "v3mf.h"
#endif

#define V3PERF_BOOT_SERVICE        "v3perf.boot.v1"
#define V3PERF_SCHEDULER_SERVICE   "v3perf.scheduler.v1"
#define V3PERF_MEMORY_SERVICE      "v3perf.memory.v1"
#define V3PERF_SIMULATION_SERVICE  "v3perf.simulation.v1"
#define V3PERF_RENDERING_SERVICE   "v3perf.rendering.v1"
#define V3PERF_DIAGNOSTICS_SERVICE "v3perf.diagnostics.v1"

typedef struct V3PerfBootV1 {
    uint32_t struct_size, abi_version;
    uint64_t requested;
    int record, explicit_mode, profile;
} V3PerfBootV1;

static inline const V3PerfBootV1 *v3perf_boot_get(const V3MF_API *api) {
    if (!V3MF_HAS(api, get_service)) return NULL;
    const V3PerfBootV1 *b = (const V3PerfBootV1 *)api->get_service(V3PERF_BOOT_SERVICE);
    return b && b->struct_size >= sizeof(*b) && b->abi_version == 1u ? b : NULL;
}

/* sample() runs once per second. stop() must be idempotent. */
typedef struct V3PerfSchedulerV1 {
    uint32_t struct_size, abi_version;
    unsigned (*sample)(void);
    void (*stop)(void);
    int active;
} V3PerfSchedulerV1;

/* snapshot and commit fill 3 and 4 caller-owned values, respectively. */
typedef struct V3PerfMemoryV1 {
    uint32_t struct_size, abi_version;
    uint64_t mask;
    int (*snapshot)(int *);
    int (*commit)(unsigned long long *);
} V3PerfMemoryV1;

/* Feature selections are consumed once before the startup barrier opens.
 * Changes take effect on restart. The requested mask is an upper bound. */
typedef struct V3PerfSimulationV1 {
    uint32_t struct_size, abi_version;
    uint64_t mask;
    int player_paths;
    uint32_t wait_rounds, wait_cap;
    double pause_ns;
} V3PerfSimulationV1;

typedef struct V3PerfRenderingV1 {
    uint32_t struct_size, abi_version;
    uint64_t mask;
    int scene_caches;
    uint32_t pace_ms, pace_max_ms, mp_pace_ms;
} V3PerfRenderingV1;

/* write borrows the trace path, three memory values and 66 counters only for
 * this call on the sampling thread. It must not retain any of the pointers. */
typedef struct V3PerfDiagnosticsV1 {
    uint32_t struct_size, abi_version;
    uint64_t mask;
    void (*write)(const wchar_t *, uint64_t, unsigned, int, const int *, const unsigned long long *);
} V3PerfDiagnosticsV1;

#endif
