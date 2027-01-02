/*
 * V3ModFramework (V3MF) - Universal Native DLL Modding Framework for Victoria 3 (Windows x64)
 *
 * SPDX-License-Identifier: MIT
 *
 * Clean-room C11 stable ABI header compatible with MSVC, Clang, Zig CC, and MinGW GCC.
 * Designed for seamless coexistence with V3Performance v0.5.4+ (via chain_dll.txt / version_orig.dll),
 * standalone version.dll proxy startup, and external launcher remote injection.
 */
#ifndef V3MF_H
#define V3MF_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define V3MF_API_VERSION 2u
#define V3MF_LOADER_SEMVER "1.0.0"

#if defined(__GNUC__) || defined(__clang__)
#define V3MF_PRINTF(fmt_idx, arg_idx) __attribute__((format(printf, fmt_idx, arg_idx)))
#else
#define V3MF_PRINTF(fmt_idx, arg_idx)
#endif

#ifdef __cplusplus
#define V3MF_EXPORT extern "C" __declspec(dllexport)
#define V3MF_STATIC_ASSERT(cond, msg) static_assert(cond, msg)
#else
#define V3MF_EXPORT __declspec(dllexport)
#define V3MF_STATIC_ASSERT(cond, msg) _Static_assert(cond, msg)
#endif

/* ---- Standard return codes (0 = success, negative = framework error, >0 = hook/Win32 status) ---- */
#define V3MF_OK               0
#define V3MF_EFAIL           (-1)
#define V3MF_EARG            (-1)
#define V3MF_EEXIST          (-2)
#define V3MF_ENOTFOUND       (-3)
#define V3MF_EPERM           (-4)
#define V3MF_EBUSY           (-5)
#define V3MF_EQUOTA          (-6)
#define V3MF_EHOOK_CONFLICT  100

/* ---- Log severity thresholds ---- */
#define V3MF_LOG_ERROR 1
#define V3MF_LOG_WARN  2
#define V3MF_LOG_INFO  3
#define V3MF_LOG_DEBUG 4
#define V3MF_LOG_TRACE 5

/* ---- Manifest flags ---- */
#define V3MF_FLAG_NONE              0u
#define V3MF_FLAG_REQUIRE_BUILD     (1u << 0) /* Refuse to load when game build does not match game_builds */
#define V3MF_FLAG_MULTIPLAYER_SAFE  (1u << 1) /* Plugin declares deterministic / MP-safe behavior */
#define V3MF_FLAG_EARLY_INIT        (1u << 2) /* May initialize before the main thread is bound */

/* ---- Host bootstrap modes (returned by api->load_mode()) ---- */
#define V3MF_MODE_STANDALONE_PROXY  1 /* Loaded as binaries/version.dll; initialized on main thread */
#define V3MF_MODE_CHAINED_PARTNER   2 /* Loaded via V3Performance chain_dll.txt / version_orig.dll; initialized on main thread first frame */
#define V3MF_MODE_REMOTE_INJECTED   3 /* Loaded via external launcher CreateRemoteThread; initialized on main thread next frame */
#define V3MF_MODE_OFFLINE_TESTKIT   4 /* Offline PE verification harness (v3mf_testkit.h) */
#define V3MF_MODE_BUNDLED_HOST      5u /* Loaded by the bundled bootstrap */

/* ---- Core lifecycle event names ---- */
#define V3MF_EVENT_MAIN_READY     "v3mf.main_ready" /* Early plugins may register main-thread services now; no payload */
#define V3MF_EVENT_PLUGINS_LOADED "plugins_loaded" /* Emitted once on main thread after all plugins finish v3mf_plugin_load */
#define V3MF_EVENT_CONFIG_RELOAD  "config_reload"  /* Emitted on main thread via `reload [id]` command; data = const char* id or NULL */
#define V3MF_EVENT_PROCESS_EXIT   "process_exit"   /* Emitted once when RtlExitUserProcess begins; data = const int32_t* exit_code */
#define V3MF_EVENT_SERVICE_REMOVED "v3mf.service_removed" /* data = const V3MF_ServiceRemoved* */
#define V3MF_EVENT_SESSION_RESET   "v3mf.session_reset" /* data = const V3SessionResetEventV1* */
#define V3MF_EVENT_PLUGIN_FAULTED "plugin_faulted" /* Emitted when a plugin faults and is disabled; data = const V3MF_PluginFaultInfo* */

