/*
 * V3ModFramework SDK - Offline Victoria 3 Executable Verification Testkit
 *
 * SPDX-License-Identifier: MIT
 *
 * Maps a real `victoria3.exe` read-only by PE section VirtualAddress layout without executing
 * a single instruction of the game, providing a full mock `V3MF_API` so plugin authors can
 * validate all strings, XREFs, .pdata functions, IDA patterns, and `v3mf_plugin_load` offline!
 */
#ifndef V3MF_TESTKIT_H
#define V3MF_TESTKIT_H

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../include/v3mf.h"
#include "v3mf_anchor.h"
#include "v3mf_sdk.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The fixture is single-threaded. It keeps copies of names and borrows
 * callbacks, service tables and user data until removed or closed. */
typedef struct { v3mf_frame_fn fn; void *user; } V3mfTkFrame_;
typedef struct { char name[128]; v3mf_event_fn fn; void *user; } V3mfTkEvent_;
typedef struct { char name[128], help[256]; v3mf_command_fn fn; void *user; } V3mfTkCommand_;
typedef struct { char name[128], provider[128]; const void *table; } V3mfTkService_;

typedef struct V3mfTestkitState_ {
    uint8_t *mapped_image;
    size_t   image_size;
    uint64_t exe_size;
    char     exe_sha256[65];
    char     game_version[128];
    char     build_id[64];
    char     game_dir[1024];
    int      early_phase;
    int      hooks_installed;
    int      commands_registered;
    int      events_subscribed;
    int      frames_registered;
    int      services_registered;
    int      quiet;
    uint32_t main_tid;
    int pending, stepping, executing, depth;
    V3mfTkFrame_ frames[V3MF_QUOTA_FRAMES], tasks[V3MF_QUOTA_FRAMES];
    V3mfTkEvent_ events[V3MF_QUOTA_EVENTS];
    V3mfTkCommand_ commands[V3MF_QUOTA_COMMANDS];
    V3mfTkService_ services[V3MF_QUOTA_SERVICES];
    v3mf_capture_fn sink;
    void *sink_user;
    V3MF_API api;
} V3mfTestkitState_;

static V3mfTestkitState_ g_v3mf_tk_;

static inline const char *v3mf_tk_loader_ver_(void) { return V3MF_LOADER_SEMVER; }
static inline int v3mf_tk_load_mode_(void) { return V3MF_MODE_OFFLINE_TESTKIT; }
static inline uintptr_t v3mf_tk_base_(void) { return (uintptr_t)g_v3mf_tk_.mapped_image; }
static inline size_t v3mf_tk_size_(void) { return g_v3mf_tk_.image_size; }
/* The header-only testkit records raw file size; tests may supply an explicit digest. */
static inline const char *v3mf_tk_exe_sha256_(void) { return g_v3mf_tk_.exe_sha256; }
static inline uint64_t v3mf_tk_exe_size_(void) { return g_v3mf_tk_.exe_size; }
static inline int v3mf_tk_early_(void) { return g_v3mf_tk_.early_phase; }
static inline void v3mf_testkit_set_early_phase(int early) { g_v3mf_tk_.early_phase = early ? 1 : 0; }
static inline void v3mf_testkit_set_exe_sha256(const char *hex64) {
    if (!hex64 || !*hex64) {
        g_v3mf_tk_.exe_sha256[0] = '\0';
        return;
    }
    snprintf(g_v3mf_tk_.exe_sha256, sizeof(g_v3mf_tk_.exe_sha256), "%.64s", hex64);
}
static inline const char *v3mf_tk_game_ver_(void) { return g_v3mf_tk_.game_version; }
static inline const char *v3mf_tk_build_id_(void) { return g_v3mf_tk_.build_id; }
static inline uint32_t v3mf_tk_main_tid_(void) { return g_v3mf_tk_.main_tid; }
static inline const char *v3mf_tk_dir_(void) { return g_v3mf_tk_.game_dir; }
static inline const wchar_t *v3mf_tk_wdir_(void) { return L".\\"; }
static inline int v3mf_tk_log_level_(const char *tag) { (void)tag; return V3MF_LOG_DEBUG; }

static inline int v3mf_tk_build_matches_(const char *list) {
    if (!list || list[0] == '\0' || strcmp(list, "*") == 0) return 1;
    const char *p = list;
    while (*p) {
        while (*p == ';' || *p == ' ' || *p == '\t') ++p;
        if (*p == '\0') break;
        const char *e = p;
        while (*e != '\0' && *e != ';') ++e;
        size_t len = (size_t)(e - p);
        while (len > 0 && (p[len - 1] == ' ' || p[len - 1] == '\t')) --len;
        if (len == 1 && p[0] == '*') return 1;
        if (len > 0 && p[len - 1] == '*') {
            size_t plen = len - 1;
            if (_strnicmp(g_v3mf_tk_.game_version, p, plen) == 0 ||
                _strnicmp(g_v3mf_tk_.build_id, p, plen) == 0) return 1;
        } else if (len > 0) {
            if ((strlen(g_v3mf_tk_.game_version) == len && _strnicmp(g_v3mf_tk_.game_version, p, len) == 0) ||
                (strlen(g_v3mf_tk_.build_id) == len && _strnicmp(g_v3mf_tk_.build_id, p, len) == 0)) return 1;
        }
        p = e;
    }
    return 0;
}

static inline void v3mf_tk_log_(int level, const char *tag, const char *fmt, ...) {
    if (g_v3mf_tk_.quiet && level > V3MF_LOG_ERROR) return;
    va_list ap;
    va_start(ap, fmt);
    fprintf(stdout, "[testkit][%s] ", tag ? tag : "?");
    vfprintf(stdout, fmt, ap);
    fprintf(stdout, "\n");
    va_end(ap);
}

static inline int v3mf_tk_print_(const char *fmt, ...) {
    if (!fmt) return V3MF_EARG;
    char buf[2048];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n < 0) return V3MF_EFAIL;
    if (g_v3mf_tk_.sink) g_v3mf_tk_.sink(buf, g_v3mf_tk_.sink_user);
    else if (!g_v3mf_tk_.quiet) puts(buf);
    return n;
}

