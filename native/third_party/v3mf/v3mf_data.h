/* SPDX-License-Identifier: MIT
 * Jomini data binding for settled single-player sessions. All results are
 * copied. No game object, context or allocator crosses the plugin boundary.
 */
#ifndef V3MF_DATA_H
#define V3MF_DATA_H
#include "v3mf.h"

#ifdef __cplusplus
extern "C" {
#endif

#define V3MF_DATA_SERVICE "v3mf.data.v1"
#define V3MF_DATA_VERSION 1u
#define V3MF_DATA_MAX_EXPR 255u
#define V3MF_DATA_STATES 1u
#define V3MF_DATA_MARKET_GOODS 2u
#define V3MF_DATA_OPEN_MARKET 1u
#define V3MF_DATA_OPEN_STATE 2u

#define V3MF_DATA_ESTATE  (-30) /* no stable player country */
#define V3MF_DATA_EMP     (-31) /* not single player */
#define V3MF_DATA_EPARSE  (-32) /* game rejected the expression */
#define V3MF_DATA_ECONTEXT (-33) /* missing or mismatched context */
#define V3MF_DATA_ESIZE   (-34) /* no partial UTF-8 is returned */
#define V3MF_DATA_EFAULT  (-35) /* bridge disabled for this process */

typedef struct V3MF_Data {
    uint32_t struct_size;
    uint32_t version;
    /* Use from main-thread tasks, outside engine GUI and script callbacks.
     * One getter chain per read, optionally bracketed, e.g. [GetPlayer.GetGDP].
     * Values are the game's localized UTF-8, not raw simulation numbers. */
    int (*read)(const char *expression, char *out, size_t capacity);
    int (*list_size)(uint32_t list, uint32_t *count);
    /* Zero-based row, e.g. State.GetNameNoFormatting or Goods.GetKey.
     * Row order is live. Never retain an index as an object identity. */
    int (*read_item)(uint32_t list, uint32_t row, const char *expression, char *out, size_t capacity);
    /* Optional UI navigation only, requires both data and gui capabilities.
     * OPEN_MARKET uses row=0. OPEN_STATE uses a current player-state row.
     * Success means the game accepted the call, not that rendering finished. */
    int (*open_panel)(uint32_t panel, uint32_t row);
} V3MF_Data;

static inline const V3MF_Data *v3mf_data_get(const V3MF_API *api) {
    if (!V3MF_HAS(api, get_service)) return NULL;
    const V3MF_Data *d = (const V3MF_Data *)api->get_service(V3MF_DATA_SERVICE);
    if (!d || d->struct_size < sizeof(V3MF_Data) || d->version != V3MF_DATA_VERSION ||
        !d->read || !d->list_size || !d->read_item || !d->open_panel) return NULL;
    return d;
}

#ifdef __cplusplus
}
#endif
#endif