/* Optional startup observations, emitted once on the host thread before its
 * first on_frame callbacks. VFS_READY means the base roots were verified.
 * CONTENT_READY reports the result, including failures or a missed window.
 * FIRST_FRAME marks the first host poll, not a rendered frame. */
#define V3MF_EVENT_VFS_READY      "vfs_ready"
#define V3MF_EVENT_CONTENT_READY  "content_ready"
#define V3MF_EVENT_FIRST_FRAME    "first_frame"
#define V3MF_CONTENT_SERVICE      "v3mf.content.v1"
#define V3MF_CONTENT_MAX_PACKS    64u

typedef struct V3MF_StartupEvent {
    uint32_t struct_size;
    uint32_t sequence;       /* Starts at 1, process local. */
    uint32_t thread_id;
    uint32_t vfs_ready;      /* Base VFS observed before DLC / playset mounts. */
    uint32_t requested;
    uint32_t mounted;
    uint32_t failed;         /* Count of failed or skipped requests after closing registration. */
    uint32_t content_enabled;
} V3MF_StartupEvent;

typedef struct V3MF_Content {
    uint32_t struct_size;
    uint32_t version;
    /* Queue <DLL directory>/content_packs/<id> until vfs_ready returns.
     * Requires the content capability. Call during early v3mf_plugin_load or on
     * the main thread. V3MF_OK means queued for mounting on the main thread.
     * Check mounted() from content_ready or later for the actual result. */
    int (*request_pack)(const char *id);
    int (*mounted)(const char *id); /* 1 mounted, 0 absent, negative error if busy or invalid. */
} V3MF_Content;

/* Optional [lifecycle] enabled=1. The host queues snapshots from engine threads
 * and delivers them on the main thread. Both edges may arrive on one frame.
 * The load_transition event is the END of a state change, including menu/exit.
 * The borrowed V3MF_LifecycleEvent is valid only for this callback. */
#define V3MF_EVENT_LOAD_TRANSITION_BEGIN "load_transition_begin"
#define V3MF_EVENT_LOAD_TRANSITION       "load_transition"
#define V3MF_EVENT_SAVE_BEGIN            "save_begin"
#define V3MF_EVENT_SAVE_END              "save_end"

#define V3MF_LIFECYCLE_BEGIN      0u
#define V3MF_LIFECYCLE_RETURNED   1u /* Engine call returned, not proof of success or disk durability. */
#define V3MF_LIFECYCLE_UNWOUND    2u /* Original exception continues unwinding. */
#define V3MF_LIFECYCLE_INCOMPLETE 3u /* Main-thread shutdown before the matching end was observed. */

typedef struct V3MF_LifecycleEvent {
    uint32_t struct_size;
    uint32_t status;             /* V3MF_LIFECYCLE_* */
    uint64_t sequence;           /* Ordered publication number within this process, starting at 1. */
    uint64_t operation_id;       /* Sequence of the matching begin, including nested saves. */
    uint64_t generation;         /* Advances at each observed transition begin. Saves retain their generation. */
    uint64_t elapsed_us;         /* Engine call only, 0 on begin or incomplete. */
    uint32_t source_thread_id;   /* Thread entering the engine call, not the delivery thread. */
    uint32_t save_format;        /* Raw format byte for saves, UINT32_MAX for transitions. */
    char from_state[48];         /* Empty for saves or unavailable labels. No file names or engine pointers. */
    char to_state[48];
} V3MF_LifecycleEvent;

/* Optional read-only service. get_service returns NULL if capture is off or
 * unavailable. Both queries are thread-safe and return process-local counts. */