static inline void *v3mf_tk_pattern_scan_(const char *ida_pattern) {
    V3mfPeSection text;
    V3mfCompiledPattern pat;
    if (!v3mf_find_pe_section(v3mf_tk_base_(), v3mf_tk_size_(), ".text", &text)) return NULL;
    if (!v3mf_compile_pattern(ida_pattern, &pat) || text.size < pat.len) return NULL;
    size_t limit = text.size - pat.len;
    for (size_t i = 0; i <= limit; ++i) {
        if (pat.mask[0] && text.base[i] != pat.bytes[0]) continue;
        if (v3mf_pattern_matches_at(&pat, text.base + i, text.size - i)) {
            return (void *)(text.base + i);
        }
    }
    return NULL;
}

static inline void *v3mf_tk_find_string_(const char *exact_ascii) {
    if (!exact_ascii) return NULL;
    size_t slen = strlen(exact_ascii) + 1; /* include NUL terminator */
    const char *sec_names[2] = { ".rdata", ".data" };
    for (int s = 0; s < 2; ++s) {
        V3mfPeSection sec;
        if (!v3mf_find_pe_section(v3mf_tk_base_(), v3mf_tk_size_(), sec_names[s], &sec)) continue;
        if (sec.size < slen) continue;
        size_t limit = sec.size - slen;
        uint8_t first = (uint8_t)exact_ascii[0];
        for (size_t i = 0; i <= limit; ++i) {
            if (sec.base[i] == first && memcmp(sec.base + i, exact_ascii, slen) == 0) {
                return (void *)(sec.base + i);
            }
        }
    }
    return NULL;
}

static inline void *v3mf_tk_find_xref_(const void *target, int index) {
    if (!target || index < 0) return NULL;
    V3mfPeSection text;
    if (!v3mf_find_pe_section(v3mf_tk_base_(), v3mf_tk_size_(), ".text", &text) || text.size < 7) return NULL;
    uintptr_t tgt = (uintptr_t)target;
    int seen = 0;

    /* Scan RIP-relative LEA / MOV / CMP / CALL / JMP rel32 in .text */
    for (size_t i = 0; i + 5 <= text.size; ++i) {
        const uint8_t *p = text.base + i;
        /* 1) REX.W/R + LEA/MOV reg, [rip+disp32] -> 48/4C 8D/8B modrm(mod=00, rm=101) disp32 (7 bytes) */
        if (i + 7 <= text.size && (p[0] & 0xF8u) == 0x48u && (p[1] == 0x8Du || p[1] == 0x8Bu) && (p[2] & 0xC7u) == 0x05u) {
            int32_t disp = 0;
            memcpy(&disp, p + 3, 4);
            uintptr_t resolved = (uintptr_t)(p + 7) + (intptr_t)disp;
            if (resolved == tgt) {
                if (seen == index) return (void *)p;
                ++seen;
            }
            continue;
        }
        /* 2) Unprefixed LEA/MOV/CMP [rip+disp32] -> 8D/8B/39/3B modrm(mod=00, rm=101) disp32 (6 bytes) */
        if (i + 6 <= text.size && (p[0] == 0x8Du || p[0] == 0x8Bu || p[0] == 0x39u || p[0] == 0x3Bu) && (p[1] & 0xC7u) == 0x05u) {
            int32_t disp = 0;
            memcpy(&disp, p + 2, 4);
            uintptr_t resolved = (uintptr_t)(p + 6) + (intptr_t)disp;
            if (resolved == tgt) {
                if (seen == index) return (void *)p;
                ++seen;
            }
            continue;
        }
        /* 3) Direct E8/E9 rel32 CALL/JMP (5 bytes) */
        if (p[0] == 0xE8u || p[0] == 0xE9u) {
            int32_t disp = 0;
            memcpy(&disp, p + 1, 4);
            uintptr_t resolved = (uintptr_t)(p + 5) + (intptr_t)disp;
            if (resolved == tgt) {
                if (seen == index) return (void *)p;
                ++seen;
            }
        }
    }
    return NULL;
}

static inline void *v3mf_tk_function_start_(const void *code_addr) {
    if (!code_addr) return NULL;
    uintptr_t base = v3mf_tk_base_();
    size_t sz = v3mf_tk_size_();
    uintptr_t addr = (uintptr_t)code_addr;
    if (addr < base || addr >= base + sz) return NULL;
    uint32_t rva = (uint32_t)(addr - base);

    V3mfPeSection pdata;
    if (!v3mf_find_pe_section(base, sz, ".pdata", &pdata) || pdata.size < 12) return NULL;

    typedef struct V3mfRuntimeFn_ {
        uint32_t begin_addr;
        uint32_t end_addr;
        uint32_t unwind_info;
    } V3mfRuntimeFn_;

    const V3mfRuntimeFn_ *table = (const V3mfRuntimeFn_ *)pdata.base;
    size_t count = pdata.size / sizeof(V3mfRuntimeFn_);

    /* Binary search in sorted .pdata table, then follow chained unwind info (UNW_FLAG_CHAININFO = 0x4) */
    size_t lo = 0, hi = count;
    const V3mfRuntimeFn_ *hit = NULL;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (rva < table[mid].begin_addr) {
            hi = mid;
        } else if (rva >= table[mid].end_addr) {
            lo = mid + 1;
        } else {
            hit = &table[mid];
            break;
        }
    }
    if (!hit) return NULL;

    for (int depth = 0; depth < 16 && hit; ++depth) {
        uint32_t uw_rva = hit->unwind_info;
        if ((uw_rva & 1u) != 0u) {
            uint32_t parent_off = uw_rva & ~1u;
            if (parent_off + sizeof(V3mfRuntimeFn_) > sz) break;
            hit = (const V3mfRuntimeFn_ *)(base + parent_off);
            continue;
        }
        if (uw_rva + 4 > sz) break;
        const uint8_t *uw = (const uint8_t *)(base + uw_rva);
        uint8_t flags = (uint8_t)(uw[0] >> 3);
        if ((flags & 0x04u) == 0) break; /* Not UNW_FLAG_CHAININFO */
        uint8_t num_codes = uw[2];
        size_t chain_off = 4 + ((size_t)((num_codes + 1u) & ~1u) * 2u);
        if (uw_rva + chain_off + sizeof(V3mfRuntimeFn_) > sz) break;
        hit = (const V3mfRuntimeFn_ *)(uw + chain_off);
    }
    return (hit && hit->begin_addr < sz) ? (void *)(base + hit->begin_addr) : NULL;
}

