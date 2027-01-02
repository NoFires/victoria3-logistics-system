/* SPDX-License-Identifier: MIT
 * Optional game services. Tables are borrowed, valid until service removal.
 * Check for availability at startup and discard cached pointers on removal.
 */
#ifndef V3MF_SERVICES_H
#define V3MF_SERVICES_H
#ifndef V3MF_H
#include "v3mf.h"
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define V3PERF_SESSION_SERVICE "v3perf.session.v1"
#define V3PERF_GUI_SERVICE     "v3perf.gui.v1"
#define V3PERF_GAME_SERVICE    "v3perf.game.v1"

/* Snapshot on the host thread, not a request to perform engine work.
 * D/I: destroyed/initialized, L/l/F: load began/succeeded/failed,
 * R: resync, H/h: hotjoin began/ended, U: unwinding a transition.
 * Notifications may be coalesced. Compare generations before using old data.
 */
typedef struct V3SessionResetEventV1 {
    uint32_t struct_size;
    uint32_t reason;
    uint64_t session_gen;
} V3SessionResetEventV1;

/* Thread-safe observations. No world pointers are retained by the caller.
 * mp_flag_alt reports zero/nonzero as 0/1. UINT8_MAX means unavailable.
 * Only is_singleplayer()
 * checks BOTH engine flags. It cannot guarantee an active world. */
typedef struct V3PerfSessionV1 {
    uint32_t struct_size;
    uint32_t abi_version;
    uint64_t (*session_gen)(void);
    uint8_t (*mp_role)(void);
    uint8_t (*mp_flag_alt)(void);
    int (*is_singleplayer)(void);
} V3PerfSessionV1;

/* Thread-safe invalidation. This never writes to a game widget. */
typedef struct V3PerfGuiV1 {
    uint32_t struct_size;
    uint32_t abi_version;
    void (*mark_gui_dirty)(void);
    uint64_t (*gui_dirty_epoch)(void);
} V3PerfGuiV1;

typedef struct V3PerfGameV1 {
    uint32_t struct_size;
    uint32_t abi_version;
    const V3PerfSessionV1 *session;
    const V3PerfGuiV1 *gui;
    /* Call after publishing resource changes. Thread-safe, no file I/O. */
    void (*invalidate_vfs_neg_cache)(void);
} V3PerfGameV1;

static inline int v3perf_session_valid(const V3PerfSessionV1 *s) {
    return s && s->struct_size >= sizeof(*s) && s->abi_version == 1u &&
           s->session_gen && s->mp_role && s->mp_flag_alt && s->is_singleplayer;
}

static inline int v3perf_gui_valid(const V3PerfGuiV1 *g) {
    return g && g->struct_size >= sizeof(*g) && g->abi_version == 1u &&
           g->mark_gui_dirty && g->gui_dirty_epoch;
}

static inline const V3PerfSessionV1 *v3perf_session_get(const V3MF_API *api) {
    if (!V3MF_HAS(api, get_service)) return NULL;
    const V3PerfSessionV1 *s = (const V3PerfSessionV1 *)api->get_service(V3PERF_SESSION_SERVICE);
    return v3perf_session_valid(s) ? s : NULL;
}

static inline const V3PerfGuiV1 *v3perf_gui_get(const V3MF_API *api) {
    if (!V3MF_HAS(api, get_service)) return NULL;
    const V3PerfGuiV1 *g = (const V3PerfGuiV1 *)api->get_service(V3PERF_GUI_SERVICE);
    return v3perf_gui_valid(g) ? g : NULL;
}

static inline const V3PerfGameV1 *v3perf_game_get(const V3MF_API *api) {
    if (!V3MF_HAS(api, get_service)) return NULL;
    const V3PerfGameV1 *g = (const V3PerfGameV1 *)api->get_service(V3PERF_GAME_SERVICE);
    return g && g->struct_size >= sizeof(*g) && g->abi_version == 1u &&
           v3perf_session_valid(g->session) && v3perf_gui_valid(g->gui) &&
           g->invalidate_vfs_neg_cache ? g : NULL;
}

#ifdef __cplusplus
}
#endif
#endif