#define V3MF_LIFECYCLE_SERVICE "v3mf.lifecycle.v1"
typedef struct V3MF_Lifecycle {
    uint32_t struct_size;
    uint32_t version;
    uint64_t (*generation)(void);         /* Most recently delivered transition begin. */
    uint64_t (*dropped_operations)(void); /* Pairs omitted because the queue was full. */
} V3MF_Lifecycle;

/* ---- Per-plugin resource quotas ---- */
#define V3MF_HOOK_MAX_ARGS        16
#define V3MF_HOOK_MAX_SUBSCRIBERS 8
#define V3MF_QUOTA_FRAMES         16
#define V3MF_QUOTA_EVENTS         32
#define V3MF_QUOTA_COMMANDS       32
#define V3MF_QUOTA_SERVICES       16
#define V3MF_PATCH_MAX_BYTES      65536u

typedef void (*v3mf_frame_fn)(void *user);
typedef void (*v3mf_command_fn)(const char *args, void *user);
typedef void (*v3mf_event_fn)(const char *event_name, void *data, void *user);
typedef void (*v3mf_capture_fn)(const char *text, void *user);
typedef void (*v3mf_enum_cmd_fn)(const char *name, const char *help, const char *owner_id, void *user);

/* ---- 128-bit XMM register slot for Win64 floating-point arguments & return value ---- */
typedef union V3MF_Xmm {
    double   f64;
    float    f32;
    uint64_t u64[2];
    uint32_t u32[4];
    uint8_t  bytes[16];
} V3MF_Xmm;

V3MF_STATIC_ASSERT(sizeof(V3MF_Xmm) == 16, "V3MF_Xmm must be 16 bytes");

/*
 * Win64 Safe Hook invocation frame passed to pre/post callbacks registered via api->hook_safe.
 * Offsets are ABI-frozen and verified against the assembly pass-through thunk in src/safe_hook.c.
 *
 * Win64 calling convention mapping:
 * - Integer/pointer arguments 0..3 correspond to RCX, RDX, R8, R9 -> args[0..3].
 * - Floating-point arguments 0..3 correspond to XMM0..XMM3 -> xmm[0..3].
 * - Stack arguments 4..15 correspond to [RSP+0x28 .. RSP+0x80] -> args[4..15].
 * - Modifying args[] or xmm[] in `pre` forwards the updated values to later subscribers and the original function.
 * - Setting `skip_original = 1` in `pre` skips remaining `pre` subscribers and the original function,
 *   returning `ret` (RAX) and `xmm_ret` (XMM0) after running already-entered `post` callbacks in reverse order.
 */
typedef struct V3MF_HookCall {
    uint64_t args[V3MF_HOOK_MAX_ARGS]; /* +0x00: RCX, RDX, R8, R9, followed by 12 stack slots */
    V3MF_Xmm xmm[4];                   /* +0x80: XMM0..XMM3 floating-point argument slots */
    uint64_t ret;                      /* +0xC0: RAX integer/pointer return value */
    int32_t  skip_original;            /* +0xC8: Set to non-zero in `pre` to bypass original call */
    int32_t  reserved_pad;             /* +0xCC: Alignment padding */
    V3MF_Xmm xmm_ret;                  /* +0xD0: XMM0 floating-point return value */
    void    *user;                     /* +0xE0: Per-subscriber `user` pointer */
    void    *target;                   /* +0xE8: Hooked target function address */
    void    *original;                 /* +0xF0: Callable trampoline to the original function */
    void    *return_address;           /* +0xF8: Caller return address on entry */
    uint64_t scratch[2];               /* +0x100: Per-subscriber zeroed scratch slots for pre->post state */
} V3MF_HookCall;

