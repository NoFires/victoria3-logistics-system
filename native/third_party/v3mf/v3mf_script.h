/* SPDX-License-Identifier: MIT
 * Optional native scripting service. All strings use UTF-8. No change to V3MF_API v1.
 */
#ifndef V3MF_SCRIPT_H
#define V3MF_SCRIPT_H
#include "v3mf.h"

#ifdef __cplusplus
extern "C" {
#endif

#define V3MF_SCRIPT_SERVICE "v3mf.script.v1"
#define V3MF_SCRIPT_VERSION 1u
#define V3MF_SCRIPT_MAX_TEXT 32768u
#define V3MF_SCRIPT_MAX_NAME 63u
#define V3MF_SCRIPT_COUNTRY 5u
#define V3MF_SCRIPT_BUILDING 8u
#define V3MF_SCRIPT_CHARACTER 11u
#define V3MF_SCRIPT_INTEREST_GROUP 44u
#define V3MF_SCRIPT_MARKET 51u
#define V3MF_SCRIPT_POP 63u
#define V3MF_SCRIPT_STATE 76u

/* In addition to the V3MF_E* codes. A false trigger is V3MF_OK with result=0. */
#define V3MF_SCRIPT_ETHREAD (-20)
#define V3MF_SCRIPT_ESTATE  (-21) /* no settled game or no player country */
#define V3MF_SCRIPT_EMP     (-22)
#define V3MF_SCRIPT_ELATE   (-23)
#define V3MF_SCRIPT_EPARSE  (-24)
#define V3MF_SCRIPT_EOFF    (-25) /* unavailable or disabled after a fault */
#define V3MF_SCRIPT_EFAULT  (-26)

#define V3MF_SCRIPT_RUNTIME     1u /* runner available, subject to game/thread checks */
#define V3MF_SCRIPT_REGISTERING 2u /* accepts keywords during plugin loading */
#define V3MF_SCRIPT_REGISTERED  4u /* at least one keyword published */

/* Value passed to a keyword. Object scopes retain all 32 bits of the game
 * reference, including the generation. Zero is a valid ID. For explicit
 * roots, resolve a fresh reference through v3mf_objects.h on the main thread. */
typedef struct V3MF_ScriptScope {
    uint16_t type;
    uint16_t reserved[3];
    uint64_t id;
} V3MF_ScriptScope;

/* Called synchronously on the engine's thread. Both arguments are borrowed for
 * this call only. Do not reenter the runner. Triggers must be pure. */
typedef void (*v3mf_script_effect_fn)(const V3MF_ScriptScope *scope, const char *value, void *user);
typedef int (*v3mf_script_trigger_fn)(const V3MF_ScriptScope *scope, const char *value, void *user);

typedef struct V3MF_Script {
    uint32_t struct_size;
    uint32_t version;
    uint32_t (*features)(void);
    /* Single-player, main thread, root = current player's country. The optional
     * error buffer reports parse/bridge errors. The engine can log unknown
     * effects while accepting the containing block. V3MF_OK alone does not
     * confirm that an individual effect changed game state. */
    int (*run_effect_text)(const char *text, char *error, size_t capacity);
    int (*eval_trigger_text)(const char *text, int *result, char *error, size_t capacity);
    /* Only in v3mf_plugin_load. Success queues a name for publication after load.
     * Check is_registered at plugins_loaded. Names must match v3mf_[a-z0-9_]+. */
    int (*register_effect)(const char *name, v3mf_script_effect_fn callback, void *user);
    int (*register_trigger)(const char *name, v3mf_script_trigger_fn callback, void *user);
    int (*is_registered)(const char *name);
} V3MF_Script;

static inline const V3MF_Script *v3mf_script_get(const V3MF_API *api) {
    if (!V3MF_HAS(api, get_service)) return NULL;
    const V3MF_Script *s = (const V3MF_Script *)api->get_service(V3MF_SCRIPT_SERVICE);
    if (!s || s->struct_size < sizeof(V3MF_Script) || s->version != V3MF_SCRIPT_VERSION ||
        !s->features || !s->run_effect_text || !s->eval_trigger_text ||
        !s->register_effect || !s->register_trigger || !s->is_registered) return NULL;
    return s;
}

#ifdef __cplusplus
}
#endif
#endif
