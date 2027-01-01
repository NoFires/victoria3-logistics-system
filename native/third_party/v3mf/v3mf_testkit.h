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

#ifdef __cplusplus
extern "C" {
#endif

typedef struct V3mfTestkitState_ {
    uint8_t *mapped_image;
    size_t   image_size;
    char     game_version[128];
    char     build_id[64];
    char     game_dir[1024];
    int      hooks_installed;
    int      commands_registered;
    int      events_subscribed;
    int      frames_registered;
    int      services_registered;
    int      quiet;
    V3MF_API api;
} V3mfTestkitState_;

static V3mfTestkitState_ g_v3mf_tk_;

static inline const char *v3mf_tk_loader_ver_(void) { return V3MF_LOADER_SEMVER; }
static inline int v3mf_tk_load_mode_(void) { return V3MF_MODE_OFFLINE_TESTKIT; }
static inline uintptr_t v3mf_tk_base_(void) { return (uintptr_t)g_v3mf_tk_.mapped_image; }
static inline size_t v3mf_tk_size_(void) { return g_v3mf_tk_.image_size; }
static inline const char *v3mf_tk_game_ver_(void) { return g_v3mf_tk_.game_version; }
static inline const char *v3mf_tk_build_id_(void) { return g_v3mf_tk_.build_id; }
static inline uint32_t v3mf_tk_main_tid_(void) { return (uint32_t)GetCurrentThreadId(); }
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
    if (g_v3mf_tk_.quiet) return 0;
    va_list ap;
    va_start(ap, fmt);
    int n = vfprintf(stdout, fmt, ap);
    fprintf(stdout, "\n");
    va_end(ap);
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
static inline int v3mf_tk_on_frame_(v3mf_frame_fn f, void *u) { (void)u; if (!f) return V3MF_EARG; g_v3mf_tk_.frames_registered++; return V3MF_OK; }
static inline int v3mf_tk_off_frame_(v3mf_frame_fn f, void *u) { (void)u; return f ? V3MF_OK : V3MF_EARG; }
static inline int v3mf_tk_run_main_(v3mf_frame_fn f, void *u) { (void)u; return f ? V3MF_OK : V3MF_EARG; }
static inline int v3mf_tk_reg_cmd_(const char *n, const char *h, v3mf_command_fn f, void *u) {
    (void)h; (void)u;
    if (!n || !f) return V3MF_EARG;
    g_v3mf_tk_.commands_registered++;
    return V3MF_OK;
}
static inline int v3mf_tk_unreg_cmd_(const char *n) { return n ? V3MF_OK : V3MF_EARG; }
static inline int v3mf_tk_enum_cmd_(v3mf_enum_cmd_fn f, void *u) { (void)u; return f ? 0 : V3MF_EARG; }
static inline int v3mf_tk_exec_cmd_(const char *l) { return l ? V3MF_OK : V3MF_EARG; }
static inline int v3mf_tk_exec_cap_(const char *l, v3mf_capture_fn s, void *u) { (void)s; (void)u; return l ? V3MF_OK : V3MF_EARG; }
static inline int v3mf_tk_on_ev_(const char *n, v3mf_event_fn f, void *u) { (void)u; if (!n || !f) return V3MF_EARG; g_v3mf_tk_.events_subscribed++; return V3MF_OK; }
static inline int v3mf_tk_off_ev_(const char *n, v3mf_event_fn f, void *u) { (void)u; return (n && f) ? V3MF_OK : V3MF_EARG; }
static inline int v3mf_tk_emit_ev_(const char *n, void *d) { (void)d; return n ? 0 : V3MF_EARG; }
static inline int v3mf_tk_reg_svc_(const char *n, const void *t) { if (!n || !t) return V3MF_EARG; g_v3mf_tk_.services_registered++; return V3MF_OK; }
static inline int v3mf_tk_unreg_svc_(const char *n) { return n ? V3MF_OK : V3MF_EARG; }
static inline const void *v3mf_tk_get_svc_(const char *n) { (void)n; return NULL; }

static inline void v3mf_testkit_close(void) {
    if (g_v3mf_tk_.mapped_image) {
        VirtualFree(g_v3mf_tk_.mapped_image, 0, MEM_RELEASE);
        g_v3mf_tk_.mapped_image = NULL;
    }
    memset(&g_v3mf_tk_, 0, sizeof(g_v3mf_tk_));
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
    VirtualProtect(mapped, img_sz, PAGE_READONLY, &old_prot);

    g_v3mf_tk_.mapped_image = mapped;
    g_v3mf_tk_.image_size = img_sz;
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
        FILE *bf = fopen(branch_path, "rb");
        if (bf) {
            size_t bn = fread(g_v3mf_tk_.game_version, 1, sizeof(g_v3mf_tk_.game_version) - 1, bf);
            fclose(bf);
            g_v3mf_tk_.game_version[bn] = '\0';
            while (bn > 0 && (g_v3mf_tk_.game_version[bn - 1] == '\r' ||
                              g_v3mf_tk_.game_version[bn - 1] == '\n' ||
                              g_v3mf_tk_.game_version[bn - 1] == ' ')) {
                g_v3mf_tk_.game_version[--bn] = '\0';
            }
        }
    }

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
    return a;
}

#ifdef __cplusplus
}
#endif

#endif /* V3MF_TESTKIT_H */
