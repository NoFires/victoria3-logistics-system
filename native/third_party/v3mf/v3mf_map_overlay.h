/* SPDX-License-Identifier: MIT
 * Optional shared map arrow overlay service (v3mf.map_overlay.v1).
 *
 * Manages the shared 8,192-slot arrow pool with per-plugin ownership isolation,
 * declarative view batches with content-hash reuse and per-frame cold-build
 * budgeting, and permanent RetiredArrowSlots retention after device loss.
 *
 * Strictly on-demand: zero hooks and zero 8,192-slot allocation until used.
 */
#ifndef V3MF_MAP_OVERLAY_H
#define V3MF_MAP_OVERLAY_H

#ifndef V3MF_H
#include "v3mf.h"
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define V3MF_MAP_OVERLAY_SERVICE              "v3mf.map_overlay.v1"
#define V3MF_MAP_OVERLAY_VERSION              1u
#define V3MF_MAP_ARROW_POOL_CAPACITY          8192u
#define V3MF_MAP_DEFAULT_COLD_BUILDS_PER_FRAME 16u
#define V3MF_MAP_DEFAULT_FRAME_BUDGET_US      2000u
#define V3MF_MAP_MAX_STYLE_NAME               64u

#define V3MF_ARROW_FLAG_NONE                  0u
#define V3MF_ARROW_FLAG_VISIBLE               (1u << 0)
#define V3MF_ARROW_FLAG_ANIMATED              (1u << 1)
#define V3MF_ARROW_FLAG_CLIPPED               (1u << 2)

/* Opaque handle: 0 = invalid; high 32 bits = generation (>= 1), low 32 bits = slot index. */
typedef uint64_t V3MF_ArrowHandle;

typedef struct V3MF_MapPoint {
    float x;
    float y;
    float z;
} V3MF_MapPoint;

V3MF_STATIC_ASSERT(sizeof(V3MF_MapPoint) == 12, "V3MF_MapPoint size");

/* Pure C11 POD arrow descriptor. All pointers are borrowed for the call duration. */
typedef struct V3MF_ArrowDesc {
    uint32_t             struct_size;
    uint32_t             flags;            /* V3MF_ARROW_FLAG_* */
    const char          *style_name;       /* Non-empty engine arrow style name */
    uint32_t             rgba;             /* Packed color */
    float                width;            /* Positive line width */
    float                move_length;      /* Texture scroll / flow length */
    float                animation_length; /* Animation cycle length */
    float                clip_length;      /* Head/tail clip length */
    uint32_t             point_count;      /* Must be >= 2 */
    const V3MF_MapPoint *points;           /* Borrowed array of point_count vertices */
    uint64_t             session_gen;      /* 0 = current session; non-zero must match active generation */
} V3MF_ArrowDesc;

V3MF_STATIC_ASSERT(offsetof(V3MF_ArrowDesc, struct_size) == 0, "V3MF_ArrowDesc.struct_size");
V3MF_STATIC_ASSERT(offsetof(V3MF_ArrowDesc, flags) == 4, "V3MF_ArrowDesc.flags");
V3MF_STATIC_ASSERT(offsetof(V3MF_ArrowDesc, style_name) == 8, "V3MF_ArrowDesc.style_name");
V3MF_STATIC_ASSERT(offsetof(V3MF_ArrowDesc, rgba) == 16, "V3MF_ArrowDesc.rgba");
V3MF_STATIC_ASSERT(offsetof(V3MF_ArrowDesc, width) == 20, "V3MF_ArrowDesc.width");
V3MF_STATIC_ASSERT(offsetof(V3MF_ArrowDesc, move_length) == 24, "V3MF_ArrowDesc.move_length");
V3MF_STATIC_ASSERT(offsetof(V3MF_ArrowDesc, animation_length) == 28, "V3MF_ArrowDesc.animation_length");
V3MF_STATIC_ASSERT(offsetof(V3MF_ArrowDesc, clip_length) == 32, "V3MF_ArrowDesc.clip_length");
V3MF_STATIC_ASSERT(offsetof(V3MF_ArrowDesc, point_count) == 36, "V3MF_ArrowDesc.point_count");
V3MF_STATIC_ASSERT(offsetof(V3MF_ArrowDesc, points) == 40, "V3MF_ArrowDesc.points");
V3MF_STATIC_ASSERT(offsetof(V3MF_ArrowDesc, session_gen) == 48, "V3MF_ArrowDesc.session_gen");
V3MF_STATIC_ASSERT(sizeof(V3MF_ArrowDesc) == 56, "V3MF_ArrowDesc size");

