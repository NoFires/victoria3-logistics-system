/* SPDX-License-Identifier: MIT
 * Optional, owner-scoped settings. All calls are main-thread only.
 */
#ifndef V3MF_CONFIG_H
#define V3MF_CONFIG_H
#include "v3mf.h"

#ifdef __cplusplus
extern "C" {
#endif

#define V3MF_CONFIG_SERVICE "v3mf.config.v1"
#define V3MF_CONFIG_VERSION 1u
#define V3MF_EVENT_CONFIG_CHANGED "config_changed"
#define V3MF_CONFIG_BOOL   1u
#define V3MF_CONFIG_NUMBER 2u
#define V3MF_CONFIG_CHOICE 3u
#define V3MF_CONFIG_RESTART 1u
#define V3MF_CONFIG_MAX_CHOICES 8u
#define V3MF_CONFIG_EIO       (-40)
#define V3MF_CONFIG_ECONFLICT (-41)

/* Values are integers. For fixed-point numbers decimals=2 displays 125 as
 * 1.25. Decimal places affect presentation only. Choices use zero-based IDs.
 * label and choices are localization keys. All strings are copied. */
typedef struct V3MF_Option {
    uint32_t struct_size, kind, flags;
    const char *key, *label;
    int32_t initial;
    int32_t minimum, maximum, step; /* NUMBER only, step > 0 */
    uint32_t decimals;              /* NUMBER only, 0..3 */
    uint32_t count;                 /* CHOICE only, 2..8 */
    const char *const *choices;
} V3MF_Option;

typedef struct V3MF_Config {
    uint32_t struct_size, version;
    /* Register during load. Read immediately after define. */
    int (*define)(const V3MF_Option *option);
    int (*get)(const char *key, int32_t *active);
    int (*get_saved)(const char *key, int32_t *saved);
    /* After plugins_loaded, outside GUI and script callbacks. Changes are
     * committed atomically. config_changed is delivered only to the owner,
     * on the main thread, when live values change. Re-read with get(). */
    int (*set)(const char *key, int32_t value);
    int (*reset)(const char *key);
    /* Optional custom widget beside the generated controls. Requires gui,
     * content and the menu. Queue in vfs_ready. Use page_active() as the
     * visibility predicate of the widget in a plugin-owned bool binding. */
    int (*request_page)(const char *pack, const char *widget);
    int (*page_active)(void);
} V3MF_Config;

static inline const V3MF_Config *v3mf_config_get(const V3MF_API *api) {
    if (!V3MF_HAS(api, get_service)) return NULL;
    const V3MF_Config *c = (const V3MF_Config *)api->get_service(V3MF_CONFIG_SERVICE);
    if (!c || c->struct_size < sizeof(*c) || c->version != V3MF_CONFIG_VERSION ||
        !c->define || !c->get || !c->get_saved || !c->set || !c->reset ||
        !c->request_page || !c->page_active) return NULL;
    return c;
}
#ifdef __cplusplus
}
#endif
#endif