V3MF_STATIC_ASSERT(offsetof(V3MF_HookCall, args) == 0x00, "V3MF_HookCall.args offset");
V3MF_STATIC_ASSERT(offsetof(V3MF_HookCall, xmm) == 0x80, "V3MF_HookCall.xmm offset");
V3MF_STATIC_ASSERT(offsetof(V3MF_HookCall, ret) == 0xC0, "V3MF_HookCall.ret offset");
V3MF_STATIC_ASSERT(offsetof(V3MF_HookCall, skip_original) == 0xC8, "V3MF_HookCall.skip_original offset");
V3MF_STATIC_ASSERT(offsetof(V3MF_HookCall, xmm_ret) == 0xD0, "V3MF_HookCall.xmm_ret offset");
V3MF_STATIC_ASSERT(offsetof(V3MF_HookCall, user) == 0xE0, "V3MF_HookCall.user offset");
V3MF_STATIC_ASSERT(offsetof(V3MF_HookCall, target) == 0xE8, "V3MF_HookCall.target offset");
V3MF_STATIC_ASSERT(offsetof(V3MF_HookCall, original) == 0xF0, "V3MF_HookCall.original offset");
V3MF_STATIC_ASSERT(offsetof(V3MF_HookCall, return_address) == 0xF8, "V3MF_HookCall.return_address offset");
V3MF_STATIC_ASSERT(offsetof(V3MF_HookCall, scratch) == 0x100, "V3MF_HookCall.scratch offset");
V3MF_STATIC_ASSERT(sizeof(V3MF_HookCall) == 0x110, "V3MF_HookCall size must be 0x110");

typedef void (*v3mf_hook_fn)(V3MF_HookCall *call);

/*
 * Compile-time exported plugin manifest (`v3mf_plugin_manifest`).
 * IMPORTANT: All string fields MUST be compile-time string literals (or NULL) residing inside
 * the plugin DLL image, because the host inspects this structure directly from the PE file on disk
 * BEFORE calling LoadLibraryW. Rejected or incompatible DLLs are never mapped into the game process.
 */
typedef struct V3MF_PluginManifest {
    uint32_t    struct_size;     /* sizeof(V3MF_PluginManifest) */
    uint32_t    flags;           /* Bitmask of V3MF_FLAG_* */
    uint32_t    min_api_version; /* Minimum API required by this plugin, independent of SDK version */
    uint32_t    reserved;        /* Must be 0 */
    const char *id;              /* Unique plugin ID, e.g. "author.my_mod" (lowercase ASCII, [a-z0-9._-]) */
    const char *version;         /* Semantic version, e.g. "1.0.0" */
    const char *author;          /* Author name */
    const char *description;     /* Short one-line summary */
    const char *game_builds;     /* ';'-separated build filters, e.g. "release/1.15.3;release/1.15*" or "*" */
    const char *dependencies;    /* ';'/','-separated required plugin IDs loaded before this plugin, or NULL */
    /* hook patch exec script content gui data config. NULL falls back to JSON
     * or no privileges. gfx always needs both declarations and explicit consent. */
    const char *capabilities;
} V3MF_PluginManifest;

#define V3MF_PLUGIN_MANIFEST_EX(id_, ver_, author_, desc_, builds_, deps_, caps_, flags_, min_api_) \
    V3MF_EXPORT const V3MF_PluginManifest v3mf_plugin_manifest = {                                  \
        (uint32_t)sizeof(V3MF_PluginManifest),                                                      \
        (uint32_t)(flags_),                                                                         \
        (uint32_t)(min_api_),                                                                       \
        0u,                                                                                         \
        (id_),                                                                                      \
        (ver_),                                                                                     \
        (author_),                                                                                  \
        (desc_),                                                                                    \
        (builds_),                                                                                  \
        (deps_),                                                                                    \
        (caps_)                                                                                     \
    }

#define V3MF_PLUGIN_MANIFEST(id_, ver_, author_, desc_, builds_) \
    V3MF_PLUGIN_MANIFEST_EX((id_), (ver_), (author_), (desc_), (builds_), (const char *)0, (const char *)0, 0u, 1u)

/* Entry ownership. The kind identifies the manager, not an individual subscriber.
 * A nonempty counter name identifies an opt-in, read-only V3P statistic. */
#define V3MF_HOOK_TASK     1u
#define V3MF_HOOK_SAFE     2u
#define V3MF_HOOK_RAW      3u
#define V3MF_HOOK_PATCH    4u
#define V3MF_HOOK_PREPARED 1u
#define V3MF_HOOK_ACTIVE   2u
#define V3MF_HOOK_RETAINED 3u
#define V3MF_EVENT_HOOK_SAMPLE "hook_sample"

