/*
 * V3ModFramework SDK - Zero-Allocation Bounded INI Parser
 *
 * SPDX-License-Identifier: MIT
 *
 * Supports UTF-8 BOM, [section] headers, '#' and ';' comments, quoted or raw values,
 * case-insensitive section/key matching, and typed integer/boolean lookups.
 */
#ifndef V3MF_INI_H
#define V3MF_INI_H

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

static inline int v3mf_ascii_tolower(int c) {
    return (c >= 'A' && c <= 'Z') ? (c + ('a' - 'A')) : c;
}

static inline int v3mf_ascii_ieq_n(const char *a, size_t alen, const char *b, size_t blen) {
    if (alen != blen) return 0;
    for (size_t i = 0; i < alen; ++i) {
        if (v3mf_ascii_tolower((unsigned char)a[i]) != v3mf_ascii_tolower((unsigned char)b[i])) {
            return 0;
        }
    }
    return 1;
}

static inline int v3mf_ascii_ieq(const char *a, const char *b) {
    if (!a || !b) return a == b;
    return v3mf_ascii_ieq_n(a, strlen(a), b, strlen(b));
}

typedef void (*v3mf_ini_visit_fn)(const char *section, const char *key, const char *value, void *user);

/*
 * Parse an in-memory INI text buffer and invoke `cb(section, key, value, user)` for every entry.
 * Bounded stack buffers only; never mutates `text` and never allocates heap memory.
 */
static inline void v3mf_ini_parse(const char *text, size_t text_len, v3mf_ini_visit_fn cb, void *user) {
    if (!text || !cb) return;
    size_t pos = 0;
    if (text_len >= 3 &&
        (unsigned char)text[0] == 0xEFu &&
        (unsigned char)text[1] == 0xBBu &&
        (unsigned char)text[2] == 0xBFu) {
        pos = 3;
    }

    char cur_sec[128];
    cur_sec[0] = '\0';

    while (pos < text_len) {
        size_t line_start = pos;
        while (pos < text_len && text[pos] != '\n') ++pos;
        size_t line_end = pos;
        if (pos < text_len && text[pos] == '\n') ++pos;
        if (line_end > line_start && text[line_end - 1] == '\r') --line_end;

        while (line_start < line_end && (text[line_start] == ' ' || text[line_start] == '\t')) ++line_start;
        while (line_end > line_start && (text[line_end - 1] == ' ' || text[line_end - 1] == '\t')) --line_end;
        if (line_start >= line_end) continue;
        if (text[line_start] == '#' || text[line_start] == ';') continue;

        if (text[line_start] == '[') {
            size_t close = line_start + 1;
            while (close < line_end && text[close] != ']') ++close;
            if (close < line_end) {
                size_t s_start = line_start + 1;
                size_t s_end = close;
                while (s_start < s_end && (text[s_start] == ' ' || text[s_start] == '\t')) ++s_start;
                while (s_end > s_start && (text[s_end - 1] == ' ' || text[s_end - 1] == '\t')) --s_end;
                size_t slen = s_end - s_start;
                if (slen >= sizeof(cur_sec)) slen = sizeof(cur_sec) - 1;
                memcpy(cur_sec, text + s_start, slen);
                cur_sec[slen] = '\0';
            }
            continue;
        }

        size_t eq = line_start;
        while (eq < line_end && text[eq] != '=') ++eq;
        if (eq >= line_end) continue;

        size_t k_start = line_start;
        size_t k_end = eq;
        while (k_end > k_start && (text[k_end - 1] == ' ' || text[k_end - 1] == '\t')) --k_end;
        if (k_end <= k_start) continue;

        size_t v_start = eq + 1;
        size_t v_end = line_end;
        while (v_start < v_end && (text[v_start] == ' ' || text[v_start] == '\t')) ++v_start;

        if (v_start < v_end && (text[v_start] == '"' || text[v_start] == '\'')) {
            char q = text[v_start++];
            size_t qend = v_start;
            while (qend < v_end && text[qend] != q) ++qend;
            v_end = qend;
        } else {
            /* Strip inline unquoted comments */
            for (size_t i = v_start; i < v_end; ++i) {
                if ((text[i] == '#' || text[i] == ';') && (i == v_start || text[i - 1] == ' ' || text[i - 1] == '\t')) {
                    v_end = i;
                    break;
                }
            }
            while (v_end > v_start && (text[v_end - 1] == ' ' || text[v_end - 1] == '\t')) --v_end;
        }

        char key_buf[128];
        char val_buf[512];
        size_t klen = k_end - k_start;
        size_t vlen = v_end - v_start;
        if (klen >= sizeof(key_buf)) klen = sizeof(key_buf) - 1;
        if (vlen >= sizeof(val_buf)) vlen = sizeof(val_buf) - 1;
        memcpy(key_buf, text + k_start, klen);
        key_buf[klen] = '\0';
        memcpy(val_buf, text + v_start, vlen);
        val_buf[vlen] = '\0';

        cb(cur_sec, key_buf, val_buf, user);
    }
}

