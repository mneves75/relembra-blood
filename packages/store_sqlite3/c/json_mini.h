#ifndef RB_JSON_MINI_H
#define RB_JSON_MINI_H

#include <ctype.h>
#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef enum {
    J_NULL = 0,
    J_BOOL = 1,
    J_NUM = 2,
    J_STR = 3,
    J_ARR = 4,
    J_OBJ = 5
} JKind;

typedef struct JVal JVal;

typedef struct {
    char *key;
    JVal *val;
} JPair;

struct JVal {
    JKind kind;
    int b;
    int is_int;
    int64_t num;
    char *str;
    size_t str_len;
    JVal **items;
    size_t len;
    JPair *pairs;
};

static inline void j_free(JVal *v) {
    if (!v) return;
    if (v->kind == J_STR) free(v->str);
    else if (v->kind == J_ARR) {
        for (size_t i = 0; i < v->len; i++) j_free(v->items[i]);
        free(v->items);
    } else if (v->kind == J_OBJ) {
        for (size_t i = 0; i < v->len; i++) {
            free(v->pairs[i].key);
            j_free(v->pairs[i].val);
        }
        free(v->pairs);
    }
    free(v);
}

static inline void j_skip_ws(const char **p) {
    while (**p == ' ' || **p == '\t' || **p == '\r' || **p == '\n') (*p)++;
}

static inline int j_hex4(const char *s, uint32_t *out) {
    uint32_t val = 0;
    for (int i = 0; i < 4; i++) {
        unsigned char c = (unsigned char)s[i];
        val <<= 4;
        if (c >= '0' && c <= '9') val |= (uint32_t)(c - '0');
        else if (c >= 'a' && c <= 'f') val |= (uint32_t)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') val |= (uint32_t)(c - 'A' + 10);
        else return 0;
    }
    *out = val;
    return 1;
}

static inline void j_push_utf8(char **buf, size_t *len, size_t *cap, uint32_t cp) {
    if (*len + 8 > *cap) {
        size_t ncap = (*cap == 0 ? 64 : *cap * 2) + 8;
        char *nb = realloc(*buf, ncap);
        if (!nb) return;
        *buf = nb; *cap = ncap;
    }
    if (cp < 0x80) {
        (*buf)[(*len)++] = (char)cp;
    } else if (cp < 0x800) {
        (*buf)[(*len)++] = (char)(0xc0 | (cp >> 6));
        (*buf)[(*len)++] = (char)(0x80 | (cp & 0x3f));
    } else if (cp < 0x10000) {
        (*buf)[(*len)++] = (char)(0xe0 | (cp >> 12));
        (*buf)[(*len)++] = (char)(0x80 | ((cp >> 6) & 0x3f));
        (*buf)[(*len)++] = (char)(0x80 | (cp & 0x3f));
    } else {
        (*buf)[(*len)++] = (char)(0xf0 | (cp >> 18));
        (*buf)[(*len)++] = (char)(0x80 | ((cp >> 12) & 0x3f));
        (*buf)[(*len)++] = (char)(0x80 | ((cp >> 6) & 0x3f));
        (*buf)[(*len)++] = (char)(0x80 | (cp & 0x3f));
    }
    (*buf)[*len] = '\0';
}

static inline char *j_parse_raw_str(const char **p, size_t *out_len) {
    if (**p != '"') return NULL;
    (*p)++;
    char *buf = malloc(64);
    if (!buf) return NULL;
    buf[0] = '\0';
    size_t len = 0, cap = 64;
    while (**p && **p != '"') {
        unsigned char c = (unsigned char)**p;
        if (c == '\\') {
            (*p)++;
            char e = **p;
            if (!e) { free(buf); return NULL; }
            (*p)++;
            if (e == '"' || e == '\\' || e == '/') j_push_utf8(&buf, &len, &cap, (unsigned char)e);
            else if (e == 'b') j_push_utf8(&buf, &len, &cap, 8);
            else if (e == 'f') j_push_utf8(&buf, &len, &cap, 12);
            else if (e == 'n') j_push_utf8(&buf, &len, &cap, 10);
            else if (e == 'r') j_push_utf8(&buf, &len, &cap, 13);
            else if (e == 't') j_push_utf8(&buf, &len, &cap, 9);
            else if (e == 'u') {
                uint32_t u1 = 0;
                if (!j_hex4(*p, &u1)) { free(buf); return NULL; }
                *p += 4;
                if (u1 == 0) { free(buf); return NULL; } /* reject embedded NUL */
                if (u1 >= 0xd800 && u1 <= 0xdbff && (*p)[0] == '\\' && (*p)[1] == 'u') {
                    uint32_t u2 = 0;
                    if (j_hex4(*p + 2, &u2) && u2 >= 0xdc00 && u2 <= 0xdfff) {
                        *p += 6;
                        uint32_t cp = 0x10000 + (((u1 - 0xd800) << 10) | (u2 - 0xdc00));
                        j_push_utf8(&buf, &len, &cap, cp);
                    } else {
                        j_push_utf8(&buf, &len, &cap, u1);
                    }
                } else {
                    j_push_utf8(&buf, &len, &cap, u1);
                }
            } else {
                free(buf);
                return NULL;
            }
        } else {
            (*p)++;
            if (len + 2 > cap) {
                size_t ncap = cap * 2;
                char *nb = realloc(buf, ncap);
                if (!nb) { free(buf); return NULL; }
                buf = nb; cap = ncap;
            }
            buf[len++] = (char)c;
            buf[len] = '\0';
        }
    }
    if (**p != '"') { free(buf); return NULL; }
    (*p)++;
    if (out_len) *out_len = len;
    return buf;
}