/* Declarative view submission descriptor with per-frame progressive cold-build budget. */
typedef struct V3MF_ArrowViewBatch {
    uint32_t              struct_size;
    uint32_t              view_id;         /* Per-owner logical view identifier */
    uint32_t              count;           /* Number of arrow descriptors in `descs` */
    uint32_t              max_cold_builds; /* 0 = default (16 cold builds per frame) */
    uint32_t              frame_budget_us; /* 0 = default (2000 us = 2.0 ms per frame) */
    uint32_t              reserved;        /* Must be 0 */
    const V3MF_ArrowDesc *descs;           /* Borrowed array of `count` descriptors (may be NULL if count==0) */
    uint64_t              session_gen;     /* 0 = current session; non-zero must match active generation */
} V3MF_ArrowViewBatch;

V3MF_STATIC_ASSERT(offsetof(V3MF_ArrowViewBatch, struct_size) == 0, "V3MF_ArrowViewBatch.struct_size");
V3MF_STATIC_ASSERT(offsetof(V3MF_ArrowViewBatch, descs) == 24, "V3MF_ArrowViewBatch.descs");
V3MF_STATIC_ASSERT(offsetof(V3MF_ArrowViewBatch, session_gen) == 32, "V3MF_ArrowViewBatch.session_gen");
V3MF_STATIC_ASSERT(sizeof(V3MF_ArrowViewBatch) == 40, "V3MF_ArrowViewBatch size");

typedef struct V3MF_MapOverlayStats {
    uint32_t struct_size;
    uint32_t capacity;      /* Always 8192 (V3MF_MAP_ARROW_POOL_CAPACITY) */
    uint32_t active_slots;  /* Currently active arrow slots across all owners */
    uint32_t retired_slots; /* Permanently retired device-lost slots (never reclaimed) */
    uint32_t pending;       /* Arrows deferred by frame budget during the latest view batches */
    uint32_t reserved;      /* 0 */
    uint64_t hits;          /* Cumulative content-hash cache hits */
    uint64_t failures;      /* Cumulative backend upload/build failures */
    uint64_t dropped;       /* Cumulative dropped arrows (quota exhaustion / invalid / stale) */
    uint64_t generation;    /* Current overlay session generation */
} V3MF_MapOverlayStats;

V3MF_STATIC_ASSERT(offsetof(V3MF_MapOverlayStats, struct_size) == 0, "V3MF_MapOverlayStats.struct_size");
V3MF_STATIC_ASSERT(offsetof(V3MF_MapOverlayStats, capacity) == 4, "V3MF_MapOverlayStats.capacity");
V3MF_STATIC_ASSERT(offsetof(V3MF_MapOverlayStats, active_slots) == 8, "V3MF_MapOverlayStats.active_slots");
V3MF_STATIC_ASSERT(offsetof(V3MF_MapOverlayStats, retired_slots) == 12, "V3MF_MapOverlayStats.retired_slots");
V3MF_STATIC_ASSERT(offsetof(V3MF_MapOverlayStats, pending) == 16, "V3MF_MapOverlayStats.pending");
V3MF_STATIC_ASSERT(offsetof(V3MF_MapOverlayStats, hits) == 24, "V3MF_MapOverlayStats.hits");
V3MF_STATIC_ASSERT(offsetof(V3MF_MapOverlayStats, failures) == 32, "V3MF_MapOverlayStats.failures");
V3MF_STATIC_ASSERT(offsetof(V3MF_MapOverlayStats, dropped) == 40, "V3MF_MapOverlayStats.dropped");
V3MF_STATIC_ASSERT(offsetof(V3MF_MapOverlayStats, generation) == 48, "V3MF_MapOverlayStats.generation");
V3MF_STATIC_ASSERT(sizeof(V3MF_MapOverlayStats) == 56, "V3MF_MapOverlayStats size");

