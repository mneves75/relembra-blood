#ifndef RB_AUDIT_H
#define RB_AUDIT_H
#include <regex.h>

/* CLI defaults from src/audit.ts. Patterns are anchored POSIX ERE. */
static const char audit_en[] =
    "^((yes|ok|okay|sure|lgtm|sgtm|approved?)[,!.[:space:]]+)?"
    "((merged?|land(ed)?|rebased?|cherry-pick(ed)?|closed?|approved?|deleted?|dropped?)"
    "[[:space:]]+((the|this)[[:space:]]+)?(pr|pull[[:space:]]+request|branch|worktree|issue)"
    "|(deploy(ed)?|ship(ped)?)[[:space:]]+(this|it|now|the[[:space:]]+worker))([^a-zA-Z0-9_]|$)";
static const char audit_pt[] =
    "^((sim|ok|beleza|pode[[:space:]]+ir|aprovado)[,!.[:space:]]+)?"
    "(pode[[:space:]]+fazer[[:space:]]+(o[[:space:]]+)?merge|faz[[:space:]]+merge"
    "|apaguei[[:space:]]+a[[:space:]]+branch|deletar?[[:space:]]+esta?[[:space:]]+branch"
    "|fechei[[:space:]]+a[[:space:]]+issue|subi(u)?[[:space:]]+em[[:space:]]+prod"
    "|merg(ei|eado)[[:space:]]+(o[[:space:]]+)?pr([^a-zA-Z0-9_]|$)"
    "|pr[[:space:]]*#?[0-9]+[[:space:]]+aprovado)";

typedef struct {
    char id[260], scope[264], status[20], sup_by[260], trust[16];
    char *text, *sources;
    int64_t revision;
    size_t nterms, shared, first;
} AudRec;

typedef struct { size_t left, right; int score; } AuditPair;
typedef struct { size_t doc, next; const char *term; } Posting;
#define AUDIT_CAP 20

static int compare_postings(const void *a, const void *b) {
    const Posting *l = a, *r = b;
    int cmp = strcmp(l->term, r->term);
    return cmp ? cmp : (l->doc > r->doc) - (l->doc < r->doc);
}

static void audit_offer(AuditPair *best, size_t *n, AuditPair p) {
    /* Rows are ordered by id, so row indices break ties exactly as memory ids do. */
    size_t k = 0;
    while (k < *n && (best[k].score > p.score ||
           (best[k].score == p.score && (best[k].left < p.left ||
            (best[k].left == p.left && best[k].right < p.right))))) k++;
    if (k == AUDIT_CAP) return;
    if (*n < AUDIT_CAP) (*n)++;
    memmove(best + k + 1, best + k, (*n - k - 1) * sizeof(*best));
    best[k] = p;
}

/* Visit only pairs sharing a kept exact token. Working storage is linear even when
   thousands of identical records would otherwise materialize millions of pairs. */
static int audit_pairs(AudRec *rows, size_t n, AuditPair *best, size_t *count) {
    if (!n) return 0;
    size_t *touched = calloc(n, sizeof(*touched));
    TermCount **terms = calloc(n, sizeof(*terms));
    Posting *posts = NULL;
    size_t len = 0, capacity = 0;
    int rc = -1;
    if (!touched || !terms) goto done;
    for (size_t i = 0; i < n; i++) {
        AudRec *a = &rows[i];
        a->first = SIZE_MAX;
        if (strcmp(a->status, "live") || a->sources) continue;
        TermCount *stems;
        size_t ne, ns;
        int all, kept;
        rb_tokenize_counts(a->text, &terms[i], &ne, &stems, &ns, &all, &kept);
        free(stems);
        for (size_t j = 0; j < ne; j++) {
            if (!terms[i][j].kept) continue;
            if (len == capacity) {
                capacity = capacity ? capacity * 2 : 256;
                Posting *p = realloc(posts, capacity * sizeof(*posts));
                if (!p) goto done;
                posts = p;
            }
            posts[len++] = (Posting){i, SIZE_MAX, terms[i][j].term};
            a->nterms++;
        }
    }
    if (len) qsort(posts, len, sizeof(*posts), compare_postings);
    for (size_t k = 0; k < len; k++) {
        AudRec *a = &rows[posts[k].doc];
        posts[k].next = a->first;
        a->first = k;
    }
    for (size_t i = 0; i < n; i++) {
        AudRec *a = &rows[i];
        if (a->nterms < 2) continue;
        size_t nt = 0;
        for (size_t k = a->first; k != SIZE_MAX; k = posts[k].next) {
            for (size_t h = k + 1; h < len && !strcmp(posts[k].term, posts[h].term); h++) {
                size_t j = posts[h].doc;
                if (rows[j].shared++ == 0) touched[nt++] = j;
            }
        }
        for (size_t k = 0; k < nt; k++) {
            size_t j = touched[k];
            AudRec *b = &rows[j];
            size_t common = b->shared;
            b->shared = 0;
            if (b->nterms < 2 || strcmp(a->scope, b->scope)) continue;
            double ratio = (double)common / (a->nterms + b->nterms - common);
            if (ratio >= 0.6) audit_offer(best, count, (AuditPair){i, j, (int)(ratio * 1000 + 0.5)});
        }
    }
    rc = 0;
done:
    if (terms) for (size_t i = 0; i < n; i++) free(terms[i]);
    free(terms); free(posts); free(touched);
    return rc;
}

