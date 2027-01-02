#ifndef RB_TERMS_H
#define RB_TERMS_H

#include "unicode.h"

/* The exact count array owns both strings. A stem count borrows its key from it. */
typedef struct {
    char *term, *stem;
    int all, kept;
} TermCount;

typedef struct {
    SBuf bytes;
    size_t start, characters, count, sigma;
    int cased;
} Words;

static void word_symbol(Words *w, uint32_t value) {
    if (w->bytes.oom) return;
    uint32_t cp = value & 0x1fffff;
    if (!(value & RB_SKIP_CASE)) {
        /* Lowercasing Σ depends on the next non-case-ignorable character. */
        if (w->sigma && (value & RB_CASED)) w->bytes.data[w->sigma] = (char)0x83;
        w->sigma = 0;
        if ((value & RB_SIGMA) && w->cased) {
            cp = 0x3c2;
            w->sigma = w->bytes.len + 1;
        }
        w->cased = (value & RB_CASED) != 0;
    }
    if (cp) {
        rb_sb_reserve(&w->bytes, 8);
        if (w->bytes.oom) return;
        j_push_utf8(&w->bytes.data, &w->bytes.len, &w->bytes.cap, cp);
        w->characters++;
        if (value & RB_DIGIT) w->characters = 2; /* A single decimal digit counts. */
    } else if (w->characters) {
        if (w->characters > 1) {
            rb_sb_putc(&w->bytes, '\0');
            w->start = w->bytes.len;
            w->count++;
        } else {
            w->bytes.len = w->start;
            w->sigma = 0;
        }
        w->characters = 0;
    }
}

static void word_codepoint(Words *w, uint32_t cp) {
    if (cp >= 0xac00 && cp <= 0xd7a3) {
        /* Unicode Hangul decomposition into leading, vowel and optional trailing jamo. */
        uint32_t s = cp - 0xac00;
        word_symbol(w, 0x1100 + s / 588);
        word_symbol(w, 0x1161 + (s % 588) / 28);
        if (s % 28) word_symbol(w, 0x11a7 + s % 28);
        return;
    }
    uint32_t v = rb_search_value(cp);
    if (v & RB_EXPANSION) {
        const uint32_t *p = rb_expansions + (v & ~RB_EXPANSION);
        for (uint32_t i = 1; i <= p[0]; i++) word_symbol(w, p[i]);
    } else {
        word_symbol(w, v);
    }
}

static void stem_word(char *s, size_t len) {
    if (len < 4 || s[len - 1] != 's') return;
    /* Every suffix is ASCII, but the four-character threshold counts Unicode scalars. */
    size_t chars = 0;
    for (size_t i = 0; i < len && chars < 4; i++)
        if (((unsigned char)s[i] & 0xc0) != 0x80) chars++;
    if (chars < 4) return;
    char *last = s + len - 3;
    if (!strcmp(last, "ies")) strcpy(last, "y");
    else if (!strcmp(last, "oes") || !strcmp(last, "aes")) strcpy(last, "ao");
    else if (!strcmp(last, "ais")) strcpy(last, "al");
    else if (!strcmp(last, "eis")) strcpy(last, "el");
    else if (!strcmp(last + 1, "ns")) strcpy(last + 1, "m");
    else if (!strcmp(last, "res") || !strcmp(last, "ses") || !strcmp(last, "zes")) last[1] = 0;
    else if (!strchr("sui", last[1])) last[2] = 0;
}

static void count_word(TermCount *counts, size_t *n, char *word, char *stem, int kept) {
    for (size_t i = 0; i < *n; i++) {
        if (!strcmp(counts[i].term, word)) {
            counts[i].all++;
            counts[i].kept += kept;
            return;
        }
    }
    counts[(*n)++] = (TermCount){word, stem, 1, kept};
}

static int rb_tokenize_counts(const char *text, TermCount **exact, size_t *ne,
                              TermCount **stems, size_t *ns, int *all, int *kept) {
    *exact = NULL;
    *ne = *all = *kept = 0;
    if (stems) { *stems = NULL; *ns = 0; }
    if (!text) return RB_OK;

    Words w = {0};
    size_t len = strlen(text);
    for (size_t pos = 0; pos < len;) {
        uint32_t cp = rb_utf8_decode((const unsigned char *)text, len, &pos);
        word_codepoint(&w, cp);
    }
    word_symbol(&w, 0);
    if (w.bytes.oom || !w.count) {
        int rc = w.bytes.oom ? RB_ERR_IO : RB_OK;
        rb_sb_free(&w.bytes);
        return rc;
    }

    /* One allocation for all keys, sized after expansion. No token truncation. */
    TermCount *terms = malloc(w.count * sizeof(*terms) + 2 * w.bytes.len);
    if (stems) *stems = malloc(w.count * sizeof(**stems));
    if (!terms || (stems && !*stems)) {
        free(terms);
        rb_sb_free(&w.bytes);
        if (stems) { free(*stems); *stems = NULL; }
        return RB_ERR_IO;
    }
    *exact = terms;
    char *keys = (char *)(terms + w.count);
    memcpy(keys, w.bytes.data, w.bytes.len);
    memcpy(keys + w.bytes.len, w.bytes.data, w.bytes.len);
    for (size_t i = 0; i < w.bytes.len;) {
        char *word = keys + i, *stem = word + w.bytes.len;
        size_t n = strlen(word);
        stem_word(stem, n);
        int keep = !rb_is_stop_word(word);
        (*all)++;
        *kept += keep;
        count_word(terms, ne, word, stem, keep);
        if (stems) count_word(*stems, ns, stem, NULL, keep);
        i += n + 1;
    }
    rb_sb_free(&w.bytes);
    return RB_OK;
}

#endif