typedef struct V3MF_MapOverlay {
    uint32_t struct_size;
    uint32_t abi_version; /* V3MF_MAP_OVERLAY_VERSION (1u) */

    /* Mutating calls require V3MF_CAP_GFX. Exhausting remaining capacity returns V3MF_EQUOTA
     * without blocking or overwriting another plugin's slots. */
    int (*acquire_arrow)(const V3MF_ArrowDesc *desc, V3MF_ArrowHandle *out_handle);
    int (*update_arrow)(V3MF_ArrowHandle handle, const V3MF_ArrowDesc *desc);
    int (*release_arrow)(V3MF_ArrowHandle handle);

    /* Declarative view submission with content-hash reuse and progressive frame budget.
     * `out_handles` is optional; when non-NULL it must have `batch->count` entries.
     * Deferred entries receive handle 0 and are counted in stats.pending. */
    int (*submit_view_batch)(const V3MF_ArrowViewBatch *batch, V3MF_ArrowHandle *out_handles);

    /* Releases all active arrows and views owned by the calling plugin. */
    int (*clear_owner)(void);

    /* Marks all slots carrying live-device native objects as permanently retired
     * (RetiredArrowSlots), permanently deducting them from the 8,192 quota. */
    int (*notify_device_lost)(void);

    /* Advances session generation on the same live device; active slots become
     * eligible for lease validation and reuse rather than permanent retirement. */
    int (*notify_session_reset)(uint64_t new_session_gen);

    /* Thread-safe diagnostics snapshot. Does not trigger pool allocation. */
    int (*query_stats)(V3MF_MapOverlayStats *out);
} V3MF_MapOverlay;

V3MF_STATIC_ASSERT(offsetof(V3MF_MapOverlay, struct_size) == 0, "V3MF_MapOverlay.struct_size");
V3MF_STATIC_ASSERT(offsetof(V3MF_MapOverlay, abi_version) == 4, "V3MF_MapOverlay.abi_version");
V3MF_STATIC_ASSERT(offsetof(V3MF_MapOverlay, acquire_arrow) == 8, "V3MF_MapOverlay.acquire_arrow");
V3MF_STATIC_ASSERT(offsetof(V3MF_MapOverlay, query_stats) == 64, "V3MF_MapOverlay.query_stats");
V3MF_STATIC_ASSERT(sizeof(V3MF_MapOverlay) == 72, "V3MF_MapOverlay size");

static inline int v3mf_map_overlay_valid(const V3MF_MapOverlay *m) {
    return m && m->struct_size >= sizeof(*m) && m->abi_version == V3MF_MAP_OVERLAY_VERSION &&
           m->acquire_arrow && m->update_arrow && m->release_arrow &&
           m->submit_view_batch && m->clear_owner &&
           m->notify_device_lost && m->notify_session_reset &&
           m->query_stats;
}

static inline const V3MF_MapOverlay *v3mf_map_overlay_get(const V3MF_API *api) {
    if (!V3MF_HAS(api, get_service)) return NULL;
    const V3MF_MapOverlay *m = (const V3MF_MapOverlay *)api->get_service(V3MF_MAP_OVERLAY_SERVICE);
    return v3mf_map_overlay_valid(m) ? m : NULL;
}

#ifdef __cplusplus
}
#endif

#endif /* V3MF_MAP_OVERLAY_H */