static inline int v3mf_tk_hook_safe_(void *t, v3mf_hook_fn pre, v3mf_hook_fn post, void *u) {
    (void)u;
    if (!t || (!pre && !post)) return V3MF_EARG;
    g_v3mf_tk_.hooks_installed++;
    return V3MF_OK;
}
static inline int v3mf_tk_hook_raw_(void *t, void *d, void **o) {
    if (!t || !d) return V3MF_EARG;
    if (o) *o = t;
    g_v3mf_tk_.hooks_installed++;
    return V3MF_OK;
}
static inline int v3mf_tk_unhook_(void *t) { return t ? V3MF_OK : V3MF_EARG; }
static inline int v3mf_tk_patch_(void *a, const void *d, size_t n) { return (a && d && n > 0) ? V3MF_OK : V3MF_EARG; }
static inline int v3mf_tk_name_(const char *name) {
    return name && *name && strlen(name) < 128;
}

static inline int v3mf_tk_on_frame_(v3mf_frame_fn fn, void *user) {
    V3mfTestkitState_ *s = &g_v3mf_tk_;
    if (!fn) return V3MF_EARG;
    if (s->frames_registered >= V3MF_QUOTA_FRAMES) return V3MF_EQUOTA;
    V3mfTkFrame_ entry = {fn, user};
    s->frames[s->frames_registered++] = entry;
    return V3MF_OK;
}

static inline int v3mf_tk_off_frame_(v3mf_frame_fn fn, void *user) {
    V3mfTestkitState_ *s = &g_v3mf_tk_;
    if (!fn) return V3MF_EARG;
    for (int i = 0; i < s->frames_registered; ++i) {
        V3mfTkFrame_ *p = &s->frames[i];
        if (fn != p->fn || user != p->user) continue;
        memmove(p, p+1, (--s->frames_registered - i) * sizeof(*p));
        return V3MF_OK;
    }
    return V3MF_ENOTFOUND;
}

static inline int v3mf_tk_run_main_(v3mf_frame_fn fn, void *user) {
    V3mfTestkitState_ *s = &g_v3mf_tk_;
    if (!fn) return V3MF_EARG;
    if (s->pending >= V3MF_QUOTA_FRAMES) return V3MF_EQUOTA;
    V3mfTkFrame_ entry = {fn, user};
    s->tasks[s->pending++] = entry;
    return V3MF_OK;
}

/* Like the host, drain tasks before snapshotting frame subscriptions. Put
 * a bound on a self-rescheduling fixture so a test cannot hang the pump. */
static inline int v3mf_testkit_step(void) {
    V3mfTestkitState_ *s = &g_v3mf_tk_;
    if (!s->main_tid || GetCurrentThreadId() != s->main_tid) return V3MF_EPERM;
    if (s->stepping) return V3MF_EBUSY;
    s->stepping = 1;
    int budget = 1024;
    while (s->pending) {
        if (!budget--) { s->stepping = 0; return V3MF_EQUOTA; }
        V3mfTkFrame_ job = s->tasks[0];
        memmove(s->tasks, s->tasks + 1, --s->pending * sizeof(job));
        job.fn(job.user);
    }
    V3mfTkFrame_ copy[V3MF_QUOTA_FRAMES];
    int count = s->frames_registered;
    memcpy(copy, s->frames, count * sizeof(*copy));
    for (int i = 0; i < count; ++i) copy[i].fn(copy[i].user);
    s->stepping = 0;
    return V3MF_OK;
}

static inline int v3mf_tk_reg_cmd_(const char *name, const char *help, v3mf_command_fn fn, void *user) {
    V3mfTestkitState_ *s = &g_v3mf_tk_;
    if (!v3mf_tk_name_(name) || !fn) return V3MF_EARG;
    for (int i = 0; i < s->commands_registered; ++i)
        if (!_stricmp(s->commands[i].name, name)) return V3MF_EEXIST;
    if (s->commands_registered >= V3MF_QUOTA_COMMANDS) return V3MF_EQUOTA;
    V3mfTkCommand_ *cmd = &s->commands[s->commands_registered++];
    snprintf(cmd->name, sizeof(cmd->name), "%s", name);
    snprintf(cmd->help, sizeof(cmd->help), "%s", help ? help : "");
    cmd->fn = fn;
    cmd->user = user;
    return V3MF_OK;
}

static inline int v3mf_tk_unreg_cmd_(const char *name) {
    V3mfTestkitState_ *s = &g_v3mf_tk_;
    if (!v3mf_tk_name_(name)) return V3MF_EARG;
    for (int i = 0; i < s->commands_registered; ++i) {
        V3mfTkCommand_ *p = &s->commands[i];
        if (_stricmp(name, p->name)) continue;
        memmove(p, p+1, (--s->commands_registered - i) * sizeof(*p));
        return V3MF_OK;
    }
    return V3MF_ENOTFOUND;
}

static inline int v3mf_tk_enum_cmd_(v3mf_enum_cmd_fn fn, void *user) {
    if (!fn) return V3MF_EARG;
    V3mfTkCommand_ copy[V3MF_QUOTA_COMMANDS];
    int count = g_v3mf_tk_.commands_registered;
    memcpy(copy, g_v3mf_tk_.commands, count * sizeof(*copy));
    for (int i = 0; i < count; ++i) fn(copy[i].name, copy[i].help, "testkit", user);
    return V3MF_OK;
}

