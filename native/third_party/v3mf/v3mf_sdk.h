/* SPDX-License-Identifier: MIT
 * C11 / C++20 helpers. No new exports or offsets in the host API.
 */
#ifndef V3MF_SDK_H
#define V3MF_SDK_H
#include <string.h>
#include "v3mf_objects.h"
#include "v3mf_config.h"
#include "v3mf_gui.h"
#include "v3mf_vfs.h"
#include "v3mf_gui_vars.h"
#include "v3mf_gfx.h"
#include "v3mf_map_overlay.h"
#include "v3mf_task.h"
#include "v3mf_memory.h"

#ifdef __cplusplus
#include "v3mf.hpp"
extern "C" {
#endif

/* For cooperating services whose first two fields are uint32_t struct_size,
 * abi_version (legacy: version), in that order. Re-query before use. A provider can be disabled.
 * This verifies the prefix, not function signatures or non-null callbacks. */
static inline const void *v3mf_service_checked(const V3MF_API *api, const char *name,
                                               uint32_t version, size_t required) {
    uint32_t size, actual;
    if (!name || !*name || required < 8 || !V3MF_HAS(api, get_service)) return NULL;
    const void *table = api->get_service(name);
    if (!table) return NULL;
    memcpy(&size, table, sizeof(size));
    if (size < required) return NULL;
    memcpy(&actual, (const unsigned char *)table + sizeof(size), sizeof(actual));
    return actual == version ? table : NULL;
}

static inline const void *v3mf_service_checked_from(const V3MF_API *api, const char *provider_id,
                                                    const char *name, uint32_t version, size_t required) {
    uint32_t size, actual;
    if (!provider_id || !*provider_id || !name || !*name || required < 8 ||
        !V3MF_HAS(api, get_service_from)) return NULL;
    const void *table = api->get_service_from(provider_id, name);
    if (!table) return NULL;
    memcpy(&size, table, sizeof(size));
    if (size < required) return NULL;
    memcpy(&actual, (const unsigned char *)table + sizeof(size), sizeof(actual));
    return actual == version ? table : NULL;
}

static inline const V3MF_Content *v3mf_content_get(const V3MF_API *api) {
    const V3MF_Content *s = (const V3MF_Content *)v3mf_service_checked(
        api, V3MF_CONTENT_SERVICE, 1, sizeof(V3MF_Content));
    return s && s->request_pack && s->mounted ? s : NULL;
}

static inline const V3MF_Lifecycle *v3mf_lifecycle_get(const V3MF_API *api) {
    const V3MF_Lifecycle *s = (const V3MF_Lifecycle *)v3mf_service_checked(
        api, V3MF_LIFECYCLE_SERVICE, 1, sizeof(V3MF_Lifecycle));
    return s && s->generation && s->dropped_operations ? s : NULL;
}

/* These bits describe discoverable tables, not grants or a loaded world. */
#define V3MF_SDK_LIFECYCLE   0x0001u
#define V3MF_SDK_CONTENT     0x0002u
#define V3MF_SDK_GUI         0x0004u
#define V3MF_SDK_CONFIG      0x0008u
#define V3MF_SDK_DATA        0x0010u
#define V3MF_SDK_OBJECTS     0x0020u
#define V3MF_SDK_SCRIPT      0x0040u
#define V3MF_SDK_VFS         0x0080u
#define V3MF_SDK_GUI_VARS    0x0100u
#define V3MF_SDK_GFX         0x0200u
#define V3MF_SDK_MAP_OVERLAY 0x0400u
#define V3MF_SDK_TASK        0x0800u
#define V3MF_SDK_MEMORY      0x1000u

static inline uint32_t v3mf_sdk_services(const V3MF_API *api) {
    return (v3mf_lifecycle_get(api) ? V3MF_SDK_LIFECYCLE : 0u) |
           (v3mf_content_get(api) ? V3MF_SDK_CONTENT : 0u) |
           (v3mf_gui_get(api) ? V3MF_SDK_GUI : 0u) |
           (v3mf_config_get(api) ? V3MF_SDK_CONFIG : 0u) |
           (v3mf_data_get(api) ? V3MF_SDK_DATA : 0u) |
           (v3mf_objects_get(api) ? V3MF_SDK_OBJECTS : 0u) |
           (v3mf_script_get(api) ? V3MF_SDK_SCRIPT : 0u) |
           (v3mf_vfs_get(api) ? V3MF_SDK_VFS : 0u) |
           (v3mf_gui_vars_get(api) ? V3MF_SDK_GUI_VARS : 0u) |
           (v3mf_gfx_get(api) ? V3MF_SDK_GFX : 0u) |
           (v3mf_map_overlay_get(api) ? V3MF_SDK_MAP_OVERLAY : 0u) |
           (v3mf_task_get(api) ? V3MF_SDK_TASK : 0u) |
           (v3mf_memory_get(api) ? V3MF_SDK_MEMORY : 0u);
}

/* Pass the current thread ID (GetCurrentThreadId on Win64). Never infer that
 * a callback allows world access from the thread ID alone. */
static inline int v3mf_sdk_is_main(const V3MF_API *api, uint32_t current) {
    return current && V3MF_HAS(api, main_thread_id) && api->main_thread_id() == current;
}

static inline const char *v3mf_result_name(int rc) {
    switch (rc) {
    case V3MF_EARG: return "V3MF_EARG/V3MF_EFAIL"; /* v1 aliases */
#define V3MF_SDK_CASE(code) case code: return #code
    V3MF_SDK_CASE(V3MF_OK);
    V3MF_SDK_CASE(V3MF_EEXIST);
    V3MF_SDK_CASE(V3MF_ENOTFOUND);
    V3MF_SDK_CASE(V3MF_EPERM);
    V3MF_SDK_CASE(V3MF_EBUSY);
    V3MF_SDK_CASE(V3MF_EQUOTA);
    V3MF_SDK_CASE(V3MF_EHOOK_CONFLICT);
    V3MF_SDK_CASE(V3MF_SCRIPT_ETHREAD);
    V3MF_SDK_CASE(V3MF_SCRIPT_ESTATE);
    V3MF_SDK_CASE(V3MF_SCRIPT_EMP);
    V3MF_SDK_CASE(V3MF_SCRIPT_ELATE);
    V3MF_SDK_CASE(V3MF_SCRIPT_EPARSE);
    V3MF_SDK_CASE(V3MF_SCRIPT_EOFF);
    V3MF_SDK_CASE(V3MF_SCRIPT_EFAULT);
    V3MF_SDK_CASE(V3MF_DATA_ESTATE);
    V3MF_SDK_CASE(V3MF_DATA_EMP);
    V3MF_SDK_CASE(V3MF_DATA_EPARSE);
    V3MF_SDK_CASE(V3MF_DATA_ECONTEXT);
    V3MF_SDK_CASE(V3MF_DATA_ESIZE);
    V3MF_SDK_CASE(V3MF_DATA_EFAULT);
    V3MF_SDK_CASE(V3MF_OBJECT_ESTALE);
    V3MF_SDK_CASE(V3MF_CONFIG_EIO);
    V3MF_SDK_CASE(V3MF_CONFIG_ECONFLICT);
#undef V3MF_SDK_CASE
    default: return "V3MF_UNKNOWN";
    }
}

#ifdef __cplusplus
}
namespace v3mf {
template <typename Table>
[[nodiscard]] inline const Table *service(const Context &ctx, const char *name, uint32_t version) noexcept {
    static_assert(offsetof(Table, struct_size) == 0);
    if constexpr (requires { &Table::abi_version; }) {
        static_assert(offsetof(Table, abi_version) == 4);
    } else {
        static_assert(offsetof(Table, version) == 4);
    }
    return static_cast<const Table *>(v3mf_service_checked(ctx.raw(), name, version, sizeof(Table)));
}
template <typename Table>
[[nodiscard]] inline const Table *service_from(const Context &ctx, const char *provider_id,
                                               const char *name, uint32_t version) noexcept {
    static_assert(offsetof(Table, struct_size) == 0);
    if constexpr (requires { &Table::abi_version; }) {
        static_assert(offsetof(Table, abi_version) == 4);
    } else {
        static_assert(offsetof(Table, version) == 4);
    }
    return static_cast<const Table *>(v3mf_service_checked_from(ctx.raw(), provider_id, name, version, sizeof(Table)));
}
}
#endif
#endif