static void audit_overlap(AudRec *rows, AuditPair *pairs, size_t n, SBuf *json, SBuf *md) {
    if (n) rb_sb_puts(md, "\n\n## Overlap review leads (advisory, similarity is not contradiction)");
    for (size_t i = 0; i < n; i++) {
        AudRec *a = &rows[pairs[i].left], *b = &rows[pairs[i].right];
        char score[24]; snprintf(score, sizeof(score), "%.3f", pairs[i].score / 1000.0);
        if (i) rb_sb_putc(json, ',');
        rb_sb_puts(json, "{\"scope\":"); rb_sb_json_str(json, a->scope);
        rb_sb_puts(json, ",\"memoryIds\":["); rb_sb_json_str(json, a->id);
        rb_sb_putc(json, ','); rb_sb_json_str(json, b->id);
        rb_sb_puts(json, "],\"jaccard\":"); rb_sb_puts(json, score);
        rb_sb_puts(json, ",\"texts\":["); rb_sb_json_str(json, a->text);
        rb_sb_putc(json, ','); rb_sb_json_str(json, b->text); rb_sb_puts(json, "]}");
        rb_sb_puts(md, "\n- `"); rb_sb_puts(md, a->id); rb_sb_puts(md, "` & `");
        rb_sb_puts(md, b->id); rb_sb_puts(md, "` (jaccard "); rb_sb_puts(md, score);
        rb_sb_puts(md, ", scope `"); rb_sb_puts(md, a->scope); rb_sb_puts(md, "`)");
    }
}

static int audit_one_time(AudRec *rows, size_t n, SBuf *json, SBuf *md, size_t *count) {
    regex_t en, pt;
    if (regcomp(&en, audit_en, REG_EXTENDED | REG_ICASE | REG_NOSUB)) return -1;
    if (regcomp(&pt, audit_pt, REG_EXTENDED | REG_ICASE | REG_NOSUB)) { regfree(&en); return -1; }
    for (size_t i = 0; i < n; i++) {
        AudRec *a = &rows[i];
        if (strcmp(a->status, "live") || !strcmp(a->trust, "owner")) continue;
        char *t = a->text;
        while (isspace((unsigned char)*t)) t++;
        const char *rule = !regexec(&en, t, 0, NULL, 0) ? "en-one-time" :
                           !regexec(&pt, t, 0, NULL, 0) ? "pt-one-time" : NULL;
        if (!rule) continue;
        size_t len = strlen(t);
        while (len && isspace((unsigned char)t[len-1])) t[--len] = 0;
        if ((*count)++) rb_sb_putc(json, ',');
        else rb_sb_puts(md, "\n\n## Possible one-time notes (advisory)");
        rb_sb_puts(json, "{\"memoryId\":"); rb_sb_json_str(json, a->id);
        rb_sb_puts(json, ",\"scope\":"); rb_sb_json_str(json, a->scope);
        rb_sb_puts(json, ",\"text\":"); rb_sb_json_str(json, t);
        rb_sb_puts(json, ",\"rule\":"); rb_sb_json_str(json, rule); rb_sb_putc(json, '}');
        rb_sb_puts(md, "\n- `"); rb_sb_puts(md, a->id); rb_sb_puts(md, "` (");
        rb_sb_puts(md, rule); rb_sb_puts(md, ", scope `"); rb_sb_puts(md, a->scope);
        rb_sb_puts(md, "`): "); rb_sb_puts(md, t);
    }
    regfree(&en); regfree(&pt);
    return 0;
}
#endif
