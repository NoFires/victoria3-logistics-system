/* SPDX-License-Identifier: MIT
 * Optional, typed game object access. Never store a game pointer in a plugin.
 */
#ifndef V3MF_OBJECTS_H
#define V3MF_OBJECTS_H
#include "v3mf_data.h"
#include "v3mf_script.h"

#ifdef __cplusplus
extern "C" {
#endif

#define V3MF_OBJECTS_SERVICE "v3mf.objects.v1"
#define V3MF_OBJECTS_VERSION 1u
#define V3MF_OBJECT_ESTALE (-36) /* callback ended or slot generation changed */

/* A copied value for the current main-thread callback only. Each operation
 * resolves the full ID again. Do not persist references or IDs across loads. */
typedef struct V3MF_ObjectRef {
    V3MF_ScriptScope scope;
    uint64_t lifetime;
} V3MF_ObjectRef;

typedef struct V3MF_Objects {
    uint32_t struct_size;
    uint32_t version;
    /* Requires data, an active main-thread frame/task, event or command, and a
     * settled single-player game. Failures clear outputs. */
    int (*player)(V3MF_ObjectRef *out);
    /* Explicit lookup in the CURRENT world. Only the seven V3MF_SCRIPT_*
     * object types are accepted. Never call this from a script/GUI callback. */
    int (*resolve)(const V3MF_ScriptScope *scope, V3MF_ObjectRef *out);
    /* Start at cursor=0. Returns one occupied slot in database order. Holes
     * are skipped. ENOTFOUND is the end. This is not a stable display order. */
    int (*next)(uint16_t type, uint32_t *cursor, V3MF_ObjectRef *out);
    int (*state_count)(const V3MF_ObjectRef *country, uint32_t *count);
    int (*state_at)(const V3MF_ObjectRef *country, uint32_t row, V3MF_ObjectRef *out);
    int (*state_owner)(const V3MF_ObjectRef *state, V3MF_ObjectRef *out);
    /* Read one localized getter chain, e.g. State.GetNameNoFormatting.
     * Its root must match the object. No arguments or mutation commands. */
    int (*read)(const V3MF_ObjectRef *object, const char *expression, char *out, size_t capacity);
    /* Also requires script and [script] enabled=1. The selected object is
     * ROOT in the parser and executor. An invalid root never selects the player. */
    int (*eval_trigger)(const V3MF_ObjectRef *root, const char *text, int *result, char *error, size_t capacity);
    int (*run_effect)(const V3MF_ObjectRef *root, const char *text, char *error, size_t capacity);
} V3MF_Objects;

static inline const V3MF_Objects *v3mf_objects_get(const V3MF_API *api) {
    if (!V3MF_HAS(api, get_service)) return NULL;
    const V3MF_Objects *s = (const V3MF_Objects *)api->get_service(V3MF_OBJECTS_SERVICE);
    if (!s || s->struct_size < sizeof(*s) || s->version != V3MF_OBJECTS_VERSION ||
        !s->player || !s->resolve || !s->next || !s->state_count || !s->state_at ||
        !s->state_owner || !s->read || !s->eval_trigger || !s->run_effect) return NULL;
    return s;
}

#ifdef __cplusplus
}
#endif
#endif
