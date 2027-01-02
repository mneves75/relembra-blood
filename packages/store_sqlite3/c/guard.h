#ifndef RB_GUARD_H
#define RB_GUARD_H

#include "unicode.h"
#include <strings.h>

/* Same order and boundaries as the TypeScript guard. Token syntax is ASCII.
   Keep spans into the original bytes so nested assignments don't copy or
   repeatedly rescan the remaining command. */
typedef struct { const char *p, *end; } GuardSpan;

static int guard_alpha(unsigned char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}
static int guard_digit(unsigned char c) { return c >= '0' && c <= '9'; }
static int guard_alnum(unsigned char c) { return guard_alpha(c) || guard_digit(c); }
static int guard_space(char c) { return c == ' ' || c == '\t'; }
static int guard_quote(char c) { return c == '\'' || c == '"' || c == '`'; }
static int guard_name(char c) { return guard_alnum(c) || c == '_' || c == '-' || c == '.'; }
static int guard_scheme(GuardSpan s) {
    if (s.p == s.end || !guard_alpha(*s.p)) return 0;
    for (const char *p = s.p + 1; p < s.end; p++)
        if (!guard_alnum(*p) && *p != '+' && *p != '-' && *p != '.') return 0;
    return 1;
}
static const char *guard_token_end(const char *p, const char *extra) {
    while (*p && (guard_alnum(*p) || strchr(extra, *p))) p++;
    return p;
}

static int guard_jwt(const char *p) {
    for (int i = 0; i < 3; i++) {
        if (i != 2) {
            if (strncmp(p, "eyJ", 3)) return 0;
            p += 3;
        }
        const char *end = guard_token_end(p, "_-");
        if (end - p < 8) return 0;
        if (i == 2) return 1;
        if (*end != '.') return 0;
        p = end + 1;
    }
    return 0;
}

static int guard_private_key(const char *p) {
    if (strncmp(p, "-----BEGIN ", 11)) return 0;
    const char *start = p + 11;
    const char *end = start + strspn(start, "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789 ");
    if (strncmp(end, "-----", 5)) return 0;
    return (end - start >= 11 && !memcmp(end - 11, "PRIVATE KEY", 11)) ||
           (end - start >= 17 && !memcmp(end - 17, "PRIVATE KEY BLOCK", 17));
}

static int guard_url_credentials(const char *s, const char *colon) {
    if (strncmp(colon, "://", 3)) return 0;
    const char *begin = colon;
    while (begin > s && (guard_alnum(begin[-1]) || strchr("+.-", begin[-1]))) begin--;
    while (begin < colon && (!guard_alpha(*begin) || (begin > s && guard_alnum(begin[-1])))) begin++;
    if (begin == colon) return 0;
    const char *user = colon + 3, *sep = user + strcspn(user, " \t/:@");
    if (sep == user || *sep != ':') return 0;
    const char *at = sep + 1 + strcspn(sep + 1, " \t/@");
    return at > sep + 1 && *at == '@';
}

static int guard_shapes(const char *s) {
    static const struct { const char *prefix, *extra; size_t min; } tokens[] = {
        {"ghp_", "", 36}, {"gho_", "", 36}, {"ghu_", "", 36}, {"ghs_", "", 36},
        {"ghr_", "", 36}, {"github_pat_", "_", 50}, {"glpat-", "_-", 20},
        {"sk-", "_-", 20}, {"sk_live_", "", 16}, {"rk_live_", "", 16},
        {"sk_test_", "", 16}, {"rk_test_", "", 16}, {"xoxb-", "-", 10},
        {"xoxp-", "-", 10}, {"xoxa-", "-", 10}, {"xoxs-", "-", 10},
        {"xoxr-", "-", 10}, {"xoxo-", "-", 10}, {"AIza", "_-", 35},
        {"npm_", "", 36}, {"hf_", "", 30}
    };
    for (const char *p = s; *p; p++) {
        if (*p == '-' && guard_private_key(p)) return 1;
        if (*p == ':' && guard_url_credentials(s, p)) return 1;
        if (!guard_alpha(*p) || (p != s && guard_alnum(p[-1]))) continue;
        for (size_t i = 0; i < sizeof(tokens) / sizeof(tokens[0]); i++) {
            const char *prefix = tokens[i].prefix;
            if (*p != *prefix || strncmp(p, prefix, strlen(prefix))) continue;
            const char *value = p + strlen(prefix);
            if ((size_t)(guard_token_end(value, tokens[i].extra) - value) >= tokens[i].min) return 1;
        }
        if (!strncmp(p, "AKIA", 4) || !strncmp(p, "ASIA", 4)) {
            if (strspn(p + 4, "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789") == 16 && !guard_alnum(p[20])) return 1;
        }
        if (*p == 'e' && guard_jwt(p)) return 1;
        if (!strncasecmp(p, "Bearer", 6) && guard_space(p[6])) {
            const char *value = p + 6 + strspn(p + 6, " \t");
            if (guard_token_end(value, "._~+/=-") - value >= 20) return 1;
        }
    }
    return 0;
}

