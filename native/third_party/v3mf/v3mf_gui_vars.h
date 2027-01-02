/* SPDX-License-Identifier: MIT
 * Host-managed GUI variable store with zero-polling mark_gui_dirty() bridge.
 *
 * Boundary note:
 *   This service provides a thread-safe host-memory KV table for v3mf.gui.v1
 *   callbacks and cross-plugin UI state, automatically invalidating the GUI
 *   idle-skip cache via v3perf.gui.v1::mark_gui_dirty() on every successful write.
 *   It does NOT write directly into the game engine's private GetVariableSystem;
 *   plugins reading native .gui `[GetVariableSystem.Get(...)]` bindings continue
 *   to update engine variables themselves and call mark_dirty() / v3perf.gui.v1.
 */
#ifndef V3MF_GUI_VARS_H
#define V3MF_GUI_VARS_H

#ifndef V3MF_H
#include "v3mf.h"
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define V3MF_GUI_VARS_SERVICE "v3mf.gui_vars.v1"
#define V3MF_GUI_VARS_VERSION 1u
#define V3MF_GUI_VAR_MAX_KEY  63u
#define V3MF_GUI_VAR_MAX_VAL  512u

typedef struct V3MF_GuiVars {
    uint32_t struct_size;
    uint32_t abi_version; /* V3MF_GUI_VARS_VERSION (1u) */
    /* Requires V3MF_CAP_GUI. Writes update host memory and call mark_dirty() immediately. */
    int (*set_text)(const char *key, const char *utf8_value);
    /* Lock-shared host memory read (zero polling, no engine calls). Returns V3MF_EQUOTA if capacity is too small. */
    int (*get_text)(const char *key, char *out, size_t capacity);
    int (*set_bool)(const char *key, int value);
    int (*get_bool)(const char *key, int *out);
    int (*set_i64)(const char *key, int64_t value);
    int (*get_i64)(const char *key, int64_t *out);
    int (*remove_var)(const char *key);
    /* Forwards to v3perf.gui.v1::mark_gui_dirty() when available and increments local atomic epoch. */
    void (*mark_dirty)(void);
    /* Monotonic dirty epoch combining local and v3perf.gui.v1 epochs. */
    uint64_t (*dirty_epoch)(void);
} V3MF_GuiVars;

V3MF_STATIC_ASSERT(offsetof(V3MF_GuiVars, struct_size) == 0u, "V3MF_GuiVars.struct_size offset");
V3MF_STATIC_ASSERT(offsetof(V3MF_GuiVars, abi_version) == 4u, "V3MF_GuiVars.abi_version offset");
V3MF_STATIC_ASSERT(offsetof(V3MF_GuiVars, set_text) == 8u, "V3MF_GuiVars.set_text offset");
V3MF_STATIC_ASSERT(offsetof(V3MF_GuiVars, get_text) == 16u, "V3MF_GuiVars.get_text offset");
V3MF_STATIC_ASSERT(offsetof(V3MF_GuiVars, set_bool) == 24u, "V3MF_GuiVars.set_bool offset");
V3MF_STATIC_ASSERT(offsetof(V3MF_GuiVars, get_bool) == 32u, "V3MF_GuiVars.get_bool offset");
V3MF_STATIC_ASSERT(offsetof(V3MF_GuiVars, set_i64) == 40u, "V3MF_GuiVars.set_i64 offset");
V3MF_STATIC_ASSERT(offsetof(V3MF_GuiVars, get_i64) == 48u, "V3MF_GuiVars.get_i64 offset");
V3MF_STATIC_ASSERT(offsetof(V3MF_GuiVars, remove_var) == 56u, "V3MF_GuiVars.remove_var offset");
V3MF_STATIC_ASSERT(offsetof(V3MF_GuiVars, mark_dirty) == 64u, "V3MF_GuiVars.mark_dirty offset");
V3MF_STATIC_ASSERT(offsetof(V3MF_GuiVars, dirty_epoch) == 72u, "V3MF_GuiVars.dirty_epoch offset");
V3MF_STATIC_ASSERT(sizeof(V3MF_GuiVars) == 80u, "V3MF_GuiVars ABI size");

static inline int v3mf_gui_vars_valid(const V3MF_GuiVars *s) {
    return s && s->struct_size >= sizeof(*s) && s->abi_version == V3MF_GUI_VARS_VERSION &&
           s->set_text && s->get_text && s->set_bool && s->get_bool &&
           s->set_i64 && s->get_i64 && s->remove_var && s->mark_dirty && s->dirty_epoch;
}

static inline const V3MF_GuiVars *v3mf_gui_vars_get(const V3MF_API *api) {
    if (!V3MF_HAS(api, get_service)) return NULL;
    const V3MF_GuiVars *s = (const V3MF_GuiVars *)api->get_service(V3MF_GUI_VARS_SERVICE);
    return v3mf_gui_vars_valid(s) ? s : NULL;
}

#ifdef __cplusplus
}
#endif

#endif /* V3MF_GUI_VARS_H */
