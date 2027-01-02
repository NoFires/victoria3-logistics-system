/* SPDX-License-Identifier: MIT
 * Optional native GUI bindings. No change to the V3MF_API v1 table.
 */
#ifndef V3MF_GUI_H
#define V3MF_GUI_H
#include "v3mf.h"

#ifdef __cplusplus
extern "C" {
#endif

#define V3MF_GUI_SERVICE "v3mf.gui.v1"
#define V3MF_GUI_VERSION 1u
#define V3MF_GUI_MAX_NAME 63u
#define V3MF_GUI_PANEL_MARKET 1u
#define V3MF_GUI_PANEL_STATE 2u
#define V3MF_GUI_TEXT_CAP 512u

/* Main thread. The user pointer must remain valid for the lifetime of the plugin.
 * Queries are evaluated frequently. Keep them pure, cheap and non-blocking. */
typedef void (*v3mf_gui_action_fn)(void *user);
typedef int (*v3mf_gui_bool_fn)(void *user);

/* Fill the borrowed buffer with a NUL-terminated UTF-8 string. Copy a
 * cached value only. Use an on_frame task to refresh or navigate. */
typedef void (*v3mf_gui_text_fn)(char *out, size_t capacity, void *user);

typedef struct V3MF_Gui {
    uint32_t struct_size;
    uint32_t version;
    /* Queue global zero-argument functions during v3mf_plugin_load. The names
     * must match V3MF[A-Za-z0-9_]+. Check publication at plugins_loaded. */
    int (*register_action)(const char *name, v3mf_gui_action_fn fn, void *user);
    int (*register_bool)(const char *name, v3mf_gui_bool_fn fn, void *user);
    int (*is_registered)(const char *name);
    /* Optional main menu integration. Queues a sibling content pack with a
     * widget type from gui/<widget>.gui. Requires both gui and content.
     * Call in vfs_ready, after checking all bindings. Do not request twice. */
    int (*request_menu_pack)(const char *id, const char *widget);
    /* Check at content_ready. 1 means both pack and generated menu mounted.
     * Later mods may still override the menu. Does not imply GUI creation. */
    int (*menu_mounted)(const char *id);
    /* Optional tail. Check with v3mf_gui_panels_get before using it. */
    int (*register_text)(const char *name, v3mf_gui_text_fn fn, void *user);
    /* As for request_menu_pack. Pass NULL for an unused surface. A single
     * pack may supply both widgets. Query each result at content_ready. */
    int (*request_panels)(const char *id, const char *market, const char *state);
    int (*panel_mounted)(const char *id, uint32_t target);
} V3MF_Gui;

static inline const V3MF_Gui *v3mf_gui_get(const V3MF_API *api) {
    if (!V3MF_HAS(api, get_service)) return NULL;
    const V3MF_Gui *g = (const V3MF_Gui *)api->get_service(V3MF_GUI_SERVICE);
    if (!g || g->struct_size < offsetof(V3MF_Gui, register_text) || g->version != V3MF_GUI_VERSION ||
        !g->register_action || !g->register_bool || !g->is_registered ||
        !g->request_menu_pack || !g->menu_mounted) return NULL;
    return g;
}

static inline const V3MF_Gui *v3mf_gui_panels_get(const V3MF_API *api) {
    const V3MF_Gui *g = v3mf_gui_get(api);
    if (!g || g->struct_size < sizeof(*g) || !g->register_text ||
        !g->request_panels || !g->panel_mounted) return NULL;
    return g;
}
#ifdef __cplusplus
}
#endif
#endif