static int guard_secret_name(GuardSpan name) {
    static const char *suffixes[] = {"password", "passwd", "pwd", "secret", "token", "apikey",
        "api_key", "api-key", "accesskey", "access_key", "access-key", "credential", NULL};
    if (name.end > name.p && (name.end[-1] == 's' || name.end[-1] == 'S')) name.end--;
    for (int i = 0; suffixes[i]; i++) {
        size_t len = strlen(suffixes[i]);
        if ((size_t)(name.end - name.p) >= len && !strncasecmp(name.end - len, suffixes[i], len)) return 1;
    }
    return 0;
}

static int guard_secret_word(GuardSpan name) {
    static const char *words[] = {"apikey", "auth", "credential", "credentials", "key", "pass", "passwd",
        "password", "private", "pwd", "salt", "secret", "seed", "signing", "token", NULL};
    const char *p = name.p;
    while (p < name.end) {
        if (!guard_alnum(*p)) { p++; continue; }
        const char *start = p++;
        while (p < name.end && guard_alnum(*p)) {
            if ((islower((unsigned char)p[-1]) || guard_digit(p[-1])) && isupper((unsigned char)*p)) break;
            p++;
        }
        size_t len = (size_t)(p - start);
        for (int i = 0; words[i]; i++)
            if (strlen(words[i]) == len && !strncasecmp(start, words[i], len)) return 1;
    }
    return 0;
}

static int guard_encoded(GuardSpan value) {
    if (value.end - value.p < 20) return 0;
    int hex = 1, lower = 0, upper = 0, digit = 0;
    const char *p = value.p;
    while (p < value.end && *p != '=') {
        unsigned char c = *p++;
        if (!guard_alnum(c) && !strchr("+/_-", c)) return 0;
        if (!isxdigit(c)) hex = 0;
        if (islower(c)) lower = 1;
        if (isupper(c)) upper = 1;
        if (guard_digit(c)) digit = 1;
    }
    if (hex && p == value.end && p - value.p >= 32) return 1;
    if (p - value.p < 20 || value.end - p > 2) return 0;
    while (p < value.end) if (*p++ != '=') return 0;
    return digit || (lower && upper);
}

static size_t guard_units(GuardSpan s) {
    size_t n = 0;
    for (const unsigned char *p = (const unsigned char *)s.p; p < (const unsigned char *)s.end; p++)
        if ((*p & 0xc0) != 0x80) n += 1 + (*p >= 0xf0);
    return n;
}

static int guard_cmp_cp(const void *a, const void *b) {
    uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
    return (x > y) - (x < y);
}

static int guard_random(GuardSpan s) {
    if (s.end - s.p < 20) return 0;
    int lower = 0, upper = 0, digit = 0;
    for (const char *p = s.p; p < s.end; p++) {
        if (*p >= 'a' && *p <= 'z') lower = 1;
        if (*p >= 'A' && *p <= 'Z') upper = 1;
        if (guard_digit(*p)) digit = 1;
    }
    if (!lower || !upper || !digit) return 0;
    size_t units = guard_units(s);
    if (units < 20) return 0;
    /* JS counts scalar occurrences but divides by UTF-16 string.length. */
    uint32_t *chars = malloc(units * sizeof(*chars));
    if (!chars) return 1;
    size_t pos = 0, n = 0, bytes = (size_t)(s.end - s.p);
    while (pos < bytes) chars[n++] = rb_utf8_decode((const unsigned char *)s.p, bytes, &pos);
    qsort(chars, n, sizeof(*chars), guard_cmp_cp);
    double bits = 0;
    for (size_t i = 0; i < n;) {
        size_t begin = i++;
        while (i < n && chars[i] == chars[begin]) i++;
        double p = (double)(i - begin) / (double)units;
        bits -= p * log2(p);
    }
    free(chars);
    return bits >= 3.5;
}

