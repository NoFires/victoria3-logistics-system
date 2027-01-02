/* SPDX-License-Identifier: MIT
 * Pre-VFS virtual file, directory and read-only archive mount service.
 * Pure C11 POD ABI; caller buffers are deep-copied by the host.
 */
#ifndef V3MF_VFS_H
#define V3MF_VFS_H

#ifndef V3MF_H
#include "v3mf.h"
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define V3MF_VFS_SERVICE          "v3mf.vfs.v1"
#define V3MF_VFS_VERSION          1u

/* Mount option flags */
#define V3MF_VFS_FLAG_EARLY_ONLY  (1u << 0) /* Require early-init phase before main thread binds */
#define V3MF_VFS_FLAG_OVERRIDE    (1u << 1) /* Allow overriding an existing path/id at higher priority */
#define V3MF_VFS_FLAG_READONLY    (1u << 2) /* Read-only mount (always applied to ZIP archives) */

/* Mount kinds reported in V3MF_VfsMountInfo.kind */
#define V3MF_VFS_KIND_MEMORY      1u
#define V3MF_VFS_KIND_DIRECTORY   2u
#define V3MF_VFS_KIND_ARCHIVE     3u

/* Limits & per-plugin quotas */
#define V3MF_VFS_MAX_PATH         512u
#define V3MF_VFS_MAX_PACK_ID      64u
#define V3MF_VFS_QUOTA_FILES      256u
#define V3MF_VFS_QUOTA_BYTES      (16u * 1024u * 1024u)
#define V3MF_VFS_QUOTA_MOUNTS     32u

typedef struct V3MF_VfsMountInfo {
    uint32_t struct_size; /* Set to sizeof(V3MF_VfsMountInfo) before calling query_mount */
    uint32_t flags;       /* V3MF_VFS_FLAG_* */
    uint32_t priority;    /* Larger value wins; ties follow registration order */
    uint32_t mounted;     /* 1 = mounted, 0 = pending or failed */
    uint32_t kind;        /* V3MF_VFS_KIND_* */
    uint32_t reserved;    /* Always 0 */
    uint64_t byte_size;   /* Payload size in bytes for memory files / archives; 0 for directories */
} V3MF_VfsMountInfo;

typedef struct V3MF_Vfs {
    uint32_t struct_size;
    uint32_t abi_version; /* V3MF_VFS_VERSION (1u) */
    /* Requires V3MF_CAP_CONTENT. Deep-copies `bytes`; call during early init or before vfs_ready seals. */
    int (*mount_memory_file)(const char *virtual_path, const void *bytes, size_t size, uint32_t flags);
    /* Requires V3MF_CAP_CONTENT. Registers a normalized absolute directory (no reparse points). */
    int (*mount_directory)(const char *pack_id, const char *abs_utf8_dir, uint32_t flags);
    /* Requires V3MF_CAP_CONTENT. Supports early directory or read-only .zip archive paths. */
    int (*mount_archive_path)(const char *mount_id, const char *abs_utf8_path, uint32_t flags);
    /* Removes all virtual mounts owned by the calling plugin and invalidates the VFS negative cache. */
    int (*unmount_owner)(void);
    /* Queries the highest-priority active mount matching `virtual_path_or_id`. */
    int (*query_mount)(const char *virtual_path_or_id, V3MF_VfsMountInfo *out);
    /* Thread-safe. Calls v3perf.game.v1::invalidate_vfs_neg_cache() if present and increments epoch. */
    uint64_t (*invalidate_neg_cache)(void);
} V3MF_Vfs;

V3MF_STATIC_ASSERT(offsetof(V3MF_VfsMountInfo, struct_size) == 0u, "V3MF_VfsMountInfo.struct_size offset");
V3MF_STATIC_ASSERT(offsetof(V3MF_VfsMountInfo, flags) == 4u, "V3MF_VfsMountInfo.flags offset");
V3MF_STATIC_ASSERT(offsetof(V3MF_VfsMountInfo, priority) == 8u, "V3MF_VfsMountInfo.priority offset");
V3MF_STATIC_ASSERT(offsetof(V3MF_VfsMountInfo, mounted) == 12u, "V3MF_VfsMountInfo.mounted offset");
V3MF_STATIC_ASSERT(offsetof(V3MF_VfsMountInfo, kind) == 16u, "V3MF_VfsMountInfo.kind offset");
V3MF_STATIC_ASSERT(offsetof(V3MF_VfsMountInfo, reserved) == 20u, "V3MF_VfsMountInfo.reserved offset");
V3MF_STATIC_ASSERT(offsetof(V3MF_VfsMountInfo, byte_size) == 24u, "V3MF_VfsMountInfo.byte_size offset");
V3MF_STATIC_ASSERT(sizeof(V3MF_VfsMountInfo) == 32u, "V3MF_VfsMountInfo ABI size");

V3MF_STATIC_ASSERT(offsetof(V3MF_Vfs, struct_size) == 0u, "V3MF_Vfs.struct_size offset");
V3MF_STATIC_ASSERT(offsetof(V3MF_Vfs, abi_version) == 4u, "V3MF_Vfs.abi_version offset");
V3MF_STATIC_ASSERT(offsetof(V3MF_Vfs, mount_memory_file) == 8u, "V3MF_Vfs.mount_memory_file offset");
V3MF_STATIC_ASSERT(offsetof(V3MF_Vfs, mount_directory) == 16u, "V3MF_Vfs.mount_directory offset");
V3MF_STATIC_ASSERT(offsetof(V3MF_Vfs, mount_archive_path) == 24u, "V3MF_Vfs.mount_archive_path offset");
V3MF_STATIC_ASSERT(offsetof(V3MF_Vfs, unmount_owner) == 32u, "V3MF_Vfs.unmount_owner offset");
V3MF_STATIC_ASSERT(offsetof(V3MF_Vfs, query_mount) == 40u, "V3MF_Vfs.query_mount offset");
V3MF_STATIC_ASSERT(offsetof(V3MF_Vfs, invalidate_neg_cache) == 48u, "V3MF_Vfs.invalidate_neg_cache offset");
V3MF_STATIC_ASSERT(sizeof(V3MF_Vfs) == 56u, "V3MF_Vfs ABI size");

static inline int v3mf_vfs_valid(const V3MF_Vfs *s) {
    return s && s->struct_size >= sizeof(*s) && s->abi_version == V3MF_VFS_VERSION &&
           s->mount_memory_file && s->mount_directory && s->mount_archive_path &&
           s->unmount_owner && s->query_mount && s->invalidate_neg_cache;
}

static inline const V3MF_Vfs *v3mf_vfs_get(const V3MF_API *api) {
    if (!V3MF_HAS(api, get_service)) return NULL;
    const V3MF_Vfs *s = (const V3MF_Vfs *)api->get_service(V3MF_VFS_SERVICE);
    return v3mf_vfs_valid(s) ? s : NULL;
}

#ifdef __cplusplus
}
#endif

#endif /* V3MF_VFS_H */