typedef struct V3MF_HookInfo {
    uint32_t struct_size;      /* Set to sizeof(V3MF_HookInfo) before query_hook. */
    uint32_t kind;
    uint32_t state;
    uint32_t writers;          /* Includes safe hook subscribers, excludes observers. */
    const void *target;
    const void *protected_begin;
    size_t protected_size;
    uint64_t value;            /* Latest counter value, not necessarily total calls. */
    char counter[48];          /* Empty for exclusive entries without telemetry. */
} V3MF_HookInfo;
typedef void (*v3mf_enum_hook_fn)(const V3MF_HookInfo *info, void *user);

/* A borrowed service table is no longer available. Copy the name if needed.
 * The provider and its storage must outlive any outstanding calls. */
typedef struct V3MF_ServiceRemoved {
    uint32_t struct_size;
    char name[96];
} V3MF_ServiceRemoved;

/* Payload of V3MF_EVENT_PLUGIN_FAULTED */
typedef struct V3MF_PluginFaultInfo {
    uint32_t    struct_size;
    uint32_t    exception_code;
    const char *plugin_id;
    void       *module_handle;
    const char *stage;
} V3MF_PluginFaultInfo;

/*
 * Host service table passed to `v3mf_plugin_load(const V3MF_API *api)`.
 * Stability contract: fields are never reordered or removed; future versions only append at the end.
 * Always check optional newer fields with `V3MF_HAS(api, field_name)`.
 */
typedef struct V3MF_API {
    uint32_t api_version; /* V3MF_API_VERSION */
    uint32_t struct_size; /* sizeof(V3MF_API) provided by the host */

    /* Host & game identity (thread-safe, immutable after init) */
    const char *(*loader_version)(void);
    int         (*load_mode)(void);              /* V3MF_MODE_* */
    uintptr_t   (*image_base)(void);             /* Base address of victoria3.exe (or mapped offline image) */
    size_t      (*image_size)(void);             /* SizeOfImage of main module */
    const char *(*game_version)(void);           /* e.g. "release/1.15.3" from caligula_branch.txt */
    const char *(*game_build_id)(void);          /* "<TimeDateStamp hex>-<SizeOfImage hex>", e.g. "6b0d428d-612f000" */
    int         (*build_matches)(const char *build_list);
    uint32_t    (*main_thread_id)(void);         /* 0 until the host binds the main thread */

    /* Directory queries (UTF-8 and UTF-16, trailing backslash included; thread-safe) */
    const char    *(*game_dir_utf8)(void);       /* <Victoria 3>\binaries\ */
    const char    *(*framework_dir_utf8)(void);  /* Active directory containing framework.ini */
    const char    *(*user_dir_utf8)(void);       /* <Documents>\Paradox Interactive\Victoria 3\ */
    const char    *(*plugin_dir_utf8)(void);     /* Directory containing the calling plugin DLL itself! */
    const wchar_t *(*game_dir_w)(void);
    const wchar_t *(*framework_dir_w)(void);

    /* Logging & interactive debug console (thread-safe) */
    void (*log)(int level, const char *tag, const char *fmt, ...) V3MF_PRINTF(3, 4);
    int  (*log_level)(const char *tag);
    int  (*print)(const char *fmt, ...) V3MF_PRINTF(1, 2);

    /* Console commands (serialized execution; handlers run on calling/console thread) */
    int (*register_command)(const char *name, const char *help, v3mf_command_fn fn, void *user);
    int (*unregister_command)(const char *name);
    int (*enum_commands)(v3mf_enum_cmd_fn fn, void *user);
    int (*exec_command)(const char *line);
    int (*exec_capture)(const char *line, v3mf_capture_fn sink, void *user);

    /* Engine code discovery without hardcoded addresses (read-only, thread-safe) */
    void *(*pattern_scan)(const char *ida_pattern);        /* Unique/first match in .text ("48 89 5C 24 ?? ...") */
    void *(*find_string)(const char *exact_ascii);         /* Exact NUL-terminated string in .rdata / .data */
    void *(*find_xref)(const void *target, int index);     /* index-th RIP-relative reference in .text */
    void *(*function_start)(const void *code_addr);        /* Exact function start from PE .pdata unwind table */

    /* Hooking & controlled memory patching (module-attributed, auto-rolled back on load failure) */
    int (*hook_safe)(void *target, v3mf_hook_fn pre, v3mf_hook_fn post, void *user);
    int (*hook_raw)(void *target, void *detour, void **out_original);
    int (*unhook)(void *target);
    int (*patch_bytes)(void *addr, const void *data, size_t len);

    /* Main-thread scheduling, inter-plugin event bus & shared service registry */
    int (*on_frame)(v3mf_frame_fn fn, void *user);
    int (*off_frame)(v3mf_frame_fn fn, void *user);
    int (*run_on_main)(v3mf_frame_fn fn, void *user);

    int (*on_event)(const char *event_name, v3mf_event_fn fn, void *user);
    int (*off_event)(const char *event_name, v3mf_event_fn fn, void *user);
    int (*emit_event)(const char *event_name, void *data);

    int         (*register_service)(const char *service_name, const void *service_table);
    int         (*unregister_service)(const char *service_name);
    const void *(*get_service)(const char *service_name);

    /* Optional v1 tail. Enumeration and samples use copies valid during the callback.
     * subscribe_hook delivers V3MF_EVENT_HOOK_SAMPLE with a V3MF_HookInfo copy
     * on the host thread. Values are coalesced, never sent from the game's hook. */
    int (*query_hook)(const void *target, V3MF_HookInfo *info);
    int (*enum_hooks)(v3mf_enum_hook_fn fn, void *user);
    int (*subscribe_hook)(const void *target, v3mf_event_fn fn, void *user);
    int (*unsubscribe_hook)(const void *target, v3mf_event_fn fn, void *user);

    /* Optional v2 tail. Check V3MF_HAS even when api_version >= 2.
     * Identity refers to the executable file on disk, not its mapped image. */
    const char *(*exe_sha256)(void); /* 64 lowercase hex digits or ""; host-owned */
    uint64_t (*exe_size)(void);      /* Bytes, or 0 if unavailable */
    int (*is_early_init_phase)(void); /* Nonzero during early initialization only */
    /* Only returns a service published by this loaded plugin ID. No fallback
     * to a different provider. Host services still use get_service. */
    const void *(*get_service_from)(const char *plugin_id, const char *service_name);
} V3MF_API;