static int guard_random_name(GuardSpan name) {
    if (guard_random(name)) return 1;
    size_t parts = 0, short_parts = 0;
    const char *p = name.p;
    while (p < name.end) {
        const char *start = p;
        if (guard_digit(*p)) {
            while (p < name.end && guard_digit(*p)) p++;
        } else if (guard_alpha(*p)) {
            while (p < name.end && isupper((unsigned char)*p)) p++;
            if (p - start > 1 && p < name.end && islower((unsigned char)*p)) p--;
            else while (p < name.end && islower((unsigned char)*p)) p++;
        } else { p++; continue; }
        parts++;
        if (p - start <= 2) short_parts++;
    }
    return parts >= 6 && short_parts * 2 > parts;
}

static int guard_reference(GuardSpan s) {
    if (s.end - s.p < 2) return 0;
    int braces = 0, angle = 0;
    if (*s.p == '$') {
        s.p++;
        if (*s.p == '{' && s.end[-1] == '}') { s.p++; s.end--; }
    } else if (*s.p == '<' && s.end[-1] == '>') {
        angle = 1; s.p++; s.end--;
    } else if (*s.p == '%' && s.end[-1] == '%') {
        s.p++; s.end--;
    } else if (s.end - s.p >= 4 && !memcmp(s.p, "{{", 2) && !memcmp(s.end - 2, "}}", 2)) {
        braces = 1; s.p += 2; s.end -= 2;
        while (s.p < s.end && guard_space(*s.p)) s.p++;
        while (s.end > s.p && guard_space(s.end[-1])) s.end--;
    } else return 0;
    if (s.p == s.end || (!braces && !guard_alpha(*s.p) && *s.p != '_')) return 0;
    for (const char *p = s.p; p < s.end; p++)
        if (!guard_alnum(*p) && *p != '_' && !(angle && *p == '-') && !(braces && *p == '.')) return 0;
    return !guard_random_name(s);
}

typedef struct { GuardSpan name; char sep; const char *value; } GuardHead;

static int guard_next_head(GuardSpan s, GuardHead *out) {
    for (const char *p = s.p; p < s.end; p++) {
        if (*p != ':' && *p != '=') continue;
        const char *end = p;
        while (end > s.p && guard_space(end[-1])) end--;
        if (end > s.p && guard_quote(end[-1])) end--;
        const char *start = end;
        while (start > s.p && guard_name(start[-1])) start--;
        while (start < end && !guard_alpha(*start) && *start != '_') start++;
        if (start == end) continue;
        const char *value = p + 1;
        while (value < s.end && guard_space(*value)) value++;
        *out = (GuardHead){{start, end}, *p, value};
        return 1;
    }
    return 0;
}

static GuardSpan guard_unpunctuate(GuardSpan s) {
    while (s.p < s.end && strchr(".,;:!?)]", s.end[-1])) s.end--;
    return s;
}

static int guard_assignments(GuardSpan text, int compound, unsigned depth);

static int guard_url(GuardSpan url, unsigned depth) {
    const char *p = url.p + 2;
    while (p < url.end && *p != '#' && *p != '?') p++;
    while (p < url.end) {
        const char *start = ++p;
        while (p < url.end && *p != '#' && *p != '&') p++;
        if (start < p && guard_assignments((GuardSpan){start, p}, 0, depth + 1)) return 1;
    }
    p = url.p + 2;
    while (p < url.end) {
        const char *start = p;
        while (p < url.end && !strchr("/#?&=@", *p)) p++;
        if (guard_random((GuardSpan){start, p})) return 1;
        if (p < url.end) p++;
    }
    return 0;
}

enum GuardVerdict { GUARD_CLEAN, GUARD_STRUCTURED, GUARD_SECRET };

static enum GuardVerdict guard_colon(GuardSpan name, GuardSpan value, unsigned depth) {
    if (value.end - value.p >= 2 && !memcmp(value.p, "//", 2) && guard_scheme(name))
        return guard_url(value, depth) ? GUARD_SECRET : GUARD_STRUCTURED;
    const char *p = value.p;
    int colon = 0, random = 0;
    while (p < value.end) {
        const char *start = p;
        while (p < value.end && guard_name(*p)) p++;
        if (p == start) break;
        if (guard_random((GuardSpan){start, p})) random = 1;
        if (p == value.end && colon) return random ? GUARD_SECRET : GUARD_STRUCTURED;
        if (p == value.end || *p != ':') break;
        colon = 1;
        p++;
    }
    return GUARD_CLEAN;
}

