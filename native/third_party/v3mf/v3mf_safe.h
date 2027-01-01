/*
 * V3ModFramework SDK - Memory-Safe String, Path, and Fault-Proof Memory Helpers
 *
 * SPDX-License-Identifier: MIT
 *
 * Header-only C11 / C++20 helpers that prevent buffer overflows, path traversal,
 * and access violations when reading live Victoria 3 engine memory.
 */
#ifndef V3MF_SAFE_H
#define V3MF_SAFE_H

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "../include/v3mf.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ---- Bounded string builder (always NUL-terminated, tracks truncation) ---- */
typedef struct V3mfStr {
    char  *buf;
    size_t cap;
    size_t len;
    int    truncated;
} V3mfStr;

static inline void v3mf_str_init(V3mfStr *s, char *buffer, size_t capacity) {
    if (!s) return;
    s->buf = buffer;
    s->cap = capacity;
    s->len = 0;
    s->truncated = 0;
    if (buffer && capacity > 0) {
        buffer[0] = '\0';
    } else if (s) {
        s->truncated = 1;
    }
}

static inline int v3mf_str_append(V3mfStr *s, const char *text) {
    if (!s || !s->buf || s->cap == 0) return V3MF_EARG;
    if (!text) return V3MF_OK;
    size_t avail = (s->len < s->cap) ? (s->cap - 1 - s->len) : 0;
    size_t n = strlen(text);
    if (n > avail) {
        if (avail > 0) {
            memcpy(s->buf + s->len, text, avail);
            s->len += avail;
            s->buf[s->len] = '\0';
        }
        s->truncated = 1;
        return V3MF_EQUOTA;
    }
    if (n > 0) {
        memcpy(s->buf + s->len, text, n);
        s->len += n;
        s->buf[s->len] = '\0';
    }
    return s->truncated ? V3MF_EQUOTA : V3MF_OK;
}

static inline V3MF_PRINTF(2, 3) int v3mf_str_appendf(V3mfStr *s, const char *fmt, ...) {
    if (!s || !s->buf || s->cap == 0 || !fmt) return V3MF_EARG;
    size_t avail = (s->len < s->cap) ? (s->cap - s->len) : 0;
    if (avail <= 1) {
        s->truncated = 1;
        return V3MF_EQUOTA;
    }
    va_list ap;
    va_start(ap, fmt);
    int written = vsnprintf(s->buf + s->len, avail, fmt, ap);
    va_end(ap);
    if (written < 0) {
        s->buf[s->len] = '\0';
        s->truncated = 1;
        return V3MF_EFAIL;
    }
    if ((size_t)written >= avail) {
        s->len = s->cap - 1;
        s->buf[s->len] = '\0';
        s->truncated = 1;
        return V3MF_EQUOTA;
    }
    s->len += (size_t)written;
    return s->truncated ? V3MF_EQUOTA : V3MF_OK;
}

static inline const char *v3mf_str_cstr(const V3mfStr *s) {
    return (s && s->buf && s->cap > 0) ? s->buf : "";
}

/* Strip control characters (newlines/tabs/CR -> space) before logging untrusted text */
static inline void v3mf_sanitize_line(char *dst, size_t dst_cap, const char *src) {
    if (!dst || dst_cap == 0) return;
    if (!src) {
        dst[0] = '\0';
        return;
    }
    size_t i = 0;
    for (; src[i] != '\0' && i + 1 < dst_cap; ++i) {
        unsigned char c = (unsigned char)src[i];
        dst[i] = (c < 0x20u || c == 0x7Fu) ? ' ' : (char)c;
    }
    dst[i] = '\0';
}

/* ---- Relative path traversal guard (rejects absolute paths, drive letters, "..", NUL/control) ---- */
static inline int v3mf_path_is_safe_rel(const char *rel_path) {
    if (!rel_path || rel_path[0] == '\0') return 0;
    if (rel_path[0] == '/' || rel_path[0] == '\\') return 0;
    for (size_t i = 0; rel_path[i] != '\0'; ++i) {
        unsigned char c = (unsigned char)rel_path[i];
        if (c < 0x20u || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|') {
            return 0;
        }
    }
    /* Reject "." or ".." path segments */
    const char *seg = rel_path;
    while (*seg) {
        while (*seg == '/' || *seg == '\\') ++seg;
        if (*seg == '\0') break;
        const char *end = seg;
        while (*end != '\0' && *end != '/' && *end != '\\') ++end;
        size_t len = (size_t)(end - seg);
        if ((len == 1 && seg[0] == '.') || (len == 2 && seg[0] == '.' && seg[1] == '.')) {
            return 0;
        }
        seg = end;
    }
    return 1;
}

/* ---- Checked multiplication to prevent integer overflow in allocations ---- */
static inline int v3mf_mul_size_ok(size_t a, size_t b, size_t *out) {
    if (!out) return 0;
    if (a != 0 && b > ((size_t)-1) / a) {
        *out = 0;
        return 0;
    }
    *out = a * b;
    return 1;
}

/*
 * Fault-proof memory reader for inspecting engine structs/pointers without crashing.
 * Verifies page commitment and read permissions across page boundaries via VirtualQuery
 * and ReadProcessMemory on GetCurrentProcess(). Returns 0 (V3MF_OK) on success, V3MF_EFAIL on bad address.
 */
static inline int v3mf_safe_mem_read(const void *src_addr, void *dst_buf, size_t byte_count) {
    if (!dst_buf) return V3MF_EARG;
    if (byte_count == 0) return V3MF_OK;
    if (!src_addr || (uintptr_t)src_addr < 0x10000u) return V3MF_EFAIL;
    if ((uintptr_t)src_addr > ((uintptr_t)-1) - byte_count) return V3MF_EFAIL;

    uintptr_t cur = (uintptr_t)src_addr;
    uintptr_t end = cur + byte_count;
    while (cur < end) {
        MEMORY_BASIC_INFORMATION mbi;
        memset(&mbi, 0, sizeof(mbi));
        if (VirtualQuery((LPCVOID)cur, &mbi, sizeof(mbi)) == 0) {
            return V3MF_EFAIL;
        }
        if (mbi.State != MEM_COMMIT) {
            return V3MF_EFAIL;
        }
        DWORD prot = mbi.Protect;
        if ((prot & (PAGE_GUARD | PAGE_NOACCESS)) != 0) {
            return V3MF_EFAIL;
        }
        DWORD base_prot = prot & 0xFFu;
        if (base_prot != PAGE_READONLY && base_prot != PAGE_READWRITE &&
            base_prot != PAGE_WRITECOPY && base_prot != PAGE_EXECUTE_READ &&
            base_prot != PAGE_EXECUTE_READWRITE && base_prot != PAGE_EXECUTE_WRITECOPY) {
            return V3MF_EFAIL;
        }
        uintptr_t region_end = (uintptr_t)mbi.BaseAddress + mbi.RegionSize;
        if (region_end <= cur) return V3MF_EFAIL;
        cur = region_end;
    }

    SIZE_T got = 0;
    if (!ReadProcessMemory(GetCurrentProcess(), src_addr, dst_buf, byte_count, &got) || got != byte_count) {
        return V3MF_EFAIL;
    }
    return V3MF_OK;
}

#ifdef __cplusplus
}
#endif

#endif /* V3MF_SAFE_H */