#define V3MF_HAS(api, field) \
    ((api) != NULL && (api)->struct_size >= (uint32_t)(offsetof(V3MF_API, field) + sizeof((api)->field)) && (api)->field != NULL)

/* Required plugin entrypoint (return 0 = V3MF_OK; non-zero = abort and auto-rollback this plugin) */
typedef int (*v3mf_plugin_load_fn)(const V3MF_API *api);

/* Host exports for diagnostics and test harnesses */
typedef const V3MF_API *(*v3mf_get_api_fn)(void);
typedef int (*v3mf_host_init_sync_fn)(void);

/* Bootstrap-only exports. Plugins use V3MF_API and versioned services. */
typedef int (*v3mf_set_exe_identity_fn)(uint64_t file_size, const char *sha256_hex64);
typedef int (*v3mf_register_host_service_fn)(const char *service_name, const void *service_table);
typedef int (*v3mf_post_host_event_main_fn)(const char *event_name, const void *payload, size_t payload_size);
typedef int (*v3mf_host_init_early_sync_fn)(void);

#if defined(V3MF_BUILDING_HOST) && V3MF_BUILDING_HOST
V3MF_EXPORT int v3mf_set_exe_identity(uint64_t file_size, const char *sha256_hex64);
V3MF_EXPORT int v3mf_register_host_service(const char *service_name, const void *service_table);
V3MF_EXPORT int v3mf_post_host_event_main(const char *event_name, const void *payload, size_t payload_size);
V3MF_EXPORT int v3mf_host_init_early_sync(void);
#endif

#ifdef __cplusplus
}
#endif

#endif /* V3MF_H */