static inline int v3mf_tk_exec_cap_(const char *line, v3mf_capture_fn sink, void *user) {
    V3mfTestkitState_ *s = &g_v3mf_tk_;
    if (!line) return V3MF_EARG;
    if (s->executing) return V3MF_EBUSY;
    line += strspn(line, " \t");
    size_t len = strcspn(line, " \t");
    if (!len) return V3MF_OK;
    for (int i = 0; i < s->commands_registered; ++i) {
        const V3mfTkCommand_ *p = &s->commands[i];
        if (strlen(p->name) != len || _strnicmp(p->name, line, len)) continue;
        s->executing = 1;
        s->sink = sink;
        s->sink_user = user;
        const char *args = line + len;
        p->fn(args + strspn(args, " \t"), p->user);
        s->sink = NULL;
        s->sink_user = NULL;
        s->executing = 0;
        return V3MF_OK;
    }
    return V3MF_ENOTFOUND;
}
static inline int v3mf_tk_exec_cmd_(const char *line) {
    return v3mf_tk_exec_cap_(line, NULL, NULL);
}

static inline int v3mf_tk_on_ev_(const char *name, v3mf_event_fn fn, void *user) {
    V3mfTestkitState_ *s = &g_v3mf_tk_;
    if (!v3mf_tk_name_(name) || !fn) return V3MF_EARG;
    if (s->events_subscribed >= V3MF_QUOTA_EVENTS) return V3MF_EQUOTA;
    V3mfTkEvent_ *p = &s->events[s->events_subscribed++];
    snprintf(p->name, sizeof(p->name), "%s", name);
    p->fn = fn;
    p->user = user;
    return V3MF_OK;
}

static inline int v3mf_tk_off_ev_(const char *name, v3mf_event_fn fn, void *user) {
    V3mfTestkitState_ *s = &g_v3mf_tk_;
    if (!v3mf_tk_name_(name) || !fn) return V3MF_EARG;
    for (int i = 0; i < s->events_subscribed; ++i) {
        V3mfTkEvent_ *p = &s->events[i];
        if (_stricmp(name, p->name) || fn != p->fn || user != p->user) continue;
        memmove(p, p+1, (--s->events_subscribed - i) * sizeof(*p));
        return V3MF_OK;
    }
    return V3MF_ENOTFOUND;
}

static inline int v3mf_testkit_emit(const char *name, void *data) {
    V3mfTestkitState_ *s = &g_v3mf_tk_;
    if (!v3mf_tk_name_(name)) return V3MF_EARG;
    if (s->depth >= 8) return V3MF_EBUSY;
    V3mfTkEvent_ copy[V3MF_QUOTA_EVENTS];
    int count = s->events_subscribed;
    memcpy(copy, s->events, count * sizeof(*copy));
    ++s->depth;
    for (int i = 0; i < count; ++i)
        if (!_stricmp(name, copy[i].name)) copy[i].fn(name, data, copy[i].user);
    --s->depth;
    return V3MF_OK;
}

static inline int v3mf_tk_emit_ev_(const char *name, void *data) {
    static const char *const reserved[] = {
        V3MF_EVENT_MAIN_READY, V3MF_EVENT_SESSION_RESET,
        V3MF_EVENT_PLUGINS_LOADED, V3MF_EVENT_PROCESS_EXIT, V3MF_EVENT_CONFIG_RELOAD,
        V3MF_EVENT_PLUGIN_FAULTED, V3MF_EVENT_SERVICE_REMOVED, V3MF_EVENT_HOOK_SAMPLE, V3MF_EVENT_CONFIG_CHANGED,
        V3MF_EVENT_LOAD_TRANSITION_BEGIN, V3MF_EVENT_LOAD_TRANSITION, V3MF_EVENT_SAVE_BEGIN,
        V3MF_EVENT_SAVE_END, V3MF_EVENT_VFS_READY, V3MF_EVENT_CONTENT_READY, V3MF_EVENT_FIRST_FRAME
    };
    if (!v3mf_tk_name_(name)) return V3MF_EARG;
    for (size_t i = 0; i < sizeof(reserved)/sizeof(*reserved); ++i)
        if (!_stricmp(name, reserved[i])) return V3MF_EPERM;
    return v3mf_testkit_emit(name, data);
}

static inline const void *v3mf_tk_get_svc_(const char *name) {
    if (!v3mf_tk_name_(name)) return NULL;
    for (int i = 0; i < g_v3mf_tk_.services_registered; ++i)
        if (!_stricmp(name, g_v3mf_tk_.services[i].name)) return g_v3mf_tk_.services[i].table;
    return NULL;
}

static inline const void *v3mf_tk_get_svc_from_(const char *provider_id, const char *name) {
    if (!v3mf_tk_name_(provider_id) || !v3mf_tk_name_(name)) return NULL;
    for (int i = 0; i < g_v3mf_tk_.services_registered; ++i) {
        const V3mfTkService_ *p = &g_v3mf_tk_.services[i];
        if (p->provider[0] && !_stricmp(provider_id, p->provider) && !_stricmp(name, p->name))
            return p->table;
    }
    return NULL;
}

static inline int v3mf_testkit_provide_from(const char *provider_id, const char *name, const void *table) {
    V3mfTestkitState_ *s = &g_v3mf_tk_;
    if (!v3mf_tk_name_(name) || strlen(name) >= 96 || !table) return V3MF_EARG;
    if (provider_id && *provider_id && strlen(provider_id) >= 128) return V3MF_EARG;
    for (int i = 0; i < s->services_registered; ++i)
        if (!_stricmp(name, s->services[i].name)) return V3MF_EEXIST;
    if (s->services_registered >= V3MF_QUOTA_SERVICES) return V3MF_EQUOTA;
    V3mfTkService_ *p = &s->services[s->services_registered++];
    snprintf(p->name, sizeof(p->name), "%s", name);
    snprintf(p->provider, sizeof(p->provider), "%s", (provider_id && *provider_id) ? provider_id : "");
    p->table = table;
    return V3MF_OK;
}

static inline int v3mf_testkit_provide(const char *name, const void *table) {
    return v3mf_testkit_provide_from(NULL, name, table);
}