static enum GuardVerdict guard_value(GuardHead head, GuardSpan value, int quoted, unsigned depth) {
    if (guard_reference(value)) return GUARD_STRUCTURED;
    GuardSpan bare = value;
    if (bare.end - bare.p >= 2 && (!memcmp(bare.p, "{{", 2) || !memcmp(bare.p, "${", 2))) bare.p += 2;
    else if (bare.p < bare.end && strchr("$<%", *bare.p)) bare.p++;
    if (bare.end - bare.p >= 2 && !memcmp(bare.end - 2, "}}", 2)) bare.end -= 2;
    else if (bare.p < bare.end && strchr("}>%", bare.end[-1])) bare.end--;
    if (bare.end - bare.p >= 8 && guard_secret_name(head.name) && guard_units(bare) >= 8) {
        for (const char *p = bare.p; p < bare.end; p++)
            if (!guard_alpha(*p) && !guard_space(*p)) return GUARD_SECRET;
    }
    if (guard_encoded(bare) && guard_secret_word(head.name)) return GUARD_SECRET;
    if (head.sep == ':' && !quoted) {
        enum GuardVerdict verdict = guard_colon(head.name, value, depth);
        if (verdict != GUARD_CLEAN) return verdict;
    }
    return guard_random(bare) ? GUARD_SECRET : GUARD_CLEAN;
}

/* Only recurse into disjoint quoted values, query parameters or one compound
   token. A chain like a=b=c=... advances one head at a time. */
static int guard_assignments(GuardSpan text, int compound, unsigned depth) {
    if (depth > 64) return 1;
    GuardHead head;
    int found = guard_next_head(text, &head);
    while (found && head.value < text.end) {
        const char *p = head.value;
        if (guard_quote(*p)) {
            const char *end = p + 1;
            while (end < text.end && *end != *p) end++;
            GuardSpan quoted = {p + 1, end};
            if (guard_assignments(quoted, 0, depth + 1) ||
                guard_value(head, quoted, 1, depth) == GUARD_SECRET) return 1;
            text.p = end < text.end ? end + 1 : end;
        } else if (compound) {
            if (head.sep == ':' && text.end - p >= 2 && !memcmp(p, "//", 2) && guard_scheme(head.name))
                return guard_url((GuardSpan){p, text.end}, depth);
            GuardHead next;
            found = guard_next_head((GuardSpan){p, text.end}, &next);
            GuardSpan segment = guard_unpunctuate((GuardSpan){p, found ? next.name.p : text.end});
            if (guard_value(head, segment, 0, depth) == GUARD_SECRET) return 1;
            if (!found) break;
            if (guard_secret_name(head.name) && text.end - p >= 8 && !guard_reference(segment)) {
                /* At most the first eight UTF-16 units are needed. */
                const char *end = text.end - p > 32 ? p + 32 : text.end;
                if (guard_units((GuardSpan){p, end}) >= 8) return 1;
            }
            head = next;
            continue;
        } else {
            text.p = p;
            while (text.p < text.end && !guard_space(*text.p)) text.p++;
            GuardSpan value = guard_unpunctuate((GuardSpan){p, text.p});
            enum GuardVerdict verdict = guard_value(head, value, 0, depth);
            if (verdict == GUARD_SECRET) return 1;
            if (verdict == GUARD_CLEAN && guard_assignments(value, 1, depth + 1)) return 1;
        }
        found = guard_next_head(text, &head);
    }
    return 0;
}

static int guard_emoji(uint32_t before, uint32_t prev, uint32_t cp, uint32_t next) {
    int tone = prev >= 0x1f3fb && prev <= 0x1f3ff;
    if (cp == 0x200d) {
        uint32_t base = tone || prev == 0xfe0f ? before : prev;
        return (rb_unicode_flags(base) & RB_PICTOGRAPHIC) && (rb_unicode_flags(next) & RB_PICTOGRAPHIC);
    }
    if (cp != 0xfe0f && cp != 0xfe0e) return 0;
    if (cp == 0xfe0f && next == 0x20e3 && (prev == '#' || prev == '*' || (prev >= '0' && prev <= '9'))) return 1;
    if ((next >= 0xfe00 && next <= 0xfe0f) || (next >= 0xe0100 && next <= 0xe01ef)) return 0;
    return (rb_unicode_flags(tone ? before : prev) & RB_PICTOGRAPHIC) != 0;
}

