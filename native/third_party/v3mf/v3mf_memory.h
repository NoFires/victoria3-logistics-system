/* SPDX-License-Identifier: MIT
 * Process memory diagnostics service (v3mf.memory.v1).
 *
 * Independent of built-in v3_memory optimization plugin; remains 100%
 * available even when all built-in performance plugins are disabled.
 */
#ifndef V3MF_MEMORY_H
#define V3MF_MEMORY_H

#ifndef V3MF_H
#include "v3mf.h"
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define V3MF_MEMORY_SERVICE "v3mf.memory.v1"
#define V3MF_MEMORY_VERSION 1u

typedef struct V3MF_MemoryStats {
    uint32_t struct_size;            /* Must be set to sizeof(V3MF_MemoryStats) by caller */
    uint32_t page_fault_count;       /* PROCESS_MEMORY_COUNTERS_EX.PageFaultCount */
    uint64_t private_bytes;          /* PROCESS_MEMORY_COUNTERS_EX.PrivateUsage */
    uint64_t working_set_bytes;      /* PROCESS_MEMORY_COUNTERS_EX.WorkingSetSize */
    uint64_t peak_working_set_bytes; /* PROCESS_MEMORY_COUNTERS_EX.PeakWorkingSetSize */
    uint64_t pagefile_bytes;         /* PROCESS_MEMORY_COUNTERS_EX.PagefileUsage */
} V3MF_MemoryStats;

V3MF_STATIC_ASSERT(offsetof(V3MF_MemoryStats, struct_size) == 0, "V3MF_MemoryStats.struct_size");
V3MF_STATIC_ASSERT(offsetof(V3MF_MemoryStats, page_fault_count) == 4, "V3MF_MemoryStats.page_fault_count");
V3MF_STATIC_ASSERT(offsetof(V3MF_MemoryStats, private_bytes) == 8, "V3MF_MemoryStats.private_bytes");
V3MF_STATIC_ASSERT(offsetof(V3MF_MemoryStats, working_set_bytes) == 16, "V3MF_MemoryStats.working_set_bytes");
V3MF_STATIC_ASSERT(offsetof(V3MF_MemoryStats, peak_working_set_bytes) == 24, "V3MF_MemoryStats.peak_working_set_bytes");
V3MF_STATIC_ASSERT(offsetof(V3MF_MemoryStats, pagefile_bytes) == 32, "V3MF_MemoryStats.pagefile_bytes");
V3MF_STATIC_ASSERT(sizeof(V3MF_MemoryStats) == 40, "V3MF_MemoryStats size");

typedef struct V3MF_Memory {
    uint32_t struct_size;
    uint32_t abi_version; /* V3MF_MEMORY_VERSION (1u) */

    /* Thread-safe snapshot of current process memory counters.
     * Caller must initialize out->struct_size = sizeof(*out). */
    int (*query_process)(V3MF_MemoryStats *out);
} V3MF_Memory;

V3MF_STATIC_ASSERT(offsetof(V3MF_Memory, struct_size) == 0, "V3MF_Memory.struct_size");
V3MF_STATIC_ASSERT(offsetof(V3MF_Memory, abi_version) == 4, "V3MF_Memory.abi_version");
V3MF_STATIC_ASSERT(offsetof(V3MF_Memory, query_process) == 8, "V3MF_Memory.query_process");
V3MF_STATIC_ASSERT(sizeof(V3MF_Memory) == 16, "V3MF_Memory size");

static inline int v3mf_memory_valid(const V3MF_Memory *m) {
    return m && m->struct_size >= sizeof(*m) && m->abi_version == V3MF_MEMORY_VERSION &&
           m->query_process;
}

static inline const V3MF_Memory *v3mf_memory_get(const V3MF_API *api) {
    if (!V3MF_HAS(api, get_service)) return NULL;
    const V3MF_Memory *m = (const V3MF_Memory *)api->get_service(V3MF_MEMORY_SERVICE);
    return v3mf_memory_valid(m) ? m : NULL;
}

#ifdef __cplusplus
}
#endif

#endif /* V3MF_MEMORY_H */