static inline int v3mf_testkit_withdraw(const char *name) {
    V3mfTestkitState_ *s = &g_v3mf_tk_;
    if (!v3mf_tk_name_(name)) return V3MF_EARG;
    for (int i = 0; i < s->services_registered; ++i) {
        V3mfTkService_ *p = &s->services[i];
        if (_stricmp(name, p->name)) continue;
        if (!p->table || s->depth >= 8) return V3MF_EBUSY;
        V3MF_ServiceRemoved event = {sizeof(event), {0}};
        snprintf(event.name, sizeof(event.name), "%s", p->name);
        p->table = NULL;
        v3mf_testkit_emit(V3MF_EVENT_SERVICE_REMOVED, &event);
        /* A nested withdrawal can shift the array. Re-find our reserved entry. */
        for (i = 0; i < s->services_registered; ++i)
            if (!_stricmp(name, s->services[i].name)) break;
        if (i == s->services_registered) return V3MF_ENOTFOUND;
        p = &s->services[i];
        memmove(p, p+1, (--s->services_registered - i) * sizeof(*p));
        return V3MF_OK;
    }
    return V3MF_ENOTFOUND;
}

static inline int v3mf_tk_builtin_(const char *name) {
    static const char *const reserved[] = {
        V3MF_LIFECYCLE_SERVICE, V3MF_GUI_SERVICE, V3MF_CONTENT_SERVICE, V3MF_CONFIG_SERVICE,
        V3MF_DATA_SERVICE, V3MF_OBJECTS_SERVICE, V3MF_SCRIPT_SERVICE,
        V3MF_VFS_SERVICE, V3MF_GUI_VARS_SERVICE, V3MF_GFX_SERVICE,
        V3MF_MAP_OVERLAY_SERVICE, V3MF_TASK_SERVICE, V3MF_MEMORY_SERVICE
    };
    if (!name) return 0;
    for (size_t i = 0; i < sizeof(reserved)/sizeof(*reserved); ++i)
        if (!_stricmp(name, reserved[i])) return 1;
    return 0;
}

/* Optional offline no-op / synthetic service stubs for the 6 PR #33 services.
 * Opt-in via v3mf_testkit_provide_default_services() so plugin tests can still
 * supply their own custom mock tables without colliding with V3MF_EEXIST. */
static inline int v3mf_tk_vfs_mount_mem_(const char *p, const void *b, size_t n, uint32_t f) {
    (void)b; (void)n; (void)f;
    return (p && *p) ? V3MF_OK : V3MF_EARG;
}
static inline int v3mf_tk_vfs_mount_path_(const char *id, const char *path, uint32_t f) {
    (void)f;
    return (id && *id && path && *path) ? V3MF_OK : V3MF_EARG;
}
static inline int v3mf_tk_vfs_unmount_(void) { return V3MF_OK; }
static inline int v3mf_tk_vfs_query_(const char *key, V3MF_VfsMountInfo *out) {
    if (!key || !*key || !out || out->struct_size < sizeof(*out)) return V3MF_EARG;
    return V3MF_ENOTFOUND;
}
static inline uint64_t v3mf_tk_vfs_invalidate_(void) { return 1u; }
static inline const V3MF_Vfs *v3mf_testkit_default_vfs(void) {
    static const V3MF_Vfs s = {
        (uint32_t)sizeof(V3MF_Vfs), V3MF_VFS_VERSION,
        v3mf_tk_vfs_mount_mem_, v3mf_tk_vfs_mount_path_, v3mf_tk_vfs_mount_path_,
        v3mf_tk_vfs_unmount_, v3mf_tk_vfs_query_, v3mf_tk_vfs_invalidate_
    };
    return &s;
}

static inline int v3mf_tk_gv_set_text_(const char *k, const char *v) { return (k && *k && v) ? V3MF_OK : V3MF_EARG; }
static inline int v3mf_tk_gv_get_text_(const char *k, char *out, size_t cap) {
    if (!k || !*k || !out || !cap) return V3MF_EARG;
    out[0] = '\0';
    return V3MF_ENOTFOUND;
}
static inline int v3mf_tk_gv_set_bool_(const char *k, int v) { (void)v; return (k && *k) ? V3MF_OK : V3MF_EARG; }
static inline int v3mf_tk_gv_get_bool_(const char *k, int *out) { return (k && *k && out) ? V3MF_ENOTFOUND : V3MF_EARG; }
static inline int v3mf_tk_gv_set_i64_(const char *k, int64_t v) { (void)v; return (k && *k) ? V3MF_OK : V3MF_EARG; }
static inline int v3mf_tk_gv_get_i64_(const char *k, int64_t *out) { return (k && *k && out) ? V3MF_ENOTFOUND : V3MF_EARG; }
static inline int v3mf_tk_gv_remove_(const char *k) { return (k && *k) ? V3MF_ENOTFOUND : V3MF_EARG; }
static inline void v3mf_tk_gv_dirty_(void) {}
static inline uint64_t v3mf_tk_gv_epoch_(void) { return 0u; }
static inline const V3MF_GuiVars *v3mf_testkit_default_gui_vars(void) {
    static const V3MF_GuiVars s = {
        (uint32_t)sizeof(V3MF_GuiVars), V3MF_GUI_VARS_VERSION,
        v3mf_tk_gv_set_text_, v3mf_tk_gv_get_text_,
        v3mf_tk_gv_set_bool_, v3mf_tk_gv_get_bool_,
        v3mf_tk_gv_set_i64_, v3mf_tk_gv_get_i64_,
        v3mf_tk_gv_remove_, v3mf_tk_gv_dirty_, v3mf_tk_gv_epoch_
    };
    return &s;
}