static inline JVal *j_parse_val(const char **p, int depth) {
    if (depth > 64) return NULL;
    j_skip_ws(p);
    if (!**p) return NULL;
    JVal *v = calloc(1, sizeof(JVal));
    if (!v) return NULL;
    if (**p == 'n' && strncmp(*p, "null", 4) == 0) {
        *p += 4; v->kind = J_NULL; return v;
    }
    if (**p == 't' && strncmp(*p, "true", 4) == 0) {
        *p += 4; v->kind = J_BOOL; v->b = 1; return v;
    }
    if (**p == 'f' && strncmp(*p, "false", 5) == 0) {
        *p += 5; v->kind = J_BOOL; v->b = 0; return v;
    }
    if (**p == '"') {
        v->kind = J_STR;
        v->str = j_parse_raw_str(p, &v->str_len);
        if (!v->str) { free(v); return NULL; }
        return v;
    }
    if (**p == '[') {
        (*p)++; v->kind = J_ARR;
        size_t cap = 0;
        j_skip_ws(p);
        if (**p == ']') { (*p)++; return v; }
        for (;;) {
            JVal *item = j_parse_val(p, depth + 1);
            if (!item) { j_free(v); return NULL; }
            if (v->len == cap) {
                size_t ncap = cap == 0 ? 8 : cap * 2;
                JVal **ni = realloc(v->items, ncap * sizeof(JVal *));
                if (!ni) { j_free(item); j_free(v); return NULL; }
                v->items = ni; cap = ncap;
            }
            v->items[v->len++] = item;
            j_skip_ws(p);
            if (**p == ',') { (*p)++; continue; }
            if (**p == ']') { (*p)++; return v; }
            j_free(v); return NULL;
        }
    }
    if (**p == '{') {
        (*p)++; v->kind = J_OBJ;
        size_t cap = 0;
        j_skip_ws(p);
        if (**p == '}') { (*p)++; return v; }
        for (;;) {
            j_skip_ws(p);
            char *key = j_parse_raw_str(p, NULL);
            if (!key) { j_free(v); return NULL; }
            j_skip_ws(p);
            if (**p != ':') { free(key); j_free(v); return NULL; }
            (*p)++;
            JVal *val = j_parse_val(p, depth + 1);
            if (!val) { free(key); j_free(v); return NULL; }
            if (v->len == cap) {
                size_t ncap = cap == 0 ? 8 : cap * 2;
                JPair *np = realloc(v->pairs, ncap * sizeof(JPair));
                if (!np) { free(key); j_free(val); j_free(v); return NULL; }
                v->pairs = np; cap = ncap;
            }
            v->pairs[v->len].key = key;
            v->pairs[v->len].val = val;
            v->len++;
            j_skip_ws(p);
            if (**p == ',') { (*p)++; continue; }
            if (**p == '}') { (*p)++; return v; }
            j_free(v); return NULL;
        }
    }
    if (**p == '-' || isdigit((unsigned char)**p)) {
        char *end = NULL;
        errno = 0;
        long long parsed = strtoll(*p, &end, 10);
        if (end == *p) { free(v); return NULL; }
        int is_safe_int = (errno != ERANGE &&
                           parsed >= -9007199254740991LL &&
                           parsed <= 9007199254740991LL);
        /* Consume optional fraction/exponent */
        if (*end == '.') {
            is_safe_int = 0;
            end++;
            if (!isdigit((unsigned char)*end)) { free(v); return NULL; }
            while (isdigit((unsigned char)*end)) end++;
        }
        if (*end == 'e' || *end == 'E') {
            is_safe_int = 0;
            end++;
            if (*end == '+' || *end == '-') end++;
            if (!isdigit((unsigned char)*end)) { free(v); return NULL; }
            while (isdigit((unsigned char)*end)) end++;
        }
        v->num = (int64_t)parsed;
        v->is_int = is_safe_int;
        *p = end;
        v->kind = J_NUM;
        return v;
    }
    free(v);
    return NULL;
}

static inline JVal *j_get(const JVal *obj, const char *key) {
    if (!obj || obj->kind != J_OBJ) return NULL;
    for (size_t i = 0; i < obj->len; i++) {
        if (strcmp(obj->pairs[i].key, key) == 0) return obj->pairs[i].val;
    }
    return NULL;
}

static inline const char *j_str(const JVal *obj, const char *key) {
    JVal *v = j_get(obj, key);
    return (v && v->kind == J_STR) ? v->str : NULL;
}

static inline int64_t j_num(const JVal *obj, const char *key, int64_t fallback) {
    JVal *v = j_get(obj, key);
    return (v && v->kind == J_NUM) ? v->num : fallback;
}

static inline int j_bool(const JVal *obj, const char *key, int fallback) {
    JVal *v = j_get(obj, key);
    return (v && v->kind == J_BOOL) ? v->b : fallback;
}

#endif
