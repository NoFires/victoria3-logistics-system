/*
 * V3ModFramework SDK - Fail-Closed Engine Code Anchor Resolver
 *
 * SPDX-License-Identifier: MIT
 *
 * Resolves engine functions and patch points without hardcoded RVAs by combining:
 *   1. Exact string lookup in .rdata / .data -> RIP-relative XREF enumeration in .text
 *   2. PE .pdata unwind table lookup to find the exact enclosing function start
 *   3. Function prologue / body IDA byte-pattern verification & uniqueness assertion
 *
 * Any mismatch, missing string, zero matches, or ambiguous multiple matches fails closed:
 * `resolved` stays NULL and a clear diagnostic reason is logged.
 */
#ifndef V3MF_ANCHOR_H
#define V3MF_ANCHOR_H

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "../include/v3mf.h"

#ifdef __cplusplus
extern "C" {
#endif

#define V3MF_XREF_ALL_SAME_FN (-1) /* Every XREF to `anchor_string` must belong to the same function */
#define V3MF_XREF_BY_PROLOGUE (-2) /* Exactly one XREF's enclosing function must match `ida_pattern` */
#define V3MF_ANCHOR_MAX_BYTES 256
#define V3MF_ANCHOR_MAX_XREFS 64

typedef struct V3mfPeSection {
    const uint8_t *base;
    size_t         size;
} V3mfPeSection;

typedef struct V3mfCompiledPattern {
    uint8_t bytes[V3MF_ANCHOR_MAX_BYTES];
    uint8_t mask[V3MF_ANCHOR_MAX_BYTES];
    size_t  len;
} V3mfCompiledPattern;

typedef struct V3mfAnchor {
    const char *name;          /* Human-readable anchor label for logs */
    const char *anchor_string; /* Exact NUL-terminated string in .rdata/.data, or NULL for pure pattern mode */
    const char *ida_pattern;   /* IDA byte pattern: prologue check (with string) or unique .text pattern (without string) */
    int         xref_mode;     /* V3MF_XREF_ALL_SAME_FN, V3MF_XREF_BY_PROLOGUE, or >= 0 specific XREF index */
    int         disp_offset;   /* Signed byte offset added to resolved function/pattern start */
    int       (*verify_fn)(const V3MF_API *api, void *candidate, void *user); /* Optional custom validator (0 = ok) */
    void       *verify_user;

    /* Outputs populated by v3mf_anchor_resolve */
    void       *resolved;
    char        error[160];
} V3mfAnchor;

static inline int v3mf_find_pe_section(uintptr_t image_base, size_t image_size, const char *sec_name, V3mfPeSection *out_sec) {
    if (!out_sec || !sec_name || image_base == 0 || image_size < 0x400) return 0;
    const uint8_t *img = (const uint8_t *)image_base;
    const IMAGE_DOS_HEADER *dos = (const IMAGE_DOS_HEADER *)img;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew < 0x40 || (size_t)dos->e_lfanew + sizeof(IMAGE_NT_HEADERS64) > image_size) {
        return 0;
    }
    const IMAGE_NT_HEADERS64 *nt = (const IMAGE_NT_HEADERS64 *)(img + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) {
        return 0;
    }
    size_t sec_table_off = (size_t)dos->e_lfanew + offsetof(IMAGE_NT_HEADERS64, OptionalHeader) + nt->FileHeader.SizeOfOptionalHeader;
    size_t num_sec = nt->FileHeader.NumberOfSections;
    if (sec_table_off + num_sec * sizeof(IMAGE_SECTION_HEADER) > image_size) {
        return 0;
    }
    const IMAGE_SECTION_HEADER *secs = (const IMAGE_SECTION_HEADER *)(img + sec_table_off);
    size_t want_len = strlen(sec_name);
    if (want_len > 8) return 0;

    for (size_t i = 0; i < num_sec; ++i) {
        char name_buf[9];
        memcpy(name_buf, secs[i].Name, 8);
        name_buf[8] = '\0';
        if (strcmp(name_buf, sec_name) == 0) {
            size_t va = secs[i].VirtualAddress;
            size_t vsz = secs[i].Misc.VirtualSize ? secs[i].Misc.VirtualSize : secs[i].SizeOfRawData;
            if (va >= image_size) return 0;
            if (va + vsz > image_size) vsz = image_size - va;
            out_sec->base = img + va;
            out_sec->size = vsz;
            return 1;
        }
    }
    return 0;
}