static inline int v3mf_tk_gfx_sub_present_(v3mf_gfx_present_fn fn, void *u, int32_t o, uint32_t p) {
    (void)u; (void)o;
    return (fn && (p == V3MF_GFX_PHASE_PRE || p == V3MF_GFX_PHASE_POST)) ? V3MF_OK : V3MF_EARG;
}
static inline int v3mf_tk_gfx_unsub_present_(v3mf_gfx_present_fn fn, void *u) { (void)u; return fn ? V3MF_OK : V3MF_EARG; }
static inline int v3mf_tk_gfx_sub_resize_(v3mf_gfx_resize_fn fn, void *u) { (void)u; return fn ? V3MF_OK : V3MF_EARG; }
static inline int v3mf_tk_gfx_sub_dev_(v3mf_gfx_device_fn fn, void *u) { (void)u; return fn ? V3MF_OK : V3MF_EARG; }
static inline int v3mf_tk_gfx_sub_wnd_(v3mf_gfx_wndproc_fn fn, void *u, int32_t o) { (void)u; (void)o; return fn ? V3MF_OK : V3MF_EARG; }
static inline int v3mf_tk_gfx_unsub_wnd_(v3mf_gfx_wndproc_fn fn, void *u) { (void)u; return fn ? V3MF_OK : V3MF_EARG; }
static inline int v3mf_tk_gfx_hk_(uint32_t vk, uint32_t mods, v3mf_gfx_hotkey_fn fn, void *u) {
    (void)mods; (void)u;
    return (vk && fn) ? V3MF_OK : V3MF_EARG;
}
static inline int v3mf_tk_gfx_active_(void) { return 0; }
static inline const V3MF_Gfx *v3mf_testkit_default_gfx(void) {
    static const V3MF_Gfx s = {
        (uint32_t)sizeof(V3MF_Gfx), V3MF_GFX_VERSION,
        v3mf_tk_gfx_sub_present_, v3mf_tk_gfx_unsub_present_,
        v3mf_tk_gfx_sub_resize_, v3mf_tk_gfx_sub_resize_,
        v3mf_tk_gfx_sub_dev_, v3mf_tk_gfx_sub_dev_,
        v3mf_tk_gfx_sub_wnd_, v3mf_tk_gfx_unsub_wnd_,
        v3mf_tk_gfx_hk_, v3mf_tk_gfx_hk_, v3mf_tk_gfx_active_
    };
    return &s;
}

static inline int v3mf_tk_mo_acquire_(const V3MF_ArrowDesc *d, V3MF_ArrowHandle *h) {
    if (!d || d->struct_size < sizeof(*d) || !h) return V3MF_EARG;
    *h = (1ULL << 32);
    return V3MF_OK;
}
static inline int v3mf_tk_mo_update_(V3MF_ArrowHandle h, const V3MF_ArrowDesc *d) {
    return (h && d && d->struct_size >= sizeof(*d)) ? V3MF_OK : V3MF_EARG;
}
static inline int v3mf_tk_mo_release_(V3MF_ArrowHandle h) { return h ? V3MF_OK : V3MF_EARG; }
static inline int v3mf_tk_mo_submit_(const V3MF_ArrowViewBatch *b, V3MF_ArrowHandle *out) {
    if (!b || b->struct_size < sizeof(*b) || b->reserved) return V3MF_EARG;
    if (out) {
        for (uint32_t i = 0; i < b->count; ++i) out[i] = (1ULL << 32) | i;
    }
    return V3MF_OK;
}
static inline int v3mf_tk_mo_clear_(void) { return V3MF_OK; }
static inline int v3mf_tk_mo_reset_(uint64_t gen) { (void)gen; return V3MF_OK; }
static inline int v3mf_tk_mo_stats_(V3MF_MapOverlayStats *out) {
    if (!out || out->struct_size < sizeof(*out)) return V3MF_EARG;
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->capacity = V3MF_MAP_ARROW_POOL_CAPACITY;
    out->generation = 1u;
    return V3MF_OK;
}
static inline const V3MF_MapOverlay *v3mf_testkit_default_map_overlay(void) {
    static const V3MF_MapOverlay s = {
        (uint32_t)sizeof(V3MF_MapOverlay), V3MF_MAP_OVERLAY_VERSION,
        v3mf_tk_mo_acquire_, v3mf_tk_mo_update_, v3mf_tk_mo_release_,
        v3mf_tk_mo_submit_, v3mf_tk_mo_clear_, v3mf_tk_mo_clear_,
        v3mf_tk_mo_reset_, v3mf_tk_mo_stats_
    };
    return &s;
}

static inline int v3mf_tk_task_submit_(v3mf_task_fn fn, void *user, uint64_t *out_id) {
    if (!fn) return V3MF_EARG;
    fn(user);
    if (out_id) *out_id = 1u;
    return V3MF_OK;
}
static inline int v3mf_tk_task_wait_(uint64_t id, uint32_t timeout_ms) {
    (void)timeout_ms;
    return id ? V3MF_OK : V3MF_EARG;
}
static inline int v3mf_tk_task_cancel_(uint64_t id) { return id ? V3MF_EBUSY : V3MF_EARG; }
static inline uint32_t v3mf_tk_task_workers_(void) { return 0u; }
static inline const V3MF_Task *v3mf_testkit_default_task(void) {
    static const V3MF_Task s = {
        (uint32_t)sizeof(V3MF_Task), V3MF_TASK_VERSION,
        v3mf_tk_task_submit_, v3mf_tk_task_wait_, v3mf_tk_task_cancel_, v3mf_tk_task_workers_
    };
    return &s;
}

static inline int v3mf_tk_mem_query_(V3MF_MemoryStats *out) {
    if (!out || out->struct_size < sizeof(*out)) return V3MF_EARG;
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    return V3MF_OK;
}
static inline const V3MF_Memory *v3mf_testkit_default_memory(void) {
    static const V3MF_Memory s = {
        (uint32_t)sizeof(V3MF_Memory), V3MF_MEMORY_VERSION,
        v3mf_tk_mem_query_
    };
    return &s;
}

