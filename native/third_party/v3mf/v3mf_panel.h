/* SPDX-License-Identifier: MIT
 * Optional, modeless panels. No game or renderer objects cross this boundary.
 */
#ifndef V3MF_PANEL_H
#define V3MF_PANEL_H
#include "v3mf.h"

#ifdef __cplusplus
extern "C" {
#endif

#define V3MF_PANEL_SERVICE "v3mf.panel.v1"
#define V3MF_PANEL_PROVIDER "v3mf-overlay"
#define V3MF_PANEL_VERSION 1u
#define V3MF_PANEL_MAX_ROWS 64u
#define V3MF_PANEL_MAX_TEXT 127u /* UTF-8 bytes per string, excluding NUL */
#define V3MF_PANEL_PER_OWNER 4u

typedef uint64_t V3MF_PanelHandle; /* zero invalid, belongs to one plugin */

#define V3MF_PANEL_TEXT     1u
#define V3MF_PANEL_BUTTON   2u
#define V3MF_PANEL_CHECKBOX 3u
#define V3MF_PANEL_GROUP    4u /* controls following rows up to the next group */

typedef struct V3MF_PanelRow {
    uint32_t struct_size;
    uint32_t kind;
    uint32_t id;      /* unique nonzero action ID, zero for plain text */
    uint32_t checked; /* 0/1 for checkboxes and group expansion */
    const char *label;
    const char *value; /* optional, text rows only */
} V3MF_PanelRow;

#define V3MF_PANEL_SHOWN       1u
#define V3MF_PANEL_HIDDEN      2u
#define V3MF_PANEL_CLICKED     3u
#define V3MF_PANEL_CHANGED     4u
#define V3MF_PANEL_REFRESH     5u
#define V3MF_PANEL_UNAVAILABLE 6u /* graphics subscription failed */

typedef struct V3MF_PanelEvent {
    uint32_t struct_size; /* initialize to sizeof(V3MF_PanelEvent) */
    uint32_t kind;
    uint32_t id;
    uint32_t checked;
} V3MF_PanelEvent;

typedef struct V3MF_Panel {
    uint32_t struct_size;
    uint32_t abi_version;
    /* Requires gui and a normal main-thread load or host main-thread callback.
     * All strings are copied. Panels start hidden. No consumer function or
     * user pointer is ever stored or invoked by the overlay. */
    int (*create)(const char *title, V3MF_PanelHandle *out);
    int (*destroy)(V3MF_PanelHandle panel);
    /* Atomic replacement. Pass sizeof(V3MF_PanelRow) as stride. */
    int (*set_rows)(V3MF_PanelHandle panel, const V3MF_PanelRow *rows, uint32_t count, uint32_t stride);
    int (*show)(V3MF_PanelHandle panel, int visible);
    /* 0 disables refresh. Otherwise 50..60000 ms, visible panels only. */
    int (*set_refresh_interval)(V3MF_PanelHandle panel, uint32_t ms);
    /* Poll in your own on_frame callback. ENOTFOUND = no pending event.
     * Visibility changes and timer ticks coalesce. Actions are FIFO.
     * Hiding discards queued actions. Republish control state on SHOWN. */
    int (*poll)(V3MF_PanelHandle panel, V3MF_PanelEvent *out);
} V3MF_Panel;

V3MF_STATIC_ASSERT(sizeof(V3MF_PanelRow) == 32, "panel row ABI");
V3MF_STATIC_ASSERT(sizeof(V3MF_PanelEvent) == 16, "panel event ABI");
V3MF_STATIC_ASSERT(sizeof(V3MF_Panel) == 56, "panel service ABI");

static inline const V3MF_Panel *v3mf_panel_get(const V3MF_API *api) {
    if (!V3MF_HAS(api, get_service_from)) return NULL;
    const V3MF_Panel *p = (const V3MF_Panel *)api->get_service_from(V3MF_PANEL_PROVIDER, V3MF_PANEL_SERVICE);
    return p && p->struct_size >= sizeof(*p) && p->abi_version == V3MF_PANEL_VERSION &&
           p->create && p->destroy && p->set_rows && p->show && p->set_refresh_interval && p->poll ? p : NULL;
}

#ifdef __cplusplus
}
#endif
#endif