static inline int v3mf_hex_nibble_(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static inline int v3mf_compile_pattern(const char *pattern, V3mfCompiledPattern *out_pat) {
    if (!pattern || !out_pat) return 0;
    out_pat->len = 0;
    const char *p = pattern;
    while (*p) {
        while (*p == ' ' || *p == '\t') ++p;
        if (*p == '\0') break;
        if (out_pat->len >= V3MF_ANCHOR_MAX_BYTES) return 0;

        if (p[0] == '?') {
            ++p;
            if (*p == '?') ++p;
            if (*p != '\0' && *p != ' ' && *p != '\t') return 0;
            out_pat->bytes[out_pat->len] = 0;
            out_pat->mask[out_pat->len] = 0;
            out_pat->len++;
        } else {
            int hi = v3mf_hex_nibble_(p[0]);
            int lo = (p[0] != '\0') ? v3mf_hex_nibble_(p[1]) : -1;
            if (hi < 0 || lo < 0) return 0;
            p += 2;
            if (*p != '\0' && *p != ' ' && *p != '\t') return 0;
            out_pat->bytes[out_pat->len] = (uint8_t)((hi << 4) | lo);
            out_pat->mask[out_pat->len] = 0xFFu;
            out_pat->len++;
        }
    }
    return out_pat->len > 0;
}

static inline int v3mf_pattern_matches_at(const V3mfCompiledPattern *pat, const uint8_t *ptr, size_t avail) {
    if (!pat || !ptr || pat->len == 0 || avail < pat->len) return 0;
    for (size_t i = 0; i < pat->len; ++i) {
        if (pat->mask[i] && ptr[i] != pat->bytes[i]) return 0;
    }
    return 1;
}

/* Counts all matches in `sec` (stops counting at 2 if only uniqueness matters) and stores the first hit */
static inline int v3mf_scan_unique_section(const V3mfPeSection *sec, const V3mfCompiledPattern *pat, const uint8_t **out_first) {
    if (!sec || !pat || pat->len == 0 || sec->size < pat->len) return 0;
    int hits = 0;
    size_t limit = sec->size - pat->len;
    uint8_t first_b = pat->bytes[0];
    uint8_t first_m = pat->mask[0];
    for (size_t i = 0; i <= limit; ++i) {
        if (first_m && sec->base[i] != first_b) continue;
        int ok = 1;
        for (size_t k = 1; k < pat->len; ++k) {
            if (pat->mask[k] && sec->base[i + k] != pat->bytes[k]) {
                ok = 0;
                break;
            }
        }
        if (ok) {
            if (hits == 0 && out_first) *out_first = sec->base + i;
            ++hits;
            if (hits > 64) break;
        }
    }
    return hits;
}

static inline int v3mf_anchor_resolve(const V3MF_API *api, V3mfAnchor *a) {
    if (!a) return V3MF_EARG;
    a->resolved = NULL;
    a->error[0] = '\0';
    if (!api || !V3MF_HAS(api, image_base) || !V3MF_HAS(api, image_size) ||
        !V3MF_HAS(api, find_string) || !V3MF_HAS(api, find_xref) || !V3MF_HAS(api, function_start)) {
        snprintf(a->error, sizeof(a->error), "missing required V3MF_API scanner fields");
        return V3MF_EFAIL;
    }

    uintptr_t base = api->image_base();
    size_t img_size = api->image_size();
    V3mfPeSection text_sec;
    if (!v3mf_find_pe_section(base, img_size, ".text", &text_sec)) {
        snprintf(a->error, sizeof(a->error), ".text section not found in target image");
        return V3MF_EFAIL;
    }

    V3mfCompiledPattern pat;
    int has_pat = 0;
    if (a->ida_pattern && a->ida_pattern[0] != '\0') {
        if (!v3mf_compile_pattern(a->ida_pattern, &pat)) {
            snprintf(a->error, sizeof(a->error), "invalid IDA byte pattern syntax");
            return V3MF_EFAIL;
        }
        has_pat = 1;
    }

    const uint8_t *candidate = NULL;
    if (!a->anchor_string) {
        if (!has_pat) {
            snprintf(a->error, sizeof(a->error), "neither anchor_string nor ida_pattern provided");
            return V3MF_EFAIL;
        }
        const uint8_t *hit = NULL;
        int count = v3mf_scan_unique_section(&text_sec, &pat, &hit);
        if (count != 1 || !hit) {
            snprintf(a->error, sizeof(a->error), "pattern matched %d time(s) in .text (expected exactly 1)", count);
            return V3MF_EFAIL;
        }
        candidate = hit + a->disp_offset;
    } else {
        void *str_addr = api->find_string(a->anchor_string);
        if (!str_addr) {
            snprintf(a->error, sizeof(a->error), "string \"%.72s\" not found in .rdata/.data", a->anchor_string);
            return V3MF_EFAIL;
        }

        void *xrefs[V3MF_ANCHOR_MAX_XREFS];
        int n_xrefs = 0;
        for (int idx = 0; idx < V3MF_ANCHOR_MAX_XREFS; ++idx) {
            void *xr = api->find_xref(str_addr, idx);
            if (!xr) break;
            xrefs[n_xrefs++] = xr;
        }
        if (n_xrefs == 0) {
            snprintf(a->error, sizeof(a->error), "string found but has 0 RIP-relative code xrefs");
            return V3MF_EFAIL;
        }

        void *chosen_fn = NULL;
        if (a->xref_mode >= 0) {
            if (a->xref_mode >= n_xrefs) {
                snprintf(a->error, sizeof(a->error), "requested xref #%d but only %d found", a->xref_mode, n_xrefs);
                return V3MF_EFAIL;
            }
            chosen_fn = api->function_start(xrefs[a->xref_mode]);
            if (!chosen_fn) {
                snprintf(a->error, sizeof(a->error), "xref #%d has no .pdata function entry", a->xref_mode);
                return V3MF_EFAIL;
            }
        } else if (a->xref_mode == V3MF_XREF_ALL_SAME_FN) {
            for (int i = 0; i < n_xrefs; ++i) {
                void *fn = api->function_start(xrefs[i]);
                if (!fn) {
                    snprintf(a->error, sizeof(a->error), "xref #%d has no .pdata function entry", i);
                    return V3MF_EFAIL;
                }
                if (chosen_fn && chosen_fn != fn) {
                    snprintf(a->error, sizeof(a->error), "ambiguous: %d xrefs span multiple functions", n_xrefs);
                    return V3MF_EFAIL;
                }
                chosen_fn = fn;
            }
        } else if (a->xref_mode == V3MF_XREF_BY_PROLOGUE) {
            if (!has_pat) {
                snprintf(a->error, sizeof(a->error), "V3MF_XREF_BY_PROLOGUE requires ida_pattern");
                return V3MF_EFAIL;
            }
            void *distinct[V3MF_ANCHOR_MAX_XREFS];
            int n_distinct = 0;
            for (int i = 0; i < n_xrefs; ++i) {
                void *fn = api->function_start(xrefs[i]);
                if (!fn) continue;
                uintptr_t fn_u = (uintptr_t)fn;
                if (fn_u < (uintptr_t)text_sec.base || fn_u >= (uintptr_t)(text_sec.base + text_sec.size)) continue;
                size_t rem = (size_t)((uintptr_t)(text_sec.base + text_sec.size) - fn_u);
                if (!v3mf_pattern_matches_at(&pat, (const uint8_t *)fn, rem)) continue;
                int seen = 0;
                for (int k = 0; k < n_distinct; ++k) {
                    if (distinct[k] == fn) { seen = 1; break; }
                }
                if (!seen) distinct[n_distinct++] = fn;
            }
            if (n_distinct != 1) {
                snprintf(a->error, sizeof(a->error), "prologue shape matched %d distinct xref function(s) (expected 1)", n_distinct);
                return V3MF_EFAIL;
            }
            chosen_fn = distinct[0];
        } else {
            snprintf(a->error, sizeof(a->error), "unknown xref_mode %d", a->xref_mode);
            return V3MF_EFAIL;
        }

        if (has_pat) {
            uintptr_t fn_u = (uintptr_t)chosen_fn;
            if (fn_u < (uintptr_t)text_sec.base || fn_u >= (uintptr_t)(text_sec.base + text_sec.size)) {
                snprintf(a->error, sizeof(a->error), "resolved function lies outside .text");
                return V3MF_EFAIL;
            }
            size_t rem = (size_t)((uintptr_t)(text_sec.base + text_sec.size) - fn_u);
            if (!v3mf_pattern_matches_at(&pat, (const uint8_t *)chosen_fn, rem)) {
                snprintf(a->error, sizeof(a->error), "function prologue does not match expected pattern (game updated?)");
                return V3MF_EFAIL;
            }
        }
        candidate = (const uint8_t *)chosen_fn + a->disp_offset;
    }

    if ((uintptr_t)candidate < base || (uintptr_t)candidate >= base + img_size) {
        snprintf(a->error, sizeof(a->error), "candidate offset falls outside module image");
        return V3MF_EFAIL;
    }

    if (a->verify_fn) {
        int vrc = a->verify_fn(api, (void *)candidate, a->verify_user);
        if (vrc != 0) {
            snprintf(a->error, sizeof(a->error), "custom verify_fn rejected candidate (rc=%d)", vrc);
            return V3MF_EFAIL;
        }
    }

    a->resolved = (void *)candidate;
    return V3MF_OK;
}

/* Resolves an array of anchors and logs every result. Returns 0 when ALL succeed, or failure count > 0. */
static inline int v3mf_anchor_resolve_all(const V3MF_API *api, const char *tag, V3mfAnchor *anchors, size_t count) {
    if (!api || !anchors) return (count > 0) ? (int)count : 1;
    int failed = 0;
    const char *log_tag = tag ? tag : "anchor";
    for (size_t i = 0; i < count; ++i) {
        if (v3mf_anchor_resolve(api, &anchors[i]) == V3MF_OK) {
            unsigned long long rva = (unsigned long long)((uintptr_t)anchors[i].resolved - api->image_base());
            if (V3MF_HAS(api, log)) {
                api->log(V3MF_LOG_INFO, log_tag, "anchor '%s' -> exe+0x%llx OK",
                         anchors[i].name ? anchors[i].name : "?", rva);
            }
        } else {
            ++failed;
            if (V3MF_HAS(api, log)) {
                api->log(V3MF_LOG_WARN, log_tag, "anchor '%s' FAILED: %s",
                         anchors[i].name ? anchors[i].name : "?", anchors[i].error);
            }
        }
    }
    return failed;
}

#ifdef __cplusplus
}
#endif

#endif /* V3MF_ANCHOR_H */