static inline int v3mf_testkit_provide_default_services(void) {
    int rc = v3mf_testkit_provide(V3MF_VFS_SERVICE, v3mf_testkit_default_vfs());
    if (rc != V3MF_OK && rc != V3MF_EEXIST) return rc;
    rc = v3mf_testkit_provide(V3MF_GUI_VARS_SERVICE, v3mf_testkit_default_gui_vars());
    if (rc != V3MF_OK && rc != V3MF_EEXIST) return rc;
    rc = v3mf_testkit_provide(V3MF_GFX_SERVICE, v3mf_testkit_default_gfx());
    if (rc != V3MF_OK && rc != V3MF_EEXIST) return rc;
    rc = v3mf_testkit_provide(V3MF_MAP_OVERLAY_SERVICE, v3mf_testkit_default_map_overlay());
    if (rc != V3MF_OK && rc != V3MF_EEXIST) return rc;
    rc = v3mf_testkit_provide(V3MF_TASK_SERVICE, v3mf_testkit_default_task());
    if (rc != V3MF_OK && rc != V3MF_EEXIST) return rc;
    rc = v3mf_testkit_provide(V3MF_MEMORY_SERVICE, v3mf_testkit_default_memory());
    if (rc != V3MF_OK && rc != V3MF_EEXIST) return rc;
    return V3MF_OK;
}

static inline int v3mf_tk_reg_svc_(const char *name, const void *table) {
    return v3mf_tk_builtin_(name) ? V3MF_EPERM : v3mf_testkit_provide(name, table);
}
static inline int v3mf_tk_unreg_svc_(const char *name) {
    return v3mf_tk_builtin_(name) ? V3MF_EPERM : v3mf_testkit_withdraw(name);
}

static inline void v3mf_testkit_close(void) {
    if (g_v3mf_tk_.mapped_image) {
        VirtualFree(g_v3mf_tk_.mapped_image, 0, MEM_RELEASE);
        g_v3mf_tk_.mapped_image = NULL;
    }
    memset(&g_v3mf_tk_, 0, sizeof(g_v3mf_tk_));
}

static inline const V3MF_API *v3mf_tk_init_(void) {
    g_v3mf_tk_.main_tid = (uint32_t)GetCurrentThreadId();
    V3MF_API *a = &g_v3mf_tk_.api;
    a->api_version         = V3MF_API_VERSION;
    a->struct_size         = (uint32_t)sizeof(V3MF_API);
    a->loader_version      = v3mf_tk_loader_ver_;
    a->load_mode           = v3mf_tk_load_mode_;
    a->image_base          = v3mf_tk_base_;
    a->image_size          = v3mf_tk_size_;
    a->game_version        = v3mf_tk_game_ver_;
    a->game_build_id       = v3mf_tk_build_id_;
    a->build_matches       = v3mf_tk_build_matches_;
    a->main_thread_id      = v3mf_tk_main_tid_;
    a->game_dir_utf8       = v3mf_tk_dir_;
    a->framework_dir_utf8  = v3mf_tk_dir_;
    a->user_dir_utf8       = v3mf_tk_dir_;
    a->plugin_dir_utf8     = v3mf_tk_dir_;
    a->game_dir_w          = v3mf_tk_wdir_;
    a->framework_dir_w     = v3mf_tk_wdir_;
    a->log                 = v3mf_tk_log_;
    a->log_level           = v3mf_tk_log_level_;
    a->print               = v3mf_tk_print_;
    a->register_command    = v3mf_tk_reg_cmd_;
    a->unregister_command  = v3mf_tk_unreg_cmd_;
    a->enum_commands       = v3mf_tk_enum_cmd_;
    a->exec_command        = v3mf_tk_exec_cmd_;
    a->exec_capture        = v3mf_tk_exec_cap_;
    a->pattern_scan        = v3mf_tk_pattern_scan_;
    a->find_string         = v3mf_tk_find_string_;
    a->find_xref           = v3mf_tk_find_xref_;
    a->function_start      = v3mf_tk_function_start_;
    a->hook_safe           = v3mf_tk_hook_safe_;
    a->hook_raw            = v3mf_tk_hook_raw_;
    a->unhook              = v3mf_tk_unhook_;
    a->patch_bytes         = v3mf_tk_patch_;
    a->on_frame            = v3mf_tk_on_frame_;
    a->off_frame           = v3mf_tk_off_frame_;
    a->run_on_main         = v3mf_tk_run_main_;
    a->on_event            = v3mf_tk_on_ev_;
    a->off_event           = v3mf_tk_off_ev_;
    a->emit_event          = v3mf_tk_emit_ev_;
    a->register_service    = v3mf_tk_reg_svc_;
    a->unregister_service  = v3mf_tk_unreg_svc_;
    a->get_service         = v3mf_tk_get_svc_;
    a->exe_sha256          = v3mf_tk_exe_sha256_;
    a->exe_size            = v3mf_tk_exe_size_;
    a->is_early_init_phase = v3mf_tk_early_;
    a->get_service_from    = v3mf_tk_get_svc_from_;
    return a;
}

/* No game files required. Identity strings are deliberately synthetic. */
static inline const V3MF_API *v3mf_testkit_open_mock(int quiet) {
    v3mf_testkit_close();
    g_v3mf_tk_.quiet = quiet;
    snprintf(g_v3mf_tk_.game_version, sizeof(g_v3mf_tk_.game_version), "%s", "offline");
    snprintf(g_v3mf_tk_.build_id, sizeof(g_v3mf_tk_.build_id), "%s", "offline");
    snprintf(g_v3mf_tk_.game_dir, sizeof(g_v3mf_tk_.game_dir), "%s", "./");
    return v3mf_tk_init_();
}

/*
 * Map a PE64 executable file (such as `victoria3.exe`) read-only into section-aligned virtual memory
 * and return a ready-to-use `const V3MF_API *` for offline verification. Returns NULL on error.
 */