typedef struct V3mfIniQuery_ {
    const char *section;
    const char *key;
    char       *out;
    size_t      out_cap;
    int         found;
} V3mfIniQuery_;

static inline void v3mf_ini_query_cb_(const char *sec, const char *key, const char *val, void *user) {
    V3mfIniQuery_ *q = (V3mfIniQuery_ *)user;
    const char *want_sec = q->section ? q->section : "";
    if (v3mf_ascii_ieq(sec, want_sec) && v3mf_ascii_ieq(key, q->key)) {
        size_t n = strlen(val);
        if (q->out && q->out_cap > 0) {
            if (n >= q->out_cap) n = q->out_cap - 1;
            memcpy(q->out, val, n);
            q->out[n] = '\0';
        }
        q->found = 1;
    }
}

static inline int v3mf_ini_get_str(const char *text, size_t text_len, const char *section, const char *key,
                                   char *out_buf, size_t out_cap, const char *default_val) {
    if (!key) return 0;
    V3mfIniQuery_ q;
    q.section = section;
    q.key = key;
    q.out = out_buf;
    q.out_cap = out_cap;
    q.found = 0;
    if (text && text_len > 0) {
        v3mf_ini_parse(text, text_len, v3mf_ini_query_cb_, &q);
    }
    if (!q.found && out_buf && out_cap > 0) {
        const char *def = default_val ? default_val : "";
        size_t n = strlen(def);
        if (n >= out_cap) n = out_cap - 1;
        memcpy(out_buf, def, n);
        out_buf[n] = '\0';
    }
    return q.found;
}

static inline int v3mf_ini_get_bool(const char *text, size_t text_len, const char *section, const char *key, int default_val) {
    char val[32];
    if (!v3mf_ini_get_str(text, text_len, section, key, val, sizeof(val), NULL)) {
        return default_val;
    }
    if (v3mf_ascii_ieq(val, "1") || v3mf_ascii_ieq(val, "true") || v3mf_ascii_ieq(val, "yes") || v3mf_ascii_ieq(val, "on")) {
        return 1;
    }
    if (v3mf_ascii_ieq(val, "0") || v3mf_ascii_ieq(val, "false") || v3mf_ascii_ieq(val, "no") || v3mf_ascii_ieq(val, "off")) {
        return 0;
    }
    return default_val;
}

static inline long long v3mf_ini_get_int(const char *text, size_t text_len, const char *section, const char *key, long long default_val) {
    char val[64];
    if (!v3mf_ini_get_str(text, text_len, section, key, val, sizeof(val), NULL) || val[0] == '\0') {
        return default_val;
    }
    char *end = NULL;
    long long parsed = strtoll(val, &end, 0);
    return (end && *end == '\0') ? parsed : default_val;
}

#ifdef __cplusplus
}
#endif

#endif /* V3MF_INI_H */