static uint32_t guard_peek(const char *s, size_t len, size_t pos) {
    return pos < len ? rb_utf8_decode((const unsigned char *)s, len, &pos) : 0;
}

static int guard_unseen(uint32_t before, uint32_t prev, uint32_t cp, const char *s, size_t len, size_t pos) {
    if (cp < 0x80) return cp < 0x20 || cp == 0x7f;
    if (cp == 0x2028 || cp == 0x2029) return 1;
    if (!(rb_unicode_flags(cp) & (RB_CONTROL | RB_FORMAT | RB_IGNORABLE))) return 0;
    return !guard_emoji(before, prev, cp, guard_peek(s, len, pos));
}

static int guard_blank(const char *s, size_t len) {
    size_t pos = 0;
    while (pos < len) {
        uint32_t cp = rb_utf8_decode((const unsigned char *)s, len, &pos);
        if (!(rb_unicode_flags(cp) & RB_SPACE)) return 0;
    }
    return 1;
}

static const char *guard_visible(const char *s, size_t len, char *out) {
    /* Rule priority is global. A later line break wins over an earlier control. */
    enum { LINE, BIDI, ZERO, CONTROL, FORMAT, INVISIBLE, CLEAN };
    static const char *rules[] = {"multi-line", "bidi-character", "zero-width-character",
        "control-character", "format-character", "invisible-character", NULL};
    int rule = CLEAN;
    size_t pos = 0, written = 0;
    uint32_t before = 0, prev = 0;
    while (pos < len) {
        size_t start = pos;
        uint32_t cp = rb_utf8_decode((const unsigned char *)s, len, &pos);
        if (cp >= 0x20 && cp < 0x7f) out[written++] = (char)cp;
        else {
            uint32_t flags = rb_unicode_flags(cp);
            if ((cp >= 10 && cp <= 13) || cp == 0x85 || cp == 0x2028 || cp == 0x2029) return rules[LINE];
            if (!guard_emoji(before, prev, cp, guard_peek(s, len, pos))) {
                int current = CLEAN;
                if (cp == 0x061c || cp == 0x200e || cp == 0x200f || (cp >= 0x202a && cp <= 0x202e) ||
                    (cp >= 0x2066 && cp <= 0x2069)) current = BIDI;
                else if (cp == 0x180e || (cp >= 0x200b && cp <= 0x200d) || cp == 0x2060 || cp == 0xfeff) current = ZERO;
                else if (flags & RB_CONTROL) current = CONTROL;
                else if (flags & RB_FORMAT) current = FORMAT;
                else if (flags & RB_IGNORABLE) current = INVISIBLE;
                if (current < rule) rule = current;
                if (flags & RB_SPACE) out[written++] = '\t';
                else if (!(flags & RB_MARK)) {
                    memcpy(out + written, s + start, pos - start);
                    written += pos - start;
                }
            }
        }
        before = prev;
        prev = cp;
    }
    out[written] = 0;
    return rules[rule];
}

const char *rb_find_guard_violation(const char *s, size_t max_bytes) {
    if (!s) return "blank";
    size_t len = strlen(s);
    if (!rb_utf8_valid(s, len)) return "ill-formed";
    if (guard_blank(s, len)) return "blank";
    if (len > max_bytes) return "too-long";
    char small[RB_MAX_MEMORY_BYTES + 1];
    char *visible = len < sizeof(small) ? small : malloc(len + 1);
    if (!visible) return "credential";
    const char *rule = guard_visible(s, len, visible);
    if (!rule && (guard_shapes(visible) || guard_assignments((GuardSpan){visible, visible + strlen(visible)}, 0, 0)))
        rule = "credential";
    if (visible != small) free(visible);
    return rule;
}

int64_t rb_sqlite_guard_check(const char *text, char *out, size_t cap) {
    const char *rule = rb_find_guard_violation(text, RB_MAX_MEMORY_BYTES);
    return rb_write_out(out, cap, rule, rule ? strlen(rule) : 0);
}

#endif