static inline const V3MF_API *v3mf_testkit_open_exe(const char *exe_path_utf8, int quiet) {
    v3mf_testkit_close();
    if (!exe_path_utf8 || exe_path_utf8[0] == '\0') return NULL;

    wchar_t wpath[2048];
    if (MultiByteToWideChar(CP_UTF8, 0, exe_path_utf8, -1, wpath, 2048) <= 0) return NULL;

    HANDLE hf = CreateFileW(wpath, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hf == INVALID_HANDLE_VALUE) return NULL;

    LARGE_INTEGER fsz_li;
    if (!GetFileSizeEx(hf, &fsz_li) || fsz_li.QuadPart < 0x1000 || fsz_li.QuadPart > (512LL * 1024 * 1024)) {
        CloseHandle(hf);
        return NULL;
    }
    size_t fsz = (size_t)fsz_li.QuadPart;
    uint8_t *raw = (uint8_t *)malloc(fsz);
    if (!raw) {
        CloseHandle(hf);
        return NULL;
    }
    DWORD got = 0;
    size_t total_read = 0;
    while (total_read < fsz) {
        DWORD chunk = (fsz - total_read > 0x1000000u) ? 0x1000000u : (DWORD)(fsz - total_read);
        if (!ReadFile(hf, raw + total_read, chunk, &got, NULL) || got == 0) break;
        total_read += got;
    }
    CloseHandle(hf);
    if (total_read != fsz) {
        free(raw);
        return NULL;
    }

    const IMAGE_DOS_HEADER *dos = (const IMAGE_DOS_HEADER *)raw;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew < 0x40 || (size_t)dos->e_lfanew + sizeof(IMAGE_NT_HEADERS64) > fsz) {
        free(raw);
        return NULL;
    }
    const IMAGE_NT_HEADERS64 *nt = (const IMAGE_NT_HEADERS64 *)(raw + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) {
        free(raw);
        return NULL;
    }

    size_t img_sz = nt->OptionalHeader.SizeOfImage;
    size_t hdr_sz = nt->OptionalHeader.SizeOfHeaders;
    DWORD time_date_stamp = nt->FileHeader.TimeDateStamp;
    if (img_sz < 0x1000 || hdr_sz > fsz || hdr_sz > img_sz) {
        free(raw);
        return NULL;
    }

    uint8_t *mapped = (uint8_t *)VirtualAlloc(NULL, img_sz, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!mapped) {
        free(raw);
        return NULL;
    }
    memcpy(mapped, raw, hdr_sz);

    size_t sec_off = (size_t)dos->e_lfanew + offsetof(IMAGE_NT_HEADERS64, OptionalHeader) + nt->FileHeader.SizeOfOptionalHeader;
    size_t num_sec = nt->FileHeader.NumberOfSections;
    if (sec_off + num_sec * sizeof(IMAGE_SECTION_HEADER) <= fsz) {
        const IMAGE_SECTION_HEADER *secs = (const IMAGE_SECTION_HEADER *)(raw + sec_off);
        for (size_t i = 0; i < num_sec; ++i) {
            size_t va = secs[i].VirtualAddress;
            size_t roff = secs[i].PointerToRawData;
            size_t rsz = secs[i].SizeOfRawData;
            if (rsz == 0 || roff >= fsz || va >= img_sz) continue;
            if (roff + rsz > fsz) rsz = fsz - roff;
            if (va + rsz > img_sz) rsz = img_sz - va;
            memcpy(mapped + va, raw + roff, rsz);
        }
    }
    free(raw);

    DWORD old_prot = 0;
    if (!VirtualProtect(mapped, img_sz, PAGE_READONLY, &old_prot)) {
        VirtualFree(mapped, 0, MEM_RELEASE);
        return NULL;
    }

    g_v3mf_tk_.mapped_image = mapped;
    g_v3mf_tk_.image_size = img_sz;
    g_v3mf_tk_.exe_size = fsz;
    g_v3mf_tk_.quiet = quiet;
    snprintf(g_v3mf_tk_.build_id, sizeof(g_v3mf_tk_.build_id), "%08lx-%llx",
             (unsigned long)time_date_stamp, (unsigned long long)img_sz);
    snprintf(g_v3mf_tk_.game_version, sizeof(g_v3mf_tk_.game_version), "unknown");
    snprintf(g_v3mf_tk_.game_dir, sizeof(g_v3mf_tk_.game_dir), "%s", exe_path_utf8);
    char *last_sep = strrchr(g_v3mf_tk_.game_dir, '\\');
    if (!last_sep) last_sep = strrchr(g_v3mf_tk_.game_dir, '/');
    if (last_sep) {
        last_sep[1] = '\0';
        char branch_path[1152];
        snprintf(branch_path, sizeof(branch_path), "%s..\\caligula_branch.txt", g_v3mf_tk_.game_dir);
        HANDLE bf = MultiByteToWideChar(CP_UTF8, 0, branch_path, -1, wpath, 2048)
            ? CreateFileW(wpath, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL)
            : INVALID_HANDLE_VALUE;
        if (bf != INVALID_HANDLE_VALUE) {
            DWORD bn = 0;
            BOOL rok = ReadFile(bf, g_v3mf_tk_.game_version, (DWORD)(sizeof(g_v3mf_tk_.game_version) - 1), &bn, NULL);
            CloseHandle(bf);
            if (!rok) bn = 0;
            g_v3mf_tk_.game_version[bn] = '\0';
            while (bn > 0 && (g_v3mf_tk_.game_version[bn - 1] == '\r' ||
                              g_v3mf_tk_.game_version[bn - 1] == '\n' ||
                              g_v3mf_tk_.game_version[bn - 1] == ' ')) {
                g_v3mf_tk_.game_version[--bn] = '\0';
            }
        }
    }

    return v3mf_tk_init_();
}

/* Use a wide environment variable even when the process ANSI code page is
 * different from the language used by the game's installation path. */
static inline const V3MF_API *v3mf_testkit_open_env(int quiet) {
    wchar_t wide[2048];
    char path[8192];
    DWORD length = GetEnvironmentVariableW(L"V3MF_TEST_EXE", wide, 2048);
    if (!length) return v3mf_testkit_open_mock(quiet);
    if (length >= 2048 || !WideCharToMultiByte(CP_UTF8, 0, wide, -1, path, sizeof(path), NULL, NULL))
        return NULL;
    return v3mf_testkit_open_exe(path, quiet);
}

#ifdef __cplusplus
}
#endif

#endif /* V3MF_TESTKIT_H */
